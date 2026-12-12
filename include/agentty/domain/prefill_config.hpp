#pragma once
// agentty::prefill - what an interactive TUI turn sends in front of the user's
// prompt: the identity line, each policy section, the context blocks, and which
// native tool groups are advertised.
//
// A profile is a named preset over these dials, the same shape as the sandbox
// posture (sandbox_config.hpp): apply_profile WRITES every dial, and
// detect_profile DERIVES the profile by comparing against the presets. Custom
// is never stored, so the label cannot disagree with the dials.
//
// Pure: no IO and no globals. Everything is constexpr; the string-returning
// helpers (escape_closing_tags, verify_identity) allocate.

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace agentty::prefill {

// Ordered by approximate prefill size, so the pane lists them in cost order.
// Custom is reported, never chosen; it must stay last (see kProfiles).
enum class Profile : std::uint8_t { None, Chat, Draft, Refine, Build, Local, Agentty, Custom };

// Custom reads ~/.agentty/IDENTITY.md (verified and approved elsewhere).
enum class Identity : std::uint8_t { Agentty, Compact, None, Custom };

// Every block the composer can emit, in emission order. The four Compact
// sections belong to the `local` profile's short prompt.
enum class Section : std::uint8_t {
    FileEditing, Shell, OutputFormatting, ToolBatching, SearchStrategy,
    ContextEconomy, BigCodebases, InHouseLanguages,
    ConversationMemory, ToolRules, DoingWork, OutputRules,
    Environment, SandboxStanza, ShellNotes, MemoryTools,
    AgentsMd, ClaudeMd, LearnedMemory, Skills, SmartMode,
};

// Native tools by capability. A native tool missing from kToolTable is Other.
enum class ToolGroup : std::uint8_t {
    Core, FsOps, CodeIntel, Refactor, Verify, Plan, Git, Process,
    Docs, Data, Web, Memory, Agents, Other,
};

// Hand-written enumerator lists. Each pairs with a size check on its last
// enumerator, so adding one before the end without listing it fails to build.
inline constexpr std::array kProfiles{
    Profile::None, Profile::Chat, Profile::Draft, Profile::Refine,
    Profile::Build, Profile::Local, Profile::Agentty, Profile::Custom,
};
inline constexpr std::array kIdentities{
    Identity::Agentty, Identity::Compact, Identity::None, Identity::Custom,
};
inline constexpr std::array kSections{
    Section::FileEditing, Section::Shell, Section::OutputFormatting,
    Section::ToolBatching, Section::SearchStrategy, Section::ContextEconomy,
    Section::BigCodebases, Section::InHouseLanguages,
    Section::ConversationMemory, Section::ToolRules, Section::DoingWork,
    Section::OutputRules, Section::Environment, Section::SandboxStanza,
    Section::ShellNotes, Section::MemoryTools, Section::AgentsMd,
    Section::ClaudeMd, Section::LearnedMemory, Section::Skills, Section::SmartMode,
};
inline constexpr std::array kToolGroups{
    ToolGroup::Core, ToolGroup::FsOps, ToolGroup::CodeIntel, ToolGroup::Refactor,
    ToolGroup::Verify, ToolGroup::Plan, ToolGroup::Git, ToolGroup::Process,
    ToolGroup::Docs, ToolGroup::Data, ToolGroup::Web, ToolGroup::Memory,
    ToolGroup::Agents, ToolGroup::Other,
};
static_assert(std::to_underlying(Profile::Custom) + 1u == kProfiles.size());
static_assert(std::to_underlying(Identity::Custom) + 1u == kIdentities.size());
static_assert(std::to_underlying(Section::SmartMode) + 1u == kSections.size());
static_assert(std::to_underlying(ToolGroup::Other) + 1u == kToolGroups.size());

// A set of enumerators of E: one bool per enumerator. Every value is a valid
// set, so the fields can be public: jaal sees inside it (Sendable without an
// opt-in) and the defaulted == is set equality. Never give it a tuple
// protocol: jaal treats a tuple-like class as opaque.
template <class E, std::size_t N>
struct Flags {
    std::array<bool, N> on{};

    constexpr Flags() = default;
    constexpr Flags(std::initializer_list<E> es) noexcept {
        for (E e : es) set(e, true);
    }

    [[nodiscard]] constexpr bool has(E e) const noexcept { return on[index(e)]; }
    constexpr void set(E e, bool v) noexcept { on[index(e)] = v; }
    [[nodiscard]] constexpr bool subset_of(const Flags& o) const noexcept {
        for (std::size_t i = 0; i < N; ++i)
            if (on[i] && !o.on[i]) return false;
        return true;
    }
    [[nodiscard]] constexpr bool empty() const noexcept {
        for (bool b : on)
            if (b) return false;
        return true;
    }
    [[nodiscard]] constexpr Flags operator|(const Flags& o) const noexcept {
        Flags r;
        for (std::size_t i = 0; i < N; ++i) r.on[i] = on[i] || o.on[i];
        return r;
    }

    friend constexpr bool operator==(const Flags&, const Flags&) = default;

private:
    // Enum values only come from the enumerator lists above; one past N is a
    // broken invariant, not an input.
    [[nodiscard]] static constexpr std::size_t index(E e) noexcept {
        const auto i = static_cast<std::size_t>(std::to_underlying(e));
        if (i >= N) std::terminate();
        return i;
    }
};

using SectionSet = Flags<Section, kSections.size()>;
using ToolGroupSet = Flags<ToolGroup, kToolGroups.size()>;

// Native tool name -> group. A runtime test checks that every tool in
// tools::native_registry() is listed, so Other is only ever a new tool.
struct ToolEntry {
    std::string_view name;
    ToolGroup group;
};
inline constexpr std::array kToolTable{
    ToolEntry{"read", ToolGroup::Core},          ToolEntry{"write", ToolGroup::Core},
    ToolEntry{"edit", ToolGroup::Core},          ToolEntry{"apply_patch", ToolGroup::Core},
    ToolEntry{"shell", ToolGroup::Core},         ToolEntry{"grep", ToolGroup::Core},
    ToolEntry{"glob", ToolGroup::Core},          ToolEntry{"list_dir", ToolGroup::Core},
    ToolEntry{"move", ToolGroup::FsOps},         ToolEntry{"remove", ToolGroup::FsOps},
    ToolEntry{"find_definition", ToolGroup::CodeIntel},
    ToolEntry{"outline", ToolGroup::CodeIntel},  ToolEntry{"repo_map", ToolGroup::CodeIntel},
    ToolEntry{"search_structural", ToolGroup::CodeIntel},
    ToolEntry{"search_code", ToolGroup::CodeIntel},
    ToolEntry{"read_filter", ToolGroup::CodeIntel},
    ToolEntry{"replace", ToolGroup::Refactor},   ToolEntry{"rewrite_structural", ToolGroup::Refactor},
    ToolEntry{"diagnostics", ToolGroup::Verify}, ToolEntry{"test", ToolGroup::Verify},
    ToolEntry{"todo", ToolGroup::Plan},
    ToolEntry{"git_status", ToolGroup::Git},     ToolEntry{"git_diff", ToolGroup::Git},
    ToolEntry{"git_log", ToolGroup::Git},        ToolEntry{"git_show", ToolGroup::Git},
    ToolEntry{"git_blame", ToolGroup::Git},      ToolEntry{"git_branch", ToolGroup::Git},
    ToolEntry{"git_commit", ToolGroup::Git},     ToolEntry{"git_stash", ToolGroup::Git},
    ToolEntry{"git_rebase", ToolGroup::Git},     ToolEntry{"git_cherry_pick", ToolGroup::Git},
    ToolEntry{"process_start", ToolGroup::Process},
    ToolEntry{"process_poll", ToolGroup::Process},
    ToolEntry{"process_stop", ToolGroup::Process},
    ToolEntry{"search_docs", ToolGroup::Docs},
    ToolEntry{"aggregate", ToolGroup::Data},     ToolEntry{"extract", ToolGroup::Data},
    ToolEntry{"json_query", ToolGroup::Data},
    ToolEntry{"web_fetch", ToolGroup::Web},      ToolEntry{"web_search", ToolGroup::Web},
    ToolEntry{"remember", ToolGroup::Memory},    ToolEntry{"forget", ToolGroup::Memory},
    ToolEntry{"wipe_memory", ToolGroup::Memory},
    ToolEntry{"task", ToolGroup::Agents},        ToolEntry{"skill", ToolGroup::Agents},
    ToolEntry{"question", ToolGroup::Agents},
};

// Position of a native tool in kToolTable, or kToolTable.size() when unlisted.
[[nodiscard]] constexpr std::size_t tool_index(std::string_view native_name) noexcept {
    for (std::size_t i = 0; i < kToolTable.size(); ++i)
        if (kToolTable[i].name == native_name) return i;
    return kToolTable.size();
}

[[nodiscard]] constexpr ToolGroup group_of(std::string_view native_name) noexcept {
    const auto i = tool_index(native_name);
    return i < kToolTable.size() ? kToolTable[i].group : ToolGroup::Other;
}

// Which native tools are advertised: one bool per tool in kToolTable, plus one
// shared by every native tool the table does not list yet. Groups are a view
// over these bools, so a set of advertised tools has exactly one value and the
// defaulted == is "advertises the same tools". Public for the same reason as
// Flags; never tuple-like.
struct ToolSelection {
    std::array<bool, kToolTable.size()> on{};
    bool other = false;

    constexpr ToolSelection() = default;
    constexpr explicit ToolSelection(ToolGroupSet groups) noexcept {
        for (ToolGroup g : kToolGroups) set_group(g, groups.has(g));
    }

    [[nodiscard]] constexpr bool enabled(std::string_view native_name) const noexcept {
        const auto i = tool_index(native_name);
        return i < on.size() ? on[i] : other;
    }

    // An unlisted tool shares the Other switch with every unlisted tool.
    constexpr void set_tool(std::string_view native_name, bool v) noexcept {
        const auto i = tool_index(native_name);
        if (i < on.size()) on[i] = v;
        else other = v;
    }

    constexpr void set_group(ToolGroup g, bool v) noexcept {
        if (g == ToolGroup::Other) other = v;
        for (std::size_t i = 0; i < on.size(); ++i)
            if (kToolTable[i].group == g) on[i] = v;
    }

    // How many of the group's tools are on, out of how many it has. Other
    // counts as one tool: the unlisted-tool switch.
    struct Count { std::size_t on = 0, of = 0; };
    [[nodiscard]] constexpr Count count(ToolGroup g) const noexcept {
        if (g == ToolGroup::Other) return {other ? 1u : 0u, 1u};
        Count c;
        for (std::size_t i = 0; i < on.size(); ++i)
            if (kToolTable[i].group == g) { ++c.of; c.on += on[i] ? 1u : 0u; }
        return c;
    }

    // The groups whose every tool is on.
    [[nodiscard]] constexpr ToolGroupSet groups() const noexcept {
        ToolGroupSet out;
        for (ToolGroup g : kToolGroups) {
            const auto c = count(g);
            out.set(g, c.of > 0 && c.on == c.of);
        }
        return out;
    }

    // True when every group is wholly on or wholly off.
    [[nodiscard]] constexpr bool whole_groups() const noexcept {
        for (ToolGroup g : kToolGroups) {
            const auto c = count(g);
            if (c.on != 0 && c.on != c.of) return false;
        }
        return true;
    }

    [[nodiscard]] constexpr bool subset_of(const ToolSelection& o) const noexcept {
        for (std::size_t i = 0; i < on.size(); ++i)
            if (on[i] && !o.on[i]) return false;
        return !other || o.other;
    }

    friend constexpr bool operator==(const ToolSelection&, const ToolSelection&) = default;
};

// The tool the request planner adds when it leaves something on demand
// (tools::plan::kSearchToolName; tool_loading.cpp asserts they agree).
inline constexpr std::string_view kSearchTool = "tool_search";

// What a request lets the model reach: the native tools in its pool (loaded
// or on demand), whether its plan put tool_search on the wire, and whether it
// carries any tool at all (MCP included). Prompt text names a tool only when
// it is in here (prefill/tool_mentions.hpp); with `any` false it says so.
// Value-initialised it reaches nothing: a caller that forgets the plan names
// no tool rather than every tool.
struct Reach {
    ToolSelection natives;
    bool search = false;
    bool any = false;

    [[nodiscard]] constexpr bool has(std::string_view name) const noexcept {
        return name == kSearchTool ? search : natives.enabled(name);
    }
    friend constexpr bool operator==(const Reach&, const Reach&) = default;
};

struct Config {
    Identity identity = Identity::Agentty;
    SectionSet sections;
    ToolSelection tools;
    bool mcp = false;   // MCP tools as a whole; which ones is the Plugins pane's call

    friend constexpr bool operator==(const Config&, const Config&) = default;
};

// False when the config puts no tool on the wire, so the prompt can say so.
[[nodiscard]] constexpr bool advertises_tools(const Config& c) noexcept {
    if (c.mcp || c.tools.other) return true;
    for (bool b : c.tools.on)
        if (b) return true;
    return false;
}

namespace detail {

inline constexpr SectionSet kChatSections{
    Section::OutputFormatting, Section::Environment, Section::SandboxStanza,
    Section::ShellNotes, Section::AgentsMd, Section::ClaudeMd,
};
inline constexpr SectionSet kDraftSections =
    kChatSections | SectionSet{Section::FileEditing, Section::Shell};
inline constexpr SectionSet kRefineSections =
    kDraftSections | SectionSet{Section::ToolBatching, Section::SearchStrategy,
                                Section::ContextEconomy};
inline constexpr SectionSet kBuildSections =
    kRefineSections | SectionSet{Section::BigCodebases, Section::InHouseLanguages};
inline constexpr SectionSet kAgenttySections =
    kBuildSections | SectionSet{Section::MemoryTools, Section::LearnedMemory,
                                Section::Skills, Section::SmartMode};
inline constexpr SectionSet kLocalSections{
    Section::ConversationMemory, Section::ToolRules, Section::DoingWork,
    Section::OutputRules, Section::Environment, Section::AgentsMd, Section::ClaudeMd,
};

inline constexpr ToolGroupSet kDraftTools{ToolGroup::Core, ToolGroup::FsOps};
inline constexpr ToolGroupSet kRefineTools =
    kDraftTools | ToolGroupSet{ToolGroup::CodeIntel, ToolGroup::Refactor,
                               ToolGroup::Verify, ToolGroup::Plan};
inline constexpr ToolGroupSet kBuildTools =
    kRefineTools | ToolGroupSet{ToolGroup::Git, ToolGroup::Process, ToolGroup::Docs};
inline constexpr ToolGroupSet kAllTools =
    kBuildTools | ToolGroupSet{ToolGroup::Data, ToolGroup::Web, ToolGroup::Memory,
                               ToolGroup::Agents, ToolGroup::Other};

[[nodiscard]] constexpr Config make(Identity id, SectionSet s, ToolGroupSet t, bool mcp) {
    return Config{id, s, ToolSelection{t}, mcp};
}

// The single definition of what each profile means; nullopt for Custom.
[[nodiscard]] constexpr std::optional<Config> build_preset(Profile p) {
    switch (p) {
        case Profile::None:    return make(Identity::None, {}, {}, false);
        case Profile::Chat:    return make(Identity::Agentty, kChatSections, {}, false);
        case Profile::Draft:   return make(Identity::Agentty, kDraftSections, kDraftTools, false);
        case Profile::Refine:  return make(Identity::Agentty, kRefineSections, kRefineTools, true);
        case Profile::Build:   return make(Identity::Agentty, kBuildSections, kBuildTools, true);
        case Profile::Local:   return make(Identity::Compact, kLocalSections, kAllTools, true);
        case Profile::Agentty: return make(Identity::Agentty, kAgenttySections, kAllTools, true);
        case Profile::Custom:  return std::nullopt;
    }
    std::terminate();
}

// Every preset, built once. ToolSelection{groups} walks the whole tool table
// per group, so building presets on every lookup made detect_profile (and the
// static_asserts over it) blow the 2^20-step constexpr budget clang and MSVC
// enforce. Indexed by Profile; the Custom slot is unused.
inline constexpr auto kPresets = [] {
    std::array<Config, kProfiles.size()> out{};
    for (Profile p : kProfiles)
        if (auto c = build_preset(p)) out[std::to_underlying(p)] = *c;
    return out;
}();

[[nodiscard]] constexpr std::optional<Config> preset(Profile p) {
    if (p == Profile::Custom) return std::nullopt;
    return kPresets[std::to_underlying(p)];
}

} // namespace detail

// Every tool reachable and tool_search on the wire: what each block reads as
// written. For the gauge and the proofs; a request passes its plan's reach.
inline constexpr Reach kReachEverything{ToolSelection{detail::kAllTools}, true, true};

// What the token gauge and the Prefill pane assume a config reaches: its
// tools, with tool_search on the wire. Whether tool_search rides is the
// plan's call per provider and model, so they may price one sentence more.
[[nodiscard]] constexpr Reach assumed_reach(const Config& c) noexcept {
    return Reach{c.tools, true, advertises_tools(c)};
}

// Picking a profile overwrites every dial; picking Custom changes nothing.
[[nodiscard]] constexpr Config apply_profile(const Config& c, Profile p) {
    if (const auto preset = detail::preset(p)) return *preset;
    return c;
}

// The profile this config IS, by comparison with the presets; else Custom.
[[nodiscard]] constexpr Profile detect_profile(const Config& c) {
    for (Profile p : kProfiles)
        if (auto preset = detail::preset(p); preset && *preset == c) return p;
    return Profile::Custom;
}

// What a settings file without a "prefill" key means.
[[nodiscard]] constexpr Config default_config() {
    return apply_profile(Config{}, Profile::Agentty);
}

[[nodiscard]] constexpr std::string_view to_string(Profile p) noexcept {
    switch (p) {
        case Profile::None:    return "none";
        case Profile::Chat:    return "chat";
        case Profile::Draft:   return "draft";
        case Profile::Refine:  return "refine";
        case Profile::Build:   return "build";
        case Profile::Local:   return "local";
        case Profile::Agentty: return "agentty";
        case Profile::Custom:  return "custom";
    }
    std::terminate();
}

// Parses a preset name (settings, AGENTTY_PREFILL_PROFILE). "custom" is not a
// preset, so it does not parse; neither does anything unknown.
[[nodiscard]] constexpr std::optional<Profile> parse_profile(std::string_view s) noexcept {
    for (Profile p : kProfiles)
        if (p != Profile::Custom && to_string(p) == s) return p;
    return std::nullopt;
}

[[nodiscard]] constexpr std::string_view to_string(Identity i) noexcept {
    switch (i) {
        case Identity::Agentty: return "agentty";
        case Identity::Compact: return "compact";
        case Identity::None:    return "none";
        case Identity::Custom:  return "custom";
    }
    std::terminate();
}

[[nodiscard]] constexpr std::optional<Identity> parse_identity(std::string_view s) noexcept {
    for (Identity i : kIdentities)
        if (to_string(i) == s) return i;
    return std::nullopt;
}

// The tag each section is emitted in, and its persisted key.
[[nodiscard]] constexpr std::string_view tag_name(Section s) noexcept {
    switch (s) {
        case Section::FileEditing:        return "file-editing";
        case Section::Shell:              return "shell";
        case Section::OutputFormatting:   return "output-formatting";
        case Section::ToolBatching:       return "tool-batching";
        case Section::SearchStrategy:     return "search-strategy";
        case Section::ContextEconomy:     return "context-economy";
        case Section::BigCodebases:       return "big-codebases";
        case Section::InHouseLanguages:   return "in-house-languages";
        case Section::ConversationMemory: return "conversation-memory";
        case Section::ToolRules:          return "tool-rules";
        case Section::DoingWork:          return "doing-work";
        case Section::OutputRules:        return "output-rules";
        case Section::Environment:        return "environment";
        case Section::SandboxStanza:      return "sandbox";
        case Section::ShellNotes:         return "shell-notes";
        case Section::MemoryTools:        return "memory-tools";
        case Section::AgentsMd:           return "agents-md";
        case Section::ClaudeMd:           return "memory";
        case Section::LearnedMemory:      return "learned-memory";
        case Section::Skills:             return "skills";
        case Section::SmartMode:          return "smart-mode";
    }
    std::terminate();
}

[[nodiscard]] constexpr std::optional<Section> parse_section(std::string_view s) noexcept {
    for (Section x : kSections)
        if (tag_name(x) == s) return x;
    return std::nullopt;
}

// Tags agentty wraps user content in, and the retrieval notice's tag, besides
// the section tags above.
inline constexpr std::array<std::string_view, 8> kWrapperTags{
    "agents-md-global", "agents-md-package", "user-memory",
    "project-memory", "local-memory", "subagent", "retrieval-policy",
    "turn-size",
};

namespace detail {
[[nodiscard]] constexpr char lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}
[[nodiscard]] constexpr bool iequal(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (lower(a[i]) != lower(b[i])) return false;
    return true;
}
[[nodiscard]] constexpr bool tag_char(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
        || c == '-' || c == '_';
}
// Strict UTF-8: no overlongs, no surrogates, nothing past U+10FFFF.
[[nodiscard]] constexpr bool valid_utf8(std::string_view s) noexcept {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        std::size_t len = 0;
        unsigned lo = 0x80, hi = 0xBF;
        if (c < 0x80)                    len = 1;
        else if (c >= 0xC2 && c <= 0xDF) len = 2;
        else if (c == 0xE0)              { len = 3; lo = 0xA0; }
        else if (c >= 0xE1 && c <= 0xEC) len = 3;
        else if (c == 0xED)              { len = 3; hi = 0x9F; }
        else if (c >= 0xEE && c <= 0xEF) len = 3;
        else if (c == 0xF0)              { len = 4; lo = 0x90; }
        else if (c >= 0xF1 && c <= 0xF3) len = 4;
        else if (c == 0xF4)              { len = 4; hi = 0x8F; }
        else return false;
        if (i + len > s.size()) return false;
        for (std::size_t k = 1; k < len; ++k) {
            const auto b = static_cast<unsigned char>(s[i + k]);
            const unsigned min = k == 1 ? lo : 0x80, max = k == 1 ? hi : 0xBF;
            if (b < min || b > max) return false;
        }
        i += len;
    }
    return true;
}
[[nodiscard]] constexpr bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}
} // namespace detail

// True when `name` is a tag agentty itself emits, in any letter case.
[[nodiscard]] constexpr bool is_emitted_tag(std::string_view name) noexcept {
    for (Section s : kSections)
        if (detail::iequal(tag_name(s), name)) return true;
    for (std::string_view w : kWrapperTags)
        if (detail::iequal(w, name)) return true;
    return false;
}

// Neutralises closing tags of agentty's own blocks inside user text, so an
// AGENTS.md containing `</agents-md>` cannot end its block early and make the
// rest read as agentty's instructions. `</agents-md>` becomes
// `&lt;/agents-md>`; any other markup (`</div>`) is left alone.
[[nodiscard]] constexpr std::string escape_closing_tags(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '<' && i + 1 < text.size() && text[i + 1] == '/') {
            std::size_t start = i + 2;
            while (start < text.size() && detail::is_space(text[start])) ++start;
            std::size_t end = start;
            while (end < text.size() && detail::tag_char(text[end])) ++end;
            if (end > start && is_emitted_tag(text.substr(start, end - start))) {
                out += "&lt;/";
                i += 2;
                continue;
            }
        }
        out += text[i];
        ++i;
    }
    return out;
}

// What a custom identity file may fail on, in the order it is checked. The
// pane shows the reason; the turn then sends the agentty identity instead.
enum class IdentityError : std::uint8_t {
    Missing,       // no such file, or not a regular file
    OutsideRoot,   // resolves (through a symlink) outside the user root
    Unreadable,
    TooLarge,      // over kIdentityMaxBytes
    NotUtf8,
    Empty,         // nothing but whitespace
    NotApproved,   // these exact bytes were never approved
    Changed,       // approval only: the file changed after it was reviewed
};

inline constexpr std::size_t kIdentityMaxBytes = 64u * 1024u;
inline constexpr std::string_view kIdentityFileName = "IDENTITY.md";

[[nodiscard]] constexpr std::string_view to_string(IdentityError e) noexcept {
    switch (e) {
        case IdentityError::Missing:     return "missing";
        case IdentityError::OutsideRoot: return "outside the agentty home";
        case IdentityError::Unreadable:  return "unreadable";
        case IdentityError::TooLarge:    return "over 64 KiB";
        case IdentityError::NotUtf8:     return "not valid UTF-8";
        case IdentityError::Empty:       return "empty";
        case IdentityError::NotApproved: return "not approved";
        case IdentityError::Changed:     return "changed since review";
    }
    std::terminate();
}


// The checks that need only the bytes. `approved` is whether the store holds
// their content hash. On success: the text to send, trailing whitespace
// trimmed and closing tags escaped like any other user content.
[[nodiscard]] constexpr std::expected<std::string, IdentityError>
verify_identity(std::string_view bytes, bool approved) {
    if (bytes.size() > kIdentityMaxBytes) return std::unexpected(IdentityError::TooLarge);
    if (!detail::valid_utf8(bytes))       return std::unexpected(IdentityError::NotUtf8);
    std::size_t end = bytes.size();
    while (end > 0 && detail::is_space(bytes[end - 1])) --end;
    std::size_t begin = 0;
    while (begin < end && detail::is_space(bytes[begin])) ++begin;
    if (begin == end)                     return std::unexpected(IdentityError::Empty);
    if (!approved)                        return std::unexpected(IdentityError::NotApproved);
    return escape_closing_tags(bytes.substr(0, end));
}

[[nodiscard]] constexpr std::string_view to_string(ToolGroup g) noexcept {
    switch (g) {
        case ToolGroup::Core:      return "core";
        case ToolGroup::FsOps:     return "fs-ops";
        case ToolGroup::CodeIntel: return "code-intel";
        case ToolGroup::Refactor:  return "refactor";
        case ToolGroup::Verify:    return "verify";
        case ToolGroup::Plan:      return "plan";
        case ToolGroup::Git:       return "git";
        case ToolGroup::Process:   return "process";
        case ToolGroup::Docs:      return "docs";
        case ToolGroup::Data:      return "data";
        case ToolGroup::Web:       return "web";
        case ToolGroup::Memory:    return "memory";
        case ToolGroup::Agents:    return "agents";
        case ToolGroup::Other:     return "other";
    }
    std::terminate();
}

} // namespace agentty::prefill
