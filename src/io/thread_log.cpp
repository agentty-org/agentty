// agentty::ThreadLog — append-only message log + byte-offset index.
// See thread_log.hpp for the design and the measurements behind it.

#include "agentty/io/thread_log.hpp"

#include "agentty/io/shared_file.hpp"
#include "agentty/util/logx.hpp"

#include <maya/runtime.hpp>   // maya::parallel_for: lines parse independently
#include <nlohmann/json.hpp>
#include <simdjson.h>

#include <algorithm>
#include <optional>
#include <string_view>
#include <thread>      // hardware_concurrency: the parse width
#include <vector>

#include <cstdio>
#include <fstream>
#include <system_error>

namespace agentty {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

constexpr std::size_t kOffsetWidth = 8;   // uint64 little-endian

// Little-endian by fiat so a threads/ directory copied between machines
// keeps working. Endianness is the kind of thing that is free to get
// right now and expensive to discover later.
void put_u64_le(char* dst, std::uint64_t v) noexcept {
    for (int i = 0; i < 8; ++i) dst[i] = static_cast<char>((v >> (i * 8)) & 0xFF);
}

[[nodiscard]] std::uint64_t get_u64_le(const char* src) noexcept {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i)
        v |= static_cast<std::uint64_t>(static_cast<unsigned char>(src[i])) << (i * 8);
    return v;
}

[[nodiscard]] std::uintmax_t file_size_or_zero(const fs::path& p) noexcept {
    std::error_code ec;
    auto n = fs::file_size(p, ec);
    return ec ? 0u : n;
}

// One message as it appears on a line: the shared codec, dumped compact.
//
// dump() can still throw on input the UTF-8 scrub inside message_to_json
// did not reach; a single unserialisable message must not take down the
// save path for the whole thread, so the failure is contained here and
// reported as an empty line the caller skips.
[[nodiscard]] std::string encode_line(const Message& m) {
    try {
        return persistence::message_to_json(m).dump();
    } catch (const std::exception& e) {
        AGT_LOG(General, Error, "thread_log.encode",
                "message {} failed to serialise: {}", m.id.value, e.what());
        return {};
    }
}

// Smart Mode routing cards are view-only telemetry: they carry no wire
// content, are never sent to the model, and are never persisted. The
// whole-document writer has always skipped them, so the log must too —
// otherwise a migrated thread grows a row on every reload, and the
// save-time verification (which compares against the persistable set)
// fails and correctly refuses to retire the legacy file.
[[nodiscard]] bool persistable(const Message& m) noexcept {
    return !m.smart_routing;
}

// ── Line parsing ─────────────────────────────────────────────────
//
// Parsing dominates a thread load: 28 ms of the ~37 ms spent opening a
// 2519-message log, and the wire pays the same cost again before every
// turn. simdjson parses the same bytes ~7.6x faster than nlohmann.
//
// But message_from_json is 170 lines of accumulated tolerance for every
// shape a Message has ever had on disk, across 28 access sites. Porting
// that to a second JSON API would be the riskiest change in this whole
// project for a pure speed win — exactly the kind of rewrite that loses
// a field nobody notices until their history is already saved without it.
//
// So: parse with simdjson, CONVERT to nlohmann, and leave the reader
// untouched. The conversion costs some of the win back — 3.9x rather than
// 7.6x, measured on the real 7.5 MB log — and buys that the reader, and
// every historical shape it handles, is byte-for-byte the code that has
// been reading these threads all along.
[[nodiscard]] json to_nlohmann(simdjson::dom::element e) {
    using namespace simdjson;
    switch (e.type()) {
        case dom::element_type::OBJECT: {
            json o = json::object();
            for (auto [k, v] : dom::object(e))
                o[std::string{k}] = to_nlohmann(v);
            return o;
        }
        case dom::element_type::ARRAY: {
            json a = json::array();
            for (auto v : dom::array(e)) a.push_back(to_nlohmann(v));
            return a;
        }
        case dom::element_type::STRING:
            return std::string{std::string_view(e)};
        case dom::element_type::INT64:   return std::int64_t(e);
        case dom::element_type::UINT64:  return std::uint64_t(e);
        case dom::element_type::DOUBLE:  return double(e);
        case dom::element_type::BOOL:    return bool(e);
        case dom::element_type::NULL_VALUE:
        default:                         return nullptr;
    }
}

// One log line -> a json document, or `discarded` if it isn't valid JSON.
//
// simdjson needs SIMDJSON_PADDING readable bytes past the end, which a
// string_view into the read buffer cannot promise, so the line is copied
// into a padded_string. That copy is already priced into the 3.9x above.
//
// nlohmann is kept as the fallback rather than removed: if simdjson ever
// rejects something nlohmann accepts, a user's history must not become
// unreadable over a parser disagreement.
[[nodiscard]] json parse_line(simdjson::dom::parser& parser,
                              std::string_view line) {
    simdjson::padded_string padded{line};
    simdjson::dom::element el;
    if (!parser.parse(padded).get(el)) return to_nlohmann(el);
    return json::parse(line, nullptr, /*allow_exceptions=*/false);
}

} // namespace

// ── open ─────────────────────────────────────────────────────────────

std::expected<ThreadLog, persistence::DeserializeError>
ThreadLog::open_path(fs::path log_path) { return open_impl(std::move(log_path), true); }

std::expected<ThreadLog, persistence::DeserializeError>
ThreadLog::open_impl(fs::path log_path, bool read_meta) {
    ThreadLog t;
    t.log_ = std::move(log_path);
    t.idx_ = t.log_;
    t.idx_.replace_extension(".ofs");
    t.meta_ = t.log_;
    t.meta_.replace_extension(".meta.json");

    std::error_code ec;
    fs::create_directories(t.log_.parent_path(), ec);

    // Metadata first: it is small, it is read exactly once, and a thread
    // with no messages yet still has a title and timestamps. A missing or
    // unreadable sidecar leaves a default-constructed Thread rather than
    // failing the open — the messages are the irreplaceable part, and a
    // thread that comes back untitled beats one that won't open.
    if (read_meta) {
        if (auto buf = persistence::read_file(::agentty::IoAccess::grant(), t.meta_)) {
            json mj = json::parse(*buf, nullptr, /*allow_exceptions=*/false);
            if (!mj.is_discarded()) {
                if (auto m = persistence::thread_meta_from_json(mj)) {
                    t.meta_thread_ = std::move(*m);
                } else {
                    AGT_LOG(General, Warn, "thread_log.meta",
                            "unreadable metadata for {}: {}",
                            t.log_.string(), m.error().render());
                }
            }
        }
    }

    const auto log_bytes = file_size_or_zero(t.log_);
    if (log_bytes == 0) {
        // Absent or empty log is a legitimate state (a brand-new thread),
        // not an error. Any index lying beside it is stale by definition.
        t.offsets_.clear();
        return t;
    }

    // Read the index, then decide whether to believe it.
    const auto idx_bytes = file_size_or_zero(t.idx_);
    bool usable = idx_bytes > 0 && (idx_bytes % kOffsetWidth) == 0;
    if (usable) {
        std::ifstream in(t.idx_, std::ios::binary);
        std::string buf(static_cast<std::size_t>(idx_bytes), '\0');
        in.read(buf.data(), static_cast<std::streamsize>(idx_bytes));
        usable = in && static_cast<std::uintmax_t>(in.gcount()) == idx_bytes;
        if (usable) {
            const std::size_t n = buf.size() / kOffsetWidth;
            t.offsets_.resize(n);
            for (std::size_t i = 0; i < n; ++i)
                t.offsets_[i] = get_u64_le(buf.data() + i * kOffsetWidth);

            // Validate against the log. These are cheap checks that catch
            // every way the pair can fall out of step: a crash between the
            // two appends, a truncated index, an index from a different
            // (or rewritten) log, offsets that don't point into the file.
            //
            // Deliberately NOT validated: that each offset lands on a real
            // line boundary. That would cost a full scan, which is the
            // thing the index exists to avoid — and a wrong-but-in-range
            // offset is caught by the line failing to parse.
            if (t.offsets_.empty() || t.offsets_.front() != 0) usable = false;
            for (std::size_t i = 1; usable && i < n; ++i)
                if (t.offsets_[i] <= t.offsets_[i - 1]) usable = false;
            if (usable && t.offsets_.back() >= log_bytes) usable = false;
            // An index SHORTER than the log passes every check above: a failed
            // index append (disk full) leaves the last offset pointing at a
            // real line with more lines after it. The last indexed line must
            // be the last line of the file: no '\n' between its start and the
            // final byte. Streamed from the last offset: the cost is the size
            // of the last message, not of the thread.
            if (usable) {
                std::ifstream lin(t.log_, std::ios::binary);
                lin.seekg(static_cast<std::streamoff>(t.offsets_.back()));
                std::uint64_t pos = t.offsets_.back();
                std::string chunk(1u << 16, '\0');
                while (usable && lin) {
                    lin.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                    const auto got = static_cast<std::size_t>(lin.gcount());
                    if (got == 0) break;
                    if (const auto nl = std::string_view{chunk.data(), got}.find('\n');
                        nl != std::string_view::npos && pos + nl + 1 < log_bytes)
                        usable = false;   // a line starts after the last indexed one
                    pos += got;
                    if (std::string_view{chunk.data(), got}.find('\n') != std::string_view::npos)
                        break;            // the last indexed line ended; checked above
                }
            }
        }
    }

    if (!usable) {
        // The index is a cache: rebuild silently rather than surfacing an
        // error for a file the user isn't meant to think about. Costs one
        // scan (12 ms for a 29 MB thread) and self-heals permanently.
        t.rebuild_index_();
        if (!t.write_index_())
            AGT_LOG(General, Warn, "thread_log.index",
                    "could not persist rebuilt index for {}", t.log_.string());
    } else {
        // The index was trusted, so the full scan never ran — but a torn
        // final line is still possible (a crash writes the bytes, the
        // '\n', and the index in that order, so an index can legitimately
        // describe a log whose last line is incomplete).
        //
        // Detecting it costs ONE byte: if the log does not end with a
        // newline, the last recorded offset starts an unterminated line.
        // Skipping this check would let the next append glue itself onto
        // the partial line and lose both messages.
        std::ifstream in(t.log_, std::ios::binary);
        if (in) {
            in.seekg(-1, std::ios::end);
            char last = '\n';
            in.read(&last, 1);
            if (in && last != '\n' && !t.offsets_.empty())
                t.torn_tail_at_ = t.offsets_.back();
        }
    }
    return t;
}

std::expected<ThreadLog, persistence::DeserializeError>
ThreadLog::open(const ThreadId& id) {
    if (!is_safe_file_id(id.value))
        return std::unexpected(persistence::DeserializeError{
            persistence::DeserializeErrorKind::InvalidValue, "id",
            id.value.empty() ? "empty thread id" : "thread id is not a safe file name"});
    return open_path(persistence::threads_dir() / (id.value + ".jsonl"));
}

std::expected<ThreadLog, persistence::DeserializeError>
ThreadLog::open_for_write(const ThreadId& id) {
    if (!is_safe_file_id(id.value))
        return std::unexpected(persistence::DeserializeError{
            persistence::DeserializeErrorKind::InvalidValue, "id",
            id.value.empty() ? "empty thread id" : "thread id is not a safe file name"});
    return open_impl(persistence::threads_dir() / (id.value + ".jsonl"), false);
}

// ── index maintenance ────────────────────────────────────────────────

void ThreadLog::rebuild_index_() {
    offsets_.clear();
    torn_tail_at_ = kNoTear;
    std::ifstream in(log_, std::ios::binary);
    if (!in) return;

    // Stream in chunks: a 29 MB log must not become a 29 MB allocation
    // just to find its line starts.
    constexpr std::size_t kChunk = 1u << 16;
    std::string buf(kChunk, '\0');
    std::uint64_t pos = 0;
    bool at_line_start = true;
    std::uint64_t last_start = 0;
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(kChunk));
        const std::streamsize got = in.gcount();
        for (std::streamsize i = 0; i < got; ++i) {
            if (at_line_start) {
                last_start = pos + static_cast<std::uint64_t>(i);
                offsets_.push_back(last_start);
                at_line_start = false;
            }
            if (buf[static_cast<std::size_t>(i)] == '\n') at_line_start = true;
        }
        pos += static_cast<std::uint64_t>(got);
    }
    // A final line with no terminating newline is a TORN APPEND: the
    // process died between writing the bytes and writing the '\n'. It is
    // recorded as an offset (so range() sees it, fails to parse it, and
    // drops it) but also remembered here, because appending after it must
    // NOT concatenate onto it — that would merge the corpse of the old
    // message with the new one and lose BOTH.
    if (!at_line_start && !offsets_.empty()) torn_tail_at_ = last_start;
}

bool ThreadLog::write_index_() const {
    std::string buf(offsets_.size() * kOffsetWidth, '\0');
    for (std::size_t i = 0; i < offsets_.size(); ++i)
        put_u64_le(buf.data() + i * kOffsetWidth, offsets_[i]);
    return persistence::write_json_atomic(::agentty::IoAccess::grant(), idx_, buf);
}

bool ThreadLog::append_offset_(std::uint64_t at) const {
    // 8 bytes, one O_APPEND write. A crash can't tear it (a short index is
    // a non-multiple of 8, which open() repairs by rescanning); the index is
    // a cache, allowed to be wrong but never believed when it is.
    char b[kOffsetWidth];
    put_u64_le(b, at);
    return persistence::append_atomic(::agentty::IoAccess::grant(), idx_,
                                      std::string_view{b, sizeof b});
}

bool ThreadLog::set_meta(const Thread& t) {
    // Store the header only — the messages live in the log, and keeping a
    // second copy here is how the two would drift.
    meta_thread_ = t;
    meta_thread_.messages.clear();
    try {
        const auto cur = persistence::peek_file(meta_);
        // A newer rename on disk (another agentty, or a rename that landed
        // after this copy was taken) wins over the title this save carries.
        if (cur) {
            const json on_disk = json::parse(*cur, nullptr, /*allow_exceptions=*/false);
            const auto it = on_disk.is_object() ? on_disk.find("renamed_at") : on_disk.end();
            if (it != on_disk.end() && it->is_number_integer()
                && it->get<std::int64_t>() > meta_thread_.renamed_at) {
                meta_thread_.renamed_at   = it->get<std::int64_t>();
                meta_thread_.title        = on_disk.value("title", meta_thread_.title);
                meta_thread_.name_is_auto = on_disk.value("name_is_auto", false);
            }
        }
        std::string bytes = persistence::thread_meta_to_json(meta_thread_).dump(2);
        // Most saves change nothing here (it holds the title, timestamps and
        // compaction history). Rewriting and fsyncing ~45 KB every turn was
        // the bulk of a tail save's IO, so a same-bytes header isn't written.
        if (cur && *cur == bytes) return true;
        return persistence::write_json_atomic(::agentty::IoAccess::grant(), meta_, bytes);
    } catch (const std::exception& e) {
        AGT_LOG(General, Error, "thread_log.meta",
                "could not serialise metadata for {}: {}",
                log_.string(), e.what());
        return false;
    }
}

// ── read ─────────────────────────────────────────────────────────────

std::vector<Message> ThreadLog::range(const maya::unlocked& cap, std::size_t from,
                                     std::size_t to) const {
    // Parse on every core through jaal's parallel_for: it joins every helper
    // before returning, and takes `unlocked` because it blocks on them.
    // That is the same in every process, so the TUI, ACP, `agentty run` and
    // the race tests all run this path; there's no runtime to install first.
    return read_window_(from, to, [&cap](std::size_t chunks,
                                         const std::function<void(std::size_t)>& parse) {
        const unsigned hc = std::thread::hardware_concurrency();
        maya::parallel_for(cap, chunks, hc == 0 ? 4 : hc, parse);
    });
}

std::vector<Message> ThreadLog::range_serial(std::size_t from, std::size_t to) const {
    return read_window_(from, to, [](std::size_t chunks,
                                     const std::function<void(std::size_t)>& parse) {
        for (std::size_t c = 0; c < chunks; ++c) parse(c);
    });
}

std::vector<Message> ThreadLog::read_window_(std::size_t from, std::size_t to,
                                             const ChunkRunner& run) const {
    std::vector<Message> out;
    const std::size_t n = offsets_.size();
    if (from >= n || from >= to) return out;
    to = std::min(to, n);

    std::ifstream in(log_, std::ios::binary);
    if (!in) return out;

    // One seek, then a single contiguous read to the end of the window.
    // Reading line-by-line through the stream would issue a syscall per
    // message; the window is bounded by the caller, so slurping it is
    // both simpler and faster.
    const std::uint64_t begin = offsets_[from];
    const std::uint64_t end   = (to < n) ? offsets_[to]
                                         : static_cast<std::uint64_t>(
                                               file_size_or_zero(log_));
    if (end <= begin) return out;

    std::string buf(static_cast<std::size_t>(end - begin), '\0');
    in.seekg(static_cast<std::streamoff>(begin));
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    buf.resize(static_cast<std::size_t>(in.gcount()));

    // Split into lines first (cheap: one memchr walk), then parse them in
    // parallel. Every line is an independent message, and parsing is the
    // whole cost: a 16 MB / 2,200-message thread took ~290 ms on one core,
    // which is what a thread switch waited on. Chunks of contiguous lines
    // keep one simdjson parser per chunk (it reuses its buffers across
    // parses) and keep the output in file order.
    std::vector<std::string_view> lines;
    lines.reserve(to - from);
    for (std::size_t pos = 0; pos < buf.size();) {
        const std::size_t nl = buf.find('\n', pos);
        const bool last = (nl == std::string::npos);
        const std::string_view line{buf.data() + pos, (last ? buf.size() : nl) - pos};
        pos = last ? buf.size() : nl + 1;
        if (!line.empty()) lines.push_back(line);
    }

    // Below this, one thread is faster than the hand-off.
    constexpr std::size_t kPerChunk = 64;
    const std::size_t chunks = std::max<std::size_t>(1, (lines.size() + kPerChunk - 1) / kPerChunk);
    std::vector<std::vector<std::optional<Message>>> parsed(chunks);
    // Bad lines are counted per chunk and logged afterwards, on this thread.
    std::vector<std::size_t> bad_json(chunks, 0), bad_msg(chunks, 0);
    auto parse_chunk = [&](std::size_t c) {
        simdjson::dom::parser parser;
        const std::size_t b = c * kPerChunk;
        const std::size_t e = std::min(lines.size(), b + kPerChunk);
        auto& dst = parsed[c];
        dst.reserve(e - b);
        for (std::size_t i = b; i < e; ++i) {
            // A bad line costs that message, not the thread. This is where a
            // torn final append lands: it parses as garbage and is dropped,
            // leaving every complete message intact.
            json j = parse_line(parser, lines[i]);
            if (j.is_discarded()) { ++bad_json[c]; continue; }
            auto m = persistence::message_from_json(j);
            if (!m) { ++bad_msg[c]; continue; }
            dst.emplace_back(std::move(*m));
        }
    };
    if (chunks == 1) parse_chunk(0);
    else run(chunks, parse_chunk);

    out.reserve(lines.size());
    std::size_t nj = 0, nm = 0;
    for (std::size_t c = 0; c < chunks; ++c) {
        nj += bad_json[c];
        nm += bad_msg[c];
        for (auto& m : parsed[c]) out.push_back(std::move(*m));
    }
    if (nj)
        AGT_LOG(General, Warn, "thread_log.read",
                "skipping {} unparseable line(s) in {}", nj, log_.string());
    if (nm)
        AGT_LOG(General, Warn, "thread_log.read",
                "skipping {} malformed message(s) in {}", nm, log_.string());
    return out;
}

// ── write ────────────────────────────────────────────────────────────

bool ThreadLog::append(const Message& m) {
    if (!persistable(m)) return true;   // silently not-persisted, as designed
    const std::string line = encode_line(m);
    if (line.empty()) return false;

    // HEAL A TORN TAIL FIRST.
    //
    // If the previous run died mid-append, the log ends with a partial
    // line and no newline. Appending onto that would CONCATENATE the new
    // message onto the corpse of the old one, producing a single
    // unparseable line — losing the new message as well as the torn one,
    // silently, forever. The bytes are already unrecoverable; what must
    // not happen is taking a good message down with them.
    //
    // Truncating to the last complete line is the honest repair: it is
    // exactly what range() already reports, so the file now matches what
    // every reader has been seeing.
    if (torn_tail_at_ != kNoTear) {
        std::error_code ec;
        fs::resize_file(log_, static_cast<std::uintmax_t>(torn_tail_at_), ec);
        if (ec) {
            AGT_LOG(General, Error, "thread_log.append",
                    "cannot truncate torn tail of {}: {}",
                    log_.string(), ec.message());
            return false;
        }
        AGT_LOG(General, Warn, "thread_log.append",
                "dropped a torn final line from {} before appending",
                log_.string());
        if (!offsets_.empty() && offsets_.back() == torn_tail_at_)
            offsets_.pop_back();
        torn_tail_at_ = kNoTear;
    }

    // The line and its '\n' go out in ONE write, so a crash or another
    // writer can't split a message. The offset is read back from the same
    // descriptor, so it's where the bytes actually landed. Log before index:
    // an offset past the end of the log is the one inconsistency open()
    // can't self-correct.
    std::string rec;
    rec.reserve(line.size() + 1);
    rec += line;
    rec += '\n';
    const auto landed = persistence::append_record(::agentty::IoAccess::grant(), log_, rec);
    if (!landed) return false;
    const std::uint64_t at = *landed;

    offsets_.push_back(at);

    // APPEND the one new offset — 8 bytes — rather than rewriting the whole
    // index. The index is append-only for exactly the same reason the log
    // is, so a turn costs O(1) bytes on both files and stays that way at
    // any thread length. Rewriting it was O(messages) per turn: 20 KB on a
    // 2519-message thread (unmeasurable) but 400 KB at 50k, growing
    // without bound — the shape this whole design exists to avoid.
    //
    // If the append fails the in-memory offsets are still correct for this
    // session, and open() repairs the file next time: it validates the
    // index against the log and rebuilds on any mismatch. That is the same
    // self-healing path a crash between the two writes takes.
    if (!append_offset_(at)) {
        AGT_LOG(General, Warn, "thread_log.append",
                "index append failed for {} (will rebuild on next open)",
                log_.string());
    }
    return true;
}

bool ThreadLog::truncate_to(std::size_t n) {
    if (n >= offsets_.size()) return true;
    const std::uint64_t cut = offsets_[n];

    // Log FIRST, index second. A crash between the two leaves an index
    // whose offset n equals the new log size, which open() already rejects
    // (offsets_.back() >= log_bytes) and rebuilds by scanning. The other
    // order would leave a short index over a long log, and the last indexed
    // message would silently absorb the lines after it.
    std::error_code ec;
    fs::resize_file(log_, static_cast<std::uintmax_t>(cut), ec);
    if (ec) {
        AGT_LOG(General, Error, "thread_log.truncate",
                "cannot cut {} at {}: {}", log_.string(), cut, ec.message());
        return false;
    }
    offsets_.resize(n);
    // Everything after `cut` is gone, including any torn final line.
    torn_tail_at_ = kNoTear;

    // The index may be shorter than offsets_ if an earlier append_offset_
    // failed; resizing it would pad with zeros. Rewrite it whole in that
    // case (rare, O(n) of 8-byte entries), otherwise cut it in place.
    const auto want = static_cast<std::uintmax_t>(n) * kOffsetWidth;
    if (file_size_or_zero(idx_) >= want) {
        fs::resize_file(idx_, want, ec);
        if (!ec) return true;
    }
    if (!write_index_()) {
        AGT_LOG(General, Warn, "thread_log.truncate",
                "index cut failed for {} (will rebuild on next open)",
                log_.string());
    }
    return true;
}

bool ThreadLog::rewrite(const std::vector<Message>& msgs) {
    std::string body;
    std::vector<std::uint64_t> offs;
    offs.reserve(msgs.size());
    for (const auto& m : msgs) {
        if (!persistable(m)) continue;
        const std::string line = encode_line(m);
        if (line.empty()) continue;      // see encode_line: logged, skipped
        offs.push_back(static_cast<std::uint64_t>(body.size()));
        body += line;
        body += '\n';
    }

    // Both files land atomically. write_json_atomic is temp+fsync+rename,
    // so an interrupted rewrite leaves the previous log AND its matching
    // index in place — never a new log with an old index.
    if (!persistence::write_json_atomic(::agentty::IoAccess::grant(), log_, body)) return false;
    offsets_ = std::move(offs);
    torn_tail_at_ = kNoTear;   // a full rewrite always ends cleanly
    if (!write_index_()) {
        AGT_LOG(General, Warn, "thread_log.rewrite",
                "index write failed for {} (will rebuild on next open)",
                log_.string());
    }
    return true;
}

// ── whole-thread convenience ────────────────────────────────────

bool ThreadLog::exists() const noexcept {
    // is_regular_file, not exists: a directory (or a socket, or anything
    // else) sitting at the log path is NOT a log. Treating it as one made
    // the loader take the log branch, find no messages, and hand back an
    // empty thread while a perfectly good legacy document sat beside it.
    std::error_code ec;
    return fs::is_regular_file(log_, ec);
}

Thread ThreadLog::load_thread(const maya::unlocked& cap) const {
    Thread t = meta_thread_;
    t.messages = all(cap);
    // The compaction records were read before the message count was
    // known (metadata is a separate file), so apply the same bound the
    // whole-document loader applies: a record pointing past the end of
    // the transcript is from an interrupted save and must not survive.
    persistence::clamp_compactions(t);
    return t;
}

bool ThreadLog::store_thread(const Thread& t) {
    // Messages first. If the log write fails the metadata is left alone,
    // so the pair on disk stays the one that was last written whole —
    // rather than new metadata describing old history.
    if (!rewrite(t.messages)) return false;
    return set_meta(t);
}

void ThreadLog::remove() {
    std::error_code ec;
    fs::remove(log_, ec);
    fs::remove(idx_, ec);
    fs::remove(meta_, ec);
    offsets_.clear();
    torn_tail_at_ = kNoTear;
    meta_thread_ = Thread{};
}

} // namespace agentty
