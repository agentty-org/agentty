#pragma once
// agentty::Id<Tag> — zero-overhead strong newtype for string-shaped IDs.
//
// Rust's rule-of-thumb: never pass a raw `String` across an API boundary
// when the caller could plausibly confuse it with another `String`. Same
// rule here — a ThreadId and a ToolCallId are both "some hex" at runtime,
// but the compiler keeps them apart.

#include <compare>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

namespace agentty {

template <typename Tag>
struct Id {
    std::string value;

    Id() = default;
    explicit Id(std::string s) noexcept : value(std::move(s)) {}

    [[nodiscard]] bool        empty() const noexcept { return value.empty(); }
    [[nodiscard]] const char* c_str() const noexcept { return value.c_str(); }

    bool operator==(const Id&) const = default;
    auto operator<=>(const Id&) const = default;

    [[nodiscard]] bool operator==(std::string_view sv) const noexcept { return value == sv; }

    friend void to_json(nlohmann::json& j, const Id& id) { j = id.value; }
    friend void from_json(const nlohmann::json& j, Id& id) { j.get_to(id.value); }
};

struct ThreadIdTag     {};
struct ToolCallIdTag   {};
struct ModelIdTag      {};
struct CheckpointIdTag {};
struct ToolNameTag     {};
struct MessageIdTag    {};

using ThreadId     = Id<ThreadIdTag>;

// Can this id become a file name? Thread ids name files under threads/
// (<id>.jsonl, <id>.meta.json …) and arrive from outside agentty: an ACP
// client's sessionId, `agentty run --resume <id>`. Anything that could
// leave the folder or confuse a filesystem is refused: only ASCII letters,
// digits, '-' and '_', 1..128 bytes. Every id agentty mints is 16 hex.
[[nodiscard]] constexpr bool is_safe_file_id(std::string_view s) noexcept {
    if (s.empty() || s.size() > 128) return false;
    for (const char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
                     || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}
static_assert(!is_safe_file_id("../x") && !is_safe_file_id("a/b") && !is_safe_file_id("")
              && !is_safe_file_id(".") && is_safe_file_id("0123456789abcdef"));
using ToolCallId   = Id<ToolCallIdTag>;
using ModelId      = Id<ModelIdTag>;
using CheckpointId = Id<CheckpointIdTag>;
using ToolName     = Id<ToolNameTag>;
// Per-message stable identity. Generated at Message construction and
// persisted to disk so cache keys (and any future per-message indexing)
// stay valid across reloads. Lets the view-side render cache key by
// content identity rather than position — compacting / removing /
// reordering messages doesn't collide with stale cache entries the way
// (thread_id, msg_idx) keying would.
using MessageId    = Id<MessageIdTag>;

// Generate a fresh MessageId. Hex-encoded 64-bit random — wide enough
// that within-process collisions are astronomically unlikely. Defined
// in src/io/persistence.cpp alongside the matching ThreadId generator.
[[nodiscard]] MessageId new_message_id();

} // namespace agentty
