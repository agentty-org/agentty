#pragma once
// agentty::prefill - what an interactive TUI turn sends in front of the user's
// prompt: the identity line, each policy section, the context blocks, and which
// native tool groups are advertised. See blueprint.md.
//
// A profile is a named preset over these dials, the same shape as the sandbox
// posture (sandbox_config.hpp): apply_profile WRITES every dial, and
// detect_profile DERIVES the profile by comparing against the presets. Custom
// is never stored, so the label cannot disagree with the dials.
//
// Pure: no IO, no globals, no allocation outside ToolSelection's override list.

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

// A set of enumerators of E, as a bit mask. Equal sets have equal masks, so
// the defaulted == is set equality.
template <class E, std::size_t N>
class Flags {
    static_assert(N <= 32);

public:
    constexpr Flags() = default;
    constexpr Flags(std::initializer_list<E> es) noexcept {
        for (E e : es) set(e, true);
    }

    [[nodiscard]] constexpr bool has(E e) const noexcept { return (bits_ >> bit(e)) & 1u; }
    constexpr void set(E e, bool on) noexcept {
        if (on) bits_ |= std::uint32_t{1} << bit(e);
        else    bits_ &= ~(std::uint32_t{1} << bit(e));
    }
    [[nodiscard]] constexpr bool subset_of(Flags o) const noexcept {
        return (bits_ & ~o.bits_) == 0;
    }
    [[nodiscard]] constexpr bool empty() const noexcept { return bits_ == 0; }
    [[nodiscard]] constexpr Flags operator|(Flags o) const noexcept {
        Flags r;
        r.bits_ = bits_ | o.bits_;
        return r;
    }

    friend constexpr bool operator==(Flags, Flags) = default;

private:
    // Enum values only come from the enumerator lists above; a value past N
    // would make the shift UB, so it is a broken invariant.
    [[nodiscard]] static constexpr std::uint32_t bit(E e) noexcept {
        const auto i = static_cast<std::uint32_t>(std::to_underlying(e));
        if (i >= N) std::terminate();
        return i;
    }
    std::uint32_t bits_ = 0;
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

[[nodiscard]] constexpr ToolGroup group_of(std::string_view native_name) noexcept {
    for (const auto& e : kToolTable)
        if (e.name == native_name) return e.group;
    return ToolGroup::Other;
}

// Which native tools are advertised: whole groups, plus per-tool exceptions
// from the Wire tools sub-pane. A set quotient: `toggled_` holds exactly the
// tools whose state differs from their group, sorted and unique, so one
// selection has one representation and the defaulted == is its equality.
class ToolSelection {
public:
    constexpr ToolSelection() = default;
    constexpr explicit ToolSelection(ToolGroupSet groups) noexcept : groups_(groups) {}

    [[nodiscard]] constexpr ToolGroupSet groups() const noexcept { return groups_; }
    [[nodiscard]] constexpr bool has_exceptions() const noexcept { return !toggled_.empty(); }
    [[nodiscard]] constexpr const std::vector<std::string>& exceptions() const noexcept {
        return toggled_;
    }

    [[nodiscard]] constexpr bool enabled(std::string_view native_name) const {
        return groups_.has(group_of(native_name)) != is_toggled(native_name);
    }

    // A group switch sets every tool in the group, so its exceptions go.
    constexpr void set_group(ToolGroup g, bool on) {
        groups_.set(g, on);
        std::erase_if(toggled_, [g](const std::string& n) { return group_of(n) == g; });
    }

    constexpr void set_tool(std::string_view native_name, bool on) {
        const bool group_on = groups_.has(group_of(native_name));
        const auto at = lower_bound(native_name);
        const bool present = at != toggled_.end() && *at == native_name;
        if (on != group_on && !present) toggled_.insert(at, std::string{native_name});
        if (on == group_on && present) toggled_.erase(at);
    }

    friend constexpr bool operator==(const ToolSelection&, const ToolSelection&) = default;

private:
    [[nodiscard]] constexpr std::vector<std::string>::const_iterator
    lower_bound(std::string_view n) const {
        auto it = toggled_.begin();
        while (it != toggled_.end() && std::string_view{*it} < n) ++it;
        return it;
    }
    [[nodiscard]] constexpr bool is_toggled(std::string_view n) const {
        const auto it = lower_bound(n);
        return it != toggled_.end() && *it == n;
    }

    ToolGroupSet groups_;
    std::vector<std::string> toggled_;
};

struct Config {
    Identity identity = Identity::Agentty;
    SectionSet sections;
    ToolSelection tools;
    bool mcp = false;   // MCP tools as a whole; which ones is the Plugins pane's call

    friend constexpr bool operator==(const Config&, const Config&) = default;
};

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
[[nodiscard]] constexpr std::optional<Config> preset(Profile p) {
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

} // namespace detail

// Picking a profile overwrites every dial; picking Custom changes nothing.
[[nodiscard]] constexpr Config apply_profile(const Config& c, Profile p) {
    if (auto preset = detail::preset(p)) return *std::move(preset);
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

// Tags agentty wraps user content in, besides the section tags above.
inline constexpr std::array<std::string_view, 6> kWrapperTags{
    "agents-md-global", "agents-md-package", "user-memory",
    "project-memory", "local-memory", "subagent",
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
            while (start < text.size() && text[start] == ' ') ++start;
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

[[nodiscard]] constexpr std::optional<ToolGroup> parse_tool_group(std::string_view s) noexcept {
    for (ToolGroup g : kToolGroups)
        if (to_string(g) == s) return g;
    return std::nullopt;
}

} // namespace agentty::prefill
