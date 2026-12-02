// agentty::prefill - compile-time checks of the profile laws. Everything in the
// header is constexpr; this translation unit exists so the checks are paid once.

#include "agentty/domain/prefill_config.hpp"

#include <array>
#include <string_view>
#include <tuple>

#include <maya/runtime.hpp>   // maya::Sendable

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
        if (!lo.tools.subset_of(hi.tools)) return false;
        if (lo.mcp && !hi.mcp) return false;
        if (lo.identity != hi.identity) return false;
    }
    return true;
}
static_assert(ladder_is_cumulative());

// proof: exhaustive - every preset sets whole groups and no custom identity.
constexpr bool presets_are_plain() {
    for (Profile p : kProfiles) {
        if (p == Profile::Custom) continue;
        const Config c = *detail::preset(p);
        if (!c.tools.whole_groups() || c.identity == Identity::Custom) return false;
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

// proof: exhaustive - the tool table names each tool once, never as Other,
// and tool_index finds each entry at its own position.
constexpr bool tool_table_well_formed() {
    for (std::size_t i = 0; i < kToolTable.size(); ++i) {
        if (kToolTable[i].group == ToolGroup::Other) return false;
        if (tool_index(kToolTable[i].name) != i) return false;
        for (std::size_t j = i + 1; j < kToolTable.size(); ++j)
            if (kToolTable[i].name == kToolTable[j].name) return false;
    }
    return true;
}
static_assert(tool_table_well_formed());
static_assert(group_of("not_a_tool") == ToolGroup::Other);

// proof: exhaustive - one value per advertised set. Turning a group on and
// turning each of its tools on one by one give equal selections, for every
// group; toggling a tool away and back restores the value. Two asserts, as
// the constexpr step budget is per evaluation and each walks names.
constexpr bool group_equals_its_tools() {
    for (ToolGroup g : kToolGroups) {
        ToolSelection by_group{}, by_tool{};
        by_group.set_group(g, true);
        for (const auto& e : kToolTable)
            if (e.group == g) by_tool.set_tool(e.name, true);
        if (g == ToolGroup::Other) by_tool.set_tool("not_in_the_table", true);
        if (!(by_group == by_tool)) return false;
        if (!by_group.groups().has(g) || !by_group.whole_groups()) return false;
    }
    return true;
}
static_assert(group_equals_its_tools());

constexpr bool tool_toggle_round_trips() {
    for (const auto& e : kToolTable) {
        ToolSelection a = ToolSelection{detail::kAllTools};
        const ToolSelection before = a;
        a.set_tool(e.name, false);
        if (a.enabled(e.name) || a == before) return false;
        a.set_tool(e.name, true);
        if (!(a == before)) return false;
    }
    return true;
}
static_assert(tool_toggle_round_trips());

// proof: exhaustive - == is "advertises the same tools": for every pair of
// presets, equal selections agree on every listed tool and vice versa.
// tool_table_well_formed proves enabled(kToolTable[i].name) reads on[i], so
// the per-tool check indexes directly instead of re-searching by name (the
// name search here alone was ~3M constexpr steps).
constexpr bool equality_is_same_tools() {
    for (Profile p : kProfiles)
        for (Profile q : kProfiles) {
            if (p == Profile::Custom || q == Profile::Custom) continue;
            const auto a = detail::preset(p)->tools, b = detail::preset(q)->tools;
            bool same = a.other == b.other;
            for (std::size_t i = 0; i < kToolTable.size(); ++i) same = same && a.on[i] == b.on[i];
            if (same != (a == b)) return false;
        }
    return true;
}
static_assert(equality_is_same_tools());

// proof: by construction - every field is public and owned, so jaal walks it
// and no opt-in is needed. None is tuple-like, which jaal would treat as opaque.
static_assert(maya::Sendable<Config>);
template <class T>
concept tuple_like = requires { std::tuple_size<T>::value; };
static_assert(!tuple_like<Config> && !tuple_like<ToolSelection> && !tuple_like<SectionSet>
              && !tuple_like<ToolGroupSet>);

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
        && escape_closing_tags("</\tmemory>") == "&lt;/\tmemory>"
        && escape_closing_tags("</\r\nagents-md>") == "&lt;/\r\nagents-md>"
        && escape_closing_tags("a</") == "a</";
}
static_assert(escape_witnesses());

// evidence: witnesses - one case per IdentityError the bytes can produce,
// plus the boundaries of each check. The 64 KiB cap boundaries live in
// tests/prefill_config_test.cpp: building and UTF-8-walking 64 KiB costs
// millions of constexpr steps, past what clang and MSVC allow.
constexpr bool identity_witnesses() {
    using E = IdentityError;
    auto err = [](std::string_view b, bool ok, E e) {
        const auto r = verify_identity(b, ok);
        return !r && r.error() == e;
    };
    return err("", true, E::Empty)
        && err(" \n\t \r\n", true, E::Empty)
        && err("bad \xC3", true, E::NotUtf8)            // truncated sequence
        && err("\xC0\xAF", true, E::NotUtf8)            // overlong '/'
        && err("\xED\xA0\x80", true, E::NotUtf8)        // surrogate
        && err("\xF4\x90\x80\x80", true, E::NotUtf8)    // past U+10FFFF
        && verify_identity("caf\xC3\xA9 \xF0\x9F\x99\x82", true).has_value()
        && err("I am a persona.", false, E::NotApproved)
        && verify_identity("I am a persona.\n\n", true) == "I am a persona."
        && verify_identity("x </agents-md> y", true) == "x &lt;/agents-md> y";
}
static_assert(identity_witnesses());

} // namespace
} // namespace agentty::prefill
