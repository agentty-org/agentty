// Compile-time laws over the prefill blocks (include/agentty/prefill/blocks).
// The blocks are hand-edited prose; these catch an edit that breaks the
// frame compose() relies on, or names a tool wrongly, at build time.

#include "agentty/domain/prefill_config.hpp"
#include "agentty/prefill/blocks/identity.hpp"
#include "agentty/prefill/blocks/no_tools.hpp"
#include "agentty/prefill/tool_mentions.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace agentty::prefill {
namespace {

namespace mn = mentions;

// One tagged block: opens with "<tag>\n", closes with "</tag>\n", the close
// tag occurs once and is the last line, and the text is valid UTF-8.
constexpr bool framed(std::string_view text, Section s) {
    const std::string_view tag = tag_name(s);
    if (!text.starts_with("<") || text.size() < 2 * tag.size() + 6) return false;
    if (text.substr(1, tag.size()) != tag || text[1 + tag.size()] != '>') return false;
    if (text[2 + tag.size()] != '\n') return false;
    const std::size_t close = text.size() - tag.size() - 4;
    if (text.substr(close, 2) != "</" || text.substr(close + 2, tag.size()) != tag
        || text.substr(close + 2 + tag.size()) != ">\n") return false;
    if (close == 0 || text[close - 1] != '\n') return false;
    for (std::size_t i = 0; i + 1 < close; ++i)
        if (text[i] == '<' && text[i + 1] == '/' && text.substr(i + 2, tag.size()) == tag
            && i + 2 + tag.size() < text.size() && text[i + 2 + tag.size()] == '>')
            return false;
    return detail::valid_utf8(text);
}

// Plain lines: one paragraph ending in exactly one newline, valid UTF-8.
constexpr bool one_line(std::string_view t) {
    return !t.empty() && t.ends_with("\n") && !t.ends_with("\n\n")
        && t.find('\n') == t.size() - 1 && detail::valid_utf8(t);
}

// Every marked text: the fixed sections and the identity lines.
constexpr std::array kIdentities{blocks::kAgenttyIdentity, blocks::kCompactIdentity};

// The first markup fault in any marked text, "" when there is none. The
// message names the fault, so a typo in a block reads as a compile error.
constexpr std::string first_fault() {
    for (Section s : kSections)
        if (const auto t = marked_block(s))
            if (auto f = mn::fault(*t); !f.empty()) return std::string{tag_name(s)} + ": " + f;
    for (auto t : kIdentities)
        if (auto f = mn::fault(t); !f.empty()) return "identity: " + f;
    return {};
}
static_assert(first_fault().empty(), first_fault());

// Turns `name` off in `on`; tool_search is the plan's bit, not a native.
constexpr void turn_off(Reach& on, std::string_view name) {
    if (name == kSearchTool) on.search = false;
    else on.natives.set_tool(name, false);
}

// Everything reachable except the `mask` bits clear among `tools`.
constexpr Reach all_but(const std::vector<std::string_view>& tools, std::size_t mask) {
    Reach on = mn::kEverything;
    for (std::size_t j = 0; j < tools.size(); ++j)
        if (!((mask >> j) & 1u)) turn_off(on, tools[j]);
    return on;
}

// Every tool a rendering names comes from a mark (parse rejects an unmarked
// one), so "names only sent tools" is: every emitted mark is sent.
constexpr bool names_only_sent(const mn::Marked& m, const Reach& on) {
    for (const auto& p : m.parts)
        if (p.ref && mn::detail::emitted(m, p.guard, p.fallback, on) && !mn::sent(on, p.text))
            return false;
    return true;
}

// A block may need only core tools, which every tooled preset sends, so a
// missing need drops a section only when the user turns a core tool off. The
// memory-tools section is about the memory tools, so it may need them.
constexpr bool need_allowed(Section s, std::string_view name) {
    const auto g = group_of(name);
    return g == ToolGroup::Core || (s == Section::MemoryTools && g == ToolGroup::Memory);
}

// The tools some guard of `m` tests: the only ones that change its text once
// its needs are on.
constexpr std::vector<std::string_view> guarded(const mn::Marked& m) {
    std::vector<std::string_view> out;
    for (const auto& g : m.guards)
        for (auto n : g.tools) mn::detail::add_once(out, n);
    return out;
}

// proof: exhaustive - with its needs on, over every on/off combination of the
// tools its guards test, the block renders framed and names only sent tools.
// With a need off it is not sent, so no other selection reaches the model.
constexpr bool section_law(Section s) {
    const auto m = mn::parse_checked(*marked_block(s));
    for (auto n : mn::needs(m))
        if (!need_allowed(s, n)) return false;
    const auto tools = guarded(m);
    if (tools.size() > 8) return false;   // 2^8 renders: past that, split the block
    for (std::size_t mask = 0; mask < (std::size_t{1} << tools.size()); ++mask) {
        const auto on = all_but(tools, mask);
        if (!mn::sendable(m, on)) return false;
        if (!framed(mn::render(m, on), s) || !names_only_sent(m, on)) return false;
    }
    return true;
}
static_assert(section_law(Section::FileEditing));
static_assert(section_law(Section::Shell));
static_assert(section_law(Section::OutputFormatting));
static_assert(section_law(Section::ToolBatching));
static_assert(section_law(Section::SearchStrategy));
static_assert(section_law(Section::ContextEconomy));
static_assert(section_law(Section::BigCodebases));
static_assert(section_law(Section::InHouseLanguages));
static_assert(section_law(Section::ConversationMemory));
static_assert(section_law(Section::ToolRules));
static_assert(section_law(Section::DoingWork));
static_assert(section_law(Section::OutputRules));
static_assert(section_law(Section::MemoryTools));

// proof: exhaustive - the list above covers every section with fixed text.
constexpr bool every_marked_section_has_a_law() {
    constexpr std::array checked{
        Section::FileEditing, Section::Shell, Section::OutputFormatting, Section::ToolBatching,
        Section::SearchStrategy, Section::ContextEconomy, Section::BigCodebases,
        Section::InHouseLanguages, Section::ConversationMemory, Section::ToolRules,
        Section::DoingWork, Section::OutputRules, Section::MemoryTools,
    };
    for (Section s : kSections) {
        bool listed = false;
        for (Section c : checked) listed = listed || c == s;
        if (marked_block(s).has_value() != listed) return false;
    }
    return true;
}
static_assert(every_marked_section_has_a_law());

// proof: exhaustive - the identity lines need no tool and stay one line under
// every combination of the tools they mention.
constexpr bool identity_law(std::string_view text) {
    const auto m = mn::parse_checked(text);
    if (!mn::needs(m).empty()) return false;
    const auto tools = guarded(m);
    for (std::size_t mask = 0; mask < (std::size_t{1} << tools.size()); ++mask) {
        const auto on = all_but(tools, mask);
        if (!one_line(mn::render(m, on)) || !names_only_sent(m, on)) return false;
    }
    return true;
}
static_assert(identity_law(blocks::kAgenttyIdentity));
static_assert(identity_law(blocks::kCompactIdentity));
static_assert(one_line(blocks::kNoTools));
static_assert(mn::parse(blocks::kNoTools).parts.size() == 1);   // no marks: sent with no tools

// evidence: witnesses - each fault class of the markup is rejected.
static_assert(mn::fault("use `@grep` and `@read`\n").empty());
static_assert(!mn::fault("use `@grpe`\n").empty());                     // unknown tool
static_assert(!mn::fault("use `grep` here\n").empty());                 // unmarked code span
static_assert(!mn::fault("call find_definition now\n").empty());        // unmarked _ name
static_assert(!mn::fault("{?task}fan out\n").empty());                  // unclosed guard
static_assert(!mn::fault("text{/}\n").empty());                         // stray close
static_assert(!mn::fault("a{:}b\n").empty());                           // stray else
static_assert(!mn::fault("{?task}a{:}b{:}c{/}\n").empty());             // second else
static_assert(!mn::fault("{?task}a{:}`@task`{/}\n").empty());           // fallback names its tool
static_assert(mn::fault("mail me@@example.org\n").empty());
static_assert(mn::render("mail me@@example.org", Reach{}) == "mail me@example.org");
static_assert(!mn::fault("{?toolsearch}x{/}\n").empty());               // guard on no tool
static_assert(mn::fault("{?tool_search}`@tool_search`{/}\n").empty());   // tool_search guards like any tool

// evidence: witnesses - guards pick a branch, nest, and needs() is what no
// guard covers.
constexpr Reach with(std::initializer_list<std::string_view> names) {
    Reach on;
    for (auto n : names) {
        if (n == kSearchTool) on.search = true;
        else on.natives.set_tool(n, true);
    }
    return on;
}
// tool_search is reachable only when the plan sends it: a mention needs it.
static_assert(mn::render("a{?tool_search} b `@tool_search`{/}.", with({"read"})) == "a.");
static_assert(mn::render("a{?tool_search} b `@tool_search`{/}.", with({"tool_search"}))
              == "a b `tool_search`.");
static_assert(!mn::sendable(mn::parse("use `@tool_search`"), with({"read"})));
constexpr std::string_view kNested = "`@grep`{?task}, `@task`{?skill} and `@skill`{/}{:}, alone{/}.";
static_assert(mn::render(kNested, with({"grep", "task", "skill"})) == "`grep`, `task` and `skill`.");
static_assert(mn::render(kNested, with({"grep", "task"})) == "`grep`, `task`.");
static_assert(mn::render(kNested, with({"grep", "skill"})) == "`grep`, alone.");
static_assert(mn::needs(mn::parse(kNested)) == std::vector<std::string_view>{"grep"});
static_assert(mn::fell_back(mn::parse(kNested), with({"grep"}))
              == std::vector<std::string_view>{"task"});
static_assert(mn::fell_back(mn::parse(kNested), with({"grep", "task"}))
              == std::vector<std::string_view>{"skill"});

// The marks were added without changing a byte the model sees: with every
// tool on, each block renders to the text it had before (FNV-1a of the
// pre-markup text). Prose edits re-pin the hash; a markup edit must not.
constexpr std::uint64_t fnv1a(std::string_view t) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (char c : t) h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
    return h;
}
struct Pinned { Section section; std::uint64_t hash; };
constexpr std::array kPinnedText{
    Pinned{Section::FileEditing, 0x73dcc5d9a712a75aull},
    Pinned{Section::Shell, 0xb31f3a338242e97full},
    Pinned{Section::OutputFormatting, 0x8c3c9ccd9711e965ull},
    Pinned{Section::ToolBatching, 0xe93ae900ad16f61aull},
    Pinned{Section::SearchStrategy, 0x692f2587c166f9f5ull},
    Pinned{Section::ContextEconomy, 0xfd35289ba0d2f59bull},
    Pinned{Section::BigCodebases, 0x34df8a0ede5aecb8ull},
    Pinned{Section::InHouseLanguages, 0xa51047067849403bull},
    Pinned{Section::ConversationMemory, 0xd3596b4f345720fbull},
    Pinned{Section::ToolRules, 0x0864a00ba6fda30dull},
    Pinned{Section::DoingWork, 0x3f5f30f20af1ae34ull},
    Pinned{Section::OutputRules, 0x76fb7f5570131cd3ull},
    Pinned{Section::MemoryTools, 0x7c7204ae068f34bcull},
};
// proof: exhaustive - every fixed section, and both identity lines.
constexpr bool all_on_is_unchanged() {
    const Reach all = mn::kEverything;
    for (const auto& p : kPinnedText)
        if (fnv1a(mn::render(*marked_block(p.section), all)) != p.hash) return false;
    return fnv1a(mn::render(blocks::kAgenttyIdentity, all)) == 0xd0b17d7f2875e04dull
        && fnv1a(mn::render(blocks::kCompactIdentity, all)) == 0xf40590ae828fdf9eull;
}
static_assert(all_on_is_unchanged());

// M1b: each preset keeps its tool groups, and its sections read correctly
// through their fallbacks. This table is what every preset gets, so a block
// edit or a preset edit that changes it fails here and is a deliberate choice.
// A preset never drops a section it turns on (no unmet need).
struct PresetFallback { Profile profile; Section section; std::string_view off; };
constexpr std::array kPresetFallbacks{
    PresetFallback{Profile::Draft,  Section::Shell,            "find_definition"},
    PresetFallback{Profile::Refine, Section::ToolBatching,     "process_poll"},
    PresetFallback{Profile::Refine, Section::ContextEconomy,   "web_fetch, remember"},
    PresetFallback{Profile::Build,  Section::ContextEconomy,   "web_fetch, remember"},
    PresetFallback{Profile::Build,  Section::BigCodebases,     "task"},
    PresetFallback{Profile::Build,  Section::InHouseLanguages, "skill"},
};

constexpr std::string joined(const std::vector<std::string_view>& v) {
    std::string out;
    for (auto n : v) out += (out.empty() ? "" : ", ") + std::string{n};
    return out;
}

// proof: exhaustive - over every preset and every section it turns on.
constexpr bool presets_match_fallback_table() {
    std::size_t seen = 0;
    for (Profile p : kProfiles) {
        if (p == Profile::Custom) continue;
        const Config c = apply_profile({}, p);
        for (Section s : kSections) {
            const auto marked = marked_block(s);
            if (!c.sections.has(s) || !marked) continue;
            const auto m = mn::parse_checked(*marked);
            // Whether tool_search rides is the plan's call; the table is the
            // case where it does, and with it off nothing more may break.
            if (!mn::sendable(m, Reach{c.tools, true}) || !mn::sendable(m, Reach{c.tools, false}))
                return false;
            const auto off = joined(mn::fell_back(m, Reach{c.tools, true}));
            bool listed = false;
            for (const auto& f : kPresetFallbacks)
                if (f.profile == p && f.section == s) { listed = true; if (f.off != off) return false; }
            if (listed) ++seen;
            else if (!off.empty()) return false;
        }
    }
    return seen == kPresetFallbacks.size();
}
static_assert(presets_match_fallback_table());

// evidence: witnesses - the shared predicate's outcomes, per preset; the
// local profile's tool-rules loses its tool_search line when no plan sends it.
static_assert(section_note(Section::ToolRules, Reach{apply_profile({}, Profile::Local).tools, false})
              == "`tool_search` off: shorter");
static_assert(section_note(Section::BigCodebases, Reach{apply_profile({}, Profile::Build).tools, true})
              == "`task` off: shorter");
static_assert(section_note(Section::BigCodebases, Reach{apply_profile({}, Profile::Agentty).tools, true}).empty());
static_assert(section_note(Section::Skills, Reach{apply_profile({}, Profile::Build).tools, true})
              == "`skill` or `read` off: not sent");

} // namespace
} // namespace agentty::prefill
