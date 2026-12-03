#pragma once
// agentty::provider::wire — cross-transport message/prompt helpers.
//
// Small, stateless building blocks every transport (Anthropic, OpenAI-compat,
// Ollama, ChatGPT/Codex) used to re-implement verbatim: the "assistant turn
// carries tool results" predicate and the image gates. Hoisted here so a
// fix lands once. Byte output is guarded by the per-transport wire golden tests.
//
// Distinct from wire.hpp (byte-level SSE framing, deliberately domain-light):
// this one legitimately needs the domain Message + filesystem.

#include <maya/core/target.hpp>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "agentty/domain/conversation.hpp"
#include "agentty/provider/provider.hpp"   // provider::ToolSpec
#include "agentty/util/image_dims.hpp"      // util::image_within_wire_limits
#include "agentty/util/logx.hpp"            // AGT_LOG — name a dropped image

namespace agentty::provider::wire {

// A tool's JSON Schema for the `parameters`/`input_schema` slot, guarded: a
// tool that declares no schema still needs a valid empty-object schema on the
// wire, or strict backends (OpenAI Responses, some proxies) 400. One guard,
// used by every OpenAI-family tool encoder so the behaviour can't drift.
[[nodiscard]] inline nlohmann::json tool_schema_or_empty(const nlohmann::json& schema) {
    if (schema.is_null())
        return nlohmann::json{{"type", "object"}, {"properties", nlohmann::json::object()}};
    return schema;
}

// The OpenAI *Chat Completions* `tools` array shape:
//   [{"type":"function","function":{name,description,parameters}}]
// Shared verbatim by the OpenAI-compat transport AND the Ollama native
// transport (they were byte-identical copies). The Responses wire uses a
// FLATTER shape and keeps its own encoder, but reuses tool_schema_or_empty()
// above so the null-schema guard is single-source.
[[nodiscard]] inline nlohmann::json openai_chat_tools(
    const std::vector<provider::ToolSpec>& tools) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& t : tools) {
        if (t.defer_loading) continue;   // Anthropic-only concept; never here
        arr.push_back({
            {"type", "function"},
            {"function", {
                {"name", t.name},
                {"description", t.description},
                {"parameters", tool_schema_or_empty(t.input_schema)},
            }},
        });
    }
    return arr;
}

// True whenever an assistant message carries ANY tool_calls. Anthropic (and
// the OpenAI-shaped wires) require every tool_use/tool_call be paired with a
// tool_result in the following message, terminal or not — sending the call
// without its pair 400s and wedges the replayed transcript. So this drives the
// "emit the follow-up tool-result turn" decision on every transport.
[[nodiscard]] inline bool is_assistant_with_results(const Message& m) noexcept {
    return m.role == Role::Assistant && !m.tool_calls.empty();
}

// ── Wire IMAGE policy — the single source of truth ──────────────────────────
//
// Every wire dialect (Anthropic Messages, OpenAI Responses, OpenAI-chat/NDJSON)
// encodes images in its OWN JSON shape — that difference is legitimate and
// stays per-dialect. What must NOT diverge is the POLICY around the bytes:
// which images a message/tool contributes, the empty-bytes skip, and the
// media-type default. Those decisions lived (badly) as copy-pasted lines in
// three files, which is exactly how tool-result images shipped on the Anthropic
// wire but silently not the other two. These helpers are that policy, once.
//
//   wire_media_type   — the media_type to emit ('' → the safe image/png default)
//   wire_message_images   — the images a USER message contributes
//   wire_tool_result_images — the images a COMPLETED tool contributes
//                             (read on an image file → ToolUse::Done.images)
//
// Pointers (never copies) so a multi-MiB screenshot isn't duplicated per turn.
// A dialect that forgets tool-result images is now a VISIBLE omission (it
// doesn't call wire_tool_result_images) rather than a silent drift.

[[nodiscard]] inline std::string_view wire_media_type(const ImageContent& img) noexcept {
    return img.media_type.empty() ? std::string_view{"image/png"}
                                  : std::string_view{img.media_type};
}

// True iff the image has real bytes AND fits the wire's pixel-dimension limit.
// An empty-bytes ImageContent (a drained draft attachment that leaked into a
// thread) serializes to an empty base64 "data" that 400s the whole request;
// an oversized image (>2000 px/side) 400s a MANY-image request the same way
// ("image dimensions exceed max allowed size"). Both are dropped from the wire
// here — the ONE gate every dialect's image selector funnels through — so one
// bad image can't kill an otherwise-valid turn. A 48 KB screenshot can still be
// 3000+ px wide, so file size is no proxy; image_dimensions() reads the real
// pixels from the header bytes.
[[nodiscard]] inline bool wire_image_sendable(
    const ImageContent& img, unsigned max_side = util::kMaxWireImageSide) noexcept {
    // Dropping an image here is INVISIBLE by construction: the prose marker
    // ("[image: <paste>]") still goes out, so the model is told an image is
    // present and shown nothing, and the user sees a turn that silently
    // ignored their screenshot. Name the reason once per drop so the log
    // answers "why didn't it see my image" without bisecting the pipeline.
    if (img.bytes().empty()) {
        AGT_LOG(Wire, Warn, "wire.image_dropped",
                "reason=empty_bytes media_type={}", wire_media_type(img));
        return false;
    }
    // Every provider accepts exactly png/jpeg/gif/webp. Anything else (a
    // macOS clipboard TIFF, a HEIC) 400s the WHOLE request — and since the
    // image lives in history, every later turn too, wedging the thread.
    {
        const auto mt = wire_media_type(img);
        if (mt != "image/png" && mt != "image/jpeg"
            && mt != "image/gif" && mt != "image/webp") {
            AGT_LOG(Wire, Warn, "wire.image_dropped",
                    "reason=unsupported_media_type media_type={}", mt);
            return false;
        }
    }
    if (!util::image_within_wire_limits(img.bytes(), max_side)) {
        const auto d = util::image_dimensions(img.bytes());
        AGT_LOG(Wire, Warn, "wire.image_dropped",
                "reason=oversize dims={}x{} max_side={} bytes={}",
                d.w, d.h, max_side, img.bytes().size());
        return false;
    }
    return true;
}

// The number of image blocks a whole conversation would put on the wire, in
// CANDIDATE terms (non-empty bytes, before the size gate). This is the input
// to util::wire_max_side, so every dialect derives its per-request ceiling the
// same way instead of each inventing a count. Both sources of image blocks are
// included — user-turn images AND tool_result images — because the provider's
// many-image limit counts BLOCKS in the request, not just the ones the user
// pasted. A session that reads twenty screenshots via a tool hits the same
// ceiling as one that pastes twenty.
[[nodiscard]] inline std::size_t
wire_image_count(const std::vector<Message>& msgs) noexcept {
    std::size_t n = 0;
    for (const auto& m : msgs) {
        if (m.role == Role::User)
            for (const auto& img : m.images)
                if (!img.bytes().empty()) ++n;
        for (const auto& tc : m.tool_calls)
            for (const auto& img : tc.done_images())
                if (!img.bytes().empty()) ++n;
    }
    return n;
}

// The images a USER message contributes to the wire (skipping empties).
[[nodiscard]] inline std::vector<const ImageContent*>
wire_message_images(const Message& m, unsigned max_side = util::kMaxWireImageSide) {
    std::vector<const ImageContent*> out;
    if (m.role != Role::User) return out;
    for (const auto& img : m.images)
        if (wire_image_sendable(img, max_side)) out.push_back(&img);
    return out;
}

// The images a COMPLETED tool contributes to its tool_result (skipping
// empties). Non-empty only when a tool surfaced a picture (read on an image).
[[nodiscard]] inline std::vector<const ImageContent*>
wire_tool_result_images(const ToolUse& tc, unsigned max_side = util::kMaxWireImageSide) {
    std::vector<const ImageContent*> out;
    for (const auto& img : tc.done_images())
        if (wire_image_sendable(img, max_side)) out.push_back(&img);
    return out;
}

// tool_search results (#98). The tool writes one `loaded: <name>` line per
// hit; on the Anthropic wire those become tool_reference blocks and the rest
// of the text is the note. Kept in step with tools::plan::kLoadedMarker.
inline constexpr std::string_view kToolSearchName = "tool_search";
inline constexpr std::string_view kToolSearchLoaded = "loaded: ";

[[nodiscard]] inline std::vector<std::string>
tool_search_references(const ToolUse& tc) {
    std::vector<std::string> out;
    if (tc.name.value != kToolSearchName || !tc.is_done()) return out;
    std::string_view text = tc.output();
    while (!text.empty()) {
        const auto nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        if (line.starts_with(kToolSearchLoaded)) {
            line.remove_prefix(kToolSearchLoaded.size());
            if (const auto sp = line.find(' '); sp != std::string_view::npos)
                line = line.substr(0, sp);
            if (!line.empty()) out.emplace_back(line);
        }
        if (nl == std::string_view::npos) break;
        text.remove_prefix(nl + 1);
    }
    return out;
}

// True iff the message has at least one sendable USER image — the message-
// emission gate every dialect used to open-code as a `has_images` loop.
[[nodiscard]] inline bool has_wire_message_image(
    const Message& m, unsigned max_side = util::kMaxWireImageSide) noexcept {
    if (m.role != Role::User) return false;
    for (const auto& img : m.images)
        if (wire_image_sendable(img, max_side)) return true;
    return false;
}

} // namespace agentty::provider::wire
