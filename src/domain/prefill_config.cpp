// agentty::prefill - compile-time checks of the profile laws. Everything in the
// header is constexpr; this translation unit exists so the checks are paid once.

#include "agentty/domain/prefill_config.hpp"

#include <array>
#include <string_view>

namespace agentty::prefill {
namespace {

// Every preset, plus the empty config, as base values for the laws below.
constexpr std::array<Config, kProfiles.size()> bases() {
    std::array<Config, kProfiles.size()> out{};
    for (std::size_t i = 0; i < kProfiles.size(); ++i)
        out[i] = apply_profile(Config{}, kProfiles[i]);   // Custom keeps Config{}
    return out;
}

// proof: exhaustive - every (base, profile) pair.
constexpr bool apply_then_detect_round_trips() {
    for (const Config& c : bases())
        for (Profile p : kProfiles)
            if (p != Profile::Custom && detect_profile(apply_profile(c, p)) != p) return false;
    return true;
}
static_assert(apply_then_detect_round_trips());

// proof: by construction (apply_profile returns `c` when there is no preset);
// checked exhaustively over the bases.
constexpr bool custom_changes_nothing() {
    for (const Config& c : bases())
        if (!(apply_profile(c, Profile::Custom) == c)) return false;
    return true;
}
static_assert(custom_changes_nothing());

// proof: exhaustive - presets are pairwise distinct, so detection is unambiguous.
constexpr bool presets_distinct() {
    for (Profile a : kProfiles)
        for (Profile b : kProfiles) {
            if (a == b || a == Profile::Custom || b == Profile::Custom) continue;
            if (*detail::preset(a) == *detail::preset(b)) return false;
        }
    return true;
}
static_assert(presets_distinct());

// proof: exhaustive - the ladder is cumulative in sections, tool groups and
// MCP. `none` and `local` are not rungs.
constexpr bool ladder_is_cumulative() {
    constexpr std::array rungs{Profile::Chat, Profile::Draft, Profile::Refine,
                               Profile::Build, Profile::Agentty};
    for (std::size_t i = 0; i + 1 < rungs.size(); ++i) {
        const Config lo = *detail::preset(rungs[i]);
        const Config hi = *detail::preset(rungs[i + 1]);
        if (!lo.sections.subset_of(hi.sections)) return false;
        if (!lo.tools.groups().subset_of(hi.tools.groups())) return false;
        if (lo.mcp && !hi.mcp) return false;
        if (lo.identity != hi.identity) return false;
    }
    return true;
}
static_assert(ladder_is_cumulative());

// proof: exhaustive - no preset carries per-tool exceptions or a custom identity.
constexpr bool presets_are_plain() {
    for (Profile p : kProfiles) {
        if (p == Profile::Custom) continue;
        const Config c = *detail::preset(p);
        if (c.tools.has_exceptions() || c.identity == Identity::Custom) return false;
    }
    return true;
}
static_assert(presets_are_plain());

static_assert(detect_profile(default_config()) == Profile::Agentty);

// proof: exhaustive over the enumerators - names round-trip, which also makes
// them injective; "custom" is not a preset name.
constexpr bool names_round_trip() {
    for (Profile p : kProfiles)
        if (p != Profile::Custom && parse_profile(to_string(p)) != p) return false;
    for (Identity i : kIdentities)
        if (parse_identity(to_string(i)) != i) return false;
    for (Section s : kSections)
        if (parse_section(tag_name(s)) != s) return false;
    for (ToolGroup g : kToolGroups)
        if (parse_tool_group(to_string(g)) != g) return false;
    return true;
}
static_assert(names_round_trip());
static_assert(!parse_profile("custom").has_value());
static_assert(!parse_profile("").has_value() && !parse_profile("Agentty").has_value());

// proof: exhaustive - no section tag is a tag that chat templates emit
// (Qwen3, Hermes, Qwen3-Coder), which a model could read as template structure.
constexpr bool tags_avoid_template_tags() {
    constexpr std::array<std::string_view, 6> reserved{
        "tools", "tool_call", "tool_response", "think", "function", "parameter"};
    for (Section s : kSections)
        for (std::string_view r : reserved)
            if (tag_name(s) == r) return false;
    return true;
}
static_assert(tags_avoid_template_tags());

// proof: exhaustive - the tool table names each tool once, never as Other.
constexpr bool tool_table_well_formed() {
    for (std::size_t i = 0; i < kToolTable.size(); ++i) {
        if (kToolTable[i].group == ToolGroup::Other) return false;
        for (std::size_t j = i + 1; j < kToolTable.size(); ++j)
            if (kToolTable[i].name == kToolTable[j].name) return false;
    }
    return true;
}
static_assert(tool_table_well_formed());
static_assert(group_of("not_a_tool") == ToolGroup::Other);

// evidence: witnesses - ToolSelection keeps one representation per selection.
constexpr bool tool_selection_is_canonical() {
    const ToolSelection base{ToolGroupSet{ToolGroup::Core}};

    // A no-op toggle stores nothing.
    ToolSelection a = base;
    a.set_tool("read", true);
    a.set_tool("git_log", false);
    if (!(a == base)) return false;

    // Toggle away and back: the exception is removed again.
    a.set_tool("read", false);
    if (a.enabled("read") || !a.has_exceptions()) return false;
    a.set_tool("read", true);
    if (!(a == base)) return false;

    // Insertion order does not matter.
    ToolSelection b = base, c = base;
    b.set_tool("git_log", true);  b.set_tool("edit", false);
    c.set_tool("edit", false);    c.set_tool("git_log", true);
    if (!(b == c) || !b.enabled("git_log") || b.enabled("edit")) return false;

    // A group switch drops that group's exceptions and keeps the others.
    b.set_group(ToolGroup::Core, true);
    if (b.exceptions().size() != 1 || !b.enabled("edit") || !b.enabled("git_log")) return false;
    b.set_group(ToolGroup::Git, false);
    return b == base;
}
static_assert(tool_selection_is_canonical());

// evidence: witnesses - any edit off a preset reports Custom.
constexpr bool edits_report_custom() {
    Config c = default_config();
    c.identity = Identity::Custom;
    if (detect_profile(c) != Profile::Custom) return false;

    c = default_config();
    c.tools.set_tool("web_search", false);
    if (detect_profile(c) != Profile::Custom) return false;
    c.tools.set_tool("web_search", true);
    if (detect_profile(c) != Profile::Agentty) return false;

    c = apply_profile(c, Profile::Draft);
    c.mcp = true;
    if (detect_profile(c) != Profile::Custom) return false;
    c.mcp = false;
    c.sections.set(Section::Shell, false);
    return detect_profile(c) == Profile::Custom;
}
static_assert(edits_report_custom());

// proof: exhaustive - every tag agentty emits is escaped when closed, in any
// case and with leading spaces; no wrapper tag collides with a section tag.
constexpr bool every_emitted_tag_escapes() {
    auto closes = [](std::string_view name) {
        std::string in = "x</";
        in += name;
        in += ">y";
        std::string want = "x&lt;/";
        want += name;
        want += ">y";
        return escape_closing_tags(in) == want;
    };
    for (Section s : kSections)
        if (!closes(tag_name(s))) return false;
    for (std::string_view w : kWrapperTags) {
        if (!closes(w)) return false;
        for (Section s : kSections)
            if (tag_name(s) == w) return false;
    }
    return true;
}
static_assert(every_emitted_tag_escapes());

// evidence: witnesses - other markup is untouched; escaping is idempotent.
constexpr bool escape_witnesses() {
    const std::string_view cases[] = {
        "", "plain text", "</div> <br/> a</b", "<agents-md>", "</agents-mdx>",
        "</", "<", "a < b and c </ d", "</AGENTS-MD >", "</  memory>",
        "</learned-memory scope=\"user\">",
    };
    for (std::string_view c : cases) {
        const std::string once = escape_closing_tags(c);
        if (escape_closing_tags(once) != once) return false;
    }
    return escape_closing_tags("</div></agents-md>") == "</div>&lt;/agents-md>"
        && escape_closing_tags("</agents-mdx>") == "</agents-mdx>"
        && escape_closing_tags("<agents-md>") == "<agents-md>"
        && escape_closing_tags("</AGENTS-MD >") == "&lt;/AGENTS-MD >"
        && escape_closing_tags("</  memory>") == "&lt;/  memory>"
        && escape_closing_tags("a</") == "a</";
}
static_assert(escape_witnesses());

} // namespace
} // namespace agentty::prefill
