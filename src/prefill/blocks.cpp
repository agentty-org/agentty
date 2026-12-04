// Compile-time laws over the prefill blocks (include/agentty/prefill/blocks).
// The blocks are hand-edited prose; these catch an edit that breaks the
// frame compose() relies on, or names a tool wrongly, at build time.
//
// Every law runs on one block per static_assert, parsing it once: clang and
// MSVC stop constant evaluation at 2^20 steps (GCC at 2^25), and the release
// build is clang. A law over all blocks at once does not fit.

#include "agentty/domain/prefill_config.hpp"
#include "agentty/domain/static_assert_msg.hpp"
#include "agentty/prefill/blocks/identity.hpp"
#include "agentty/prefill/blocks/no_tools.hpp"
#include "agentty/prefill/sections.hpp"
#include "agentty/prefill/tool_mentions.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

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

// framed()'s ends only: opens with "<tag>\n" and ends with "\n</tag>\n". A
// render keeps the source's text minus dropped clauses, so with source_law
// below this is framed() of every render.
constexpr bool framed_ends(std::string_view text, Section s) {
    const std::string_view tag = tag_name(s);
    if (text.size() < 2 * tag.size() + 7) return false;
    const auto open = text.substr(0, tag.size() + 3);
    const auto close = text.substr(text.size() - tag.size() - 5);
    return open.starts_with("<") && open.substr(1, tag.size()) == tag && open.ends_with(">\n")
        && close.starts_with("\n</") && close.substr(3, tag.size()) == tag && close.ends_with(">\n");
}

// Plain lines: one paragraph ending in exactly one newline, valid UTF-8.
constexpr bool one_line(std::string_view t) {
    return !t.empty() && t.ends_with("\n") && !t.ends_with("\n\n")
        && t.find('\n') == t.size() - 1 && detail::valid_utf8(t);
}

// ── 1. Every marked text is well formed (message names block and text) ──

constexpr std::string fault_of(Section s) {
    if (auto f = mn::fault(*marked_block(s)); !f.empty()) return std::string{tag_name(s)} + ": " + f;
    return {};
}
#define AGENTTY_BLOCK_PARSES(S) AGENTTY_STATIC_ASSERT_MSG(fault_of(S).empty(), fault_of(S))
AGENTTY_BLOCK_PARSES(Section::FileEditing);
AGENTTY_BLOCK_PARSES(Section::Shell);
AGENTTY_BLOCK_PARSES(Section::OutputFormatting);
AGENTTY_BLOCK_PARSES(Section::ToolBatching);
AGENTTY_BLOCK_PARSES(Section::SearchStrategy);
AGENTTY_BLOCK_PARSES(Section::ContextEconomy);
AGENTTY_BLOCK_PARSES(Section::BigCodebases);
AGENTTY_BLOCK_PARSES(Section::InHouseLanguages);
AGENTTY_BLOCK_PARSES(Section::ConversationMemory);
AGENTTY_BLOCK_PARSES(Section::ToolRules);
AGENTTY_BLOCK_PARSES(Section::DoingWork);
AGENTTY_BLOCK_PARSES(Section::OutputRules);
AGENTTY_BLOCK_PARSES(Section::MemoryTools);
#undef AGENTTY_BLOCK_PARSES
AGENTTY_STATIC_ASSERT_MSG(mn::fault(blocks::kAgenttyIdentity).empty(), mn::fault(blocks::kAgenttyIdentity));
AGENTTY_STATIC_ASSERT_MSG(mn::fault(blocks::kCompactIdentity).empty(), mn::fault(blocks::kCompactIdentity));

// ── 2. Per-section laws ──

// Turns `name` off in `on`; tool_search is the plan's bit, not a native.
constexpr void turn_off(Reach& on, std::string_view name) {
    if (name == kSearchTool) on.search = false;
    else on.natives.set_tool(name, false);
}

// Everything reachable except the `mask` bits clear among `tools`.
constexpr Reach all_but(const std::vector<std::string_view>& tools, std::size_t mask) {
    Reach on = kReachEverything;
    for (std::size_t j = 0; j < tools.size(); ++j)
        if (!((mask >> j) & 1u)) turn_off(on, tools[j]);
    return on;
}

// Every tool a rendering names comes from a mark (parse rejects an unmarked
// one), so "names only reached tools" is: every emitted mark is reached.
constexpr bool names_only_sent(const mn::Marked& m, const Reach& on) {
    for (const auto& p : m.parts)
        if (p.ref && mn::detail::emitted(m, p.guard, p.fallback, on) && !mn::sent(on, p.text))
            return false;
    return true;
}

// The tools a block may need: the ones it is about. A block that needs a
// tool is dropped without it, so advice a read-only subagent also uses
// (batching, context economy, search) needs only read and grep.
constexpr bool need_allowed(Section s, std::string_view name) {
    const auto any_of = [&](std::initializer_list<std::string_view> ns) {
        for (auto n : ns) if (n == name) return true;
        return false;
    };
    switch (s) {
        case Section::FileEditing:
        case Section::DoingWork:        return any_of({"read", "write", "edit"});
        case Section::ToolRules:        return any_of({"write", "edit"});
        case Section::Shell:            return any_of({"shell", "read", "grep", "glob", "list_dir"});
        case Section::MemoryTools:      return any_of({"remember"});
        case Section::InHouseLanguages: return any_of({"grep", "glob"});
        case Section::SearchStrategy:
        case Section::ContextEconomy:
        case Section::BigCodebases:     return any_of({"read", "grep"});
        case Section::OutputFormatting:
        case Section::ToolBatching:
        case Section::ConversationMemory:
        case Section::OutputRules:
        case Section::Environment:
        case Section::SandboxStanza:
        case Section::ShellNotes:
        case Section::AgentsMd:
        case Section::ClaudeMd:
        case Section::LearnedMemory:
        case Section::Skills:
        case Section::SmartMode:        return false;
    }
    return false;
}

// The tools some guard tests: the only ones that change the text once its
// needs are met.
constexpr std::vector<std::string_view> guarded(const mn::Marked& m) {
    std::vector<std::string_view> out;
    for (const auto& g : m.guards)
        for (auto n : g.tools) mn::detail::add_once(out, n);
    return out;
}

// proof: exhaustive - it needs only the tools it is about, and with them on,
// over every on/off combination of the tools its guards test (tool_search
// included), the block renders framed and names only reached tools. With a
// need off it is not sent, so no other combination reaches the model. The
// combinations are checked in slices of 4, one static_assert each, to stay
// inside clang's and MSVC's per-assert step budget.
constexpr std::size_t kSlice = 4;
constexpr bool section_law(Section s, std::size_t slice) {
    const auto m = mn::parse_checked(*marked_block(s));
    if (slice == 0)
        for (auto n : mn::needs(m))
            if (!need_allowed(s, n)) return false;
    const auto tools = guarded(m);
    if (tools.size() > 6) return false;   // 64 renders: past that, split the block
    const std::size_t end = std::size_t{1} << tools.size();
    for (std::size_t mask = slice * kSlice; mask < end && mask < (slice + 1) * kSlice; ++mask) {
        const auto on = all_but(tools, mask);
        if (!mn::sendable(m, on)) return false;
        if (!framed_ends(mn::render(m, on), s) || !names_only_sent(m, on)) return false;
    }
    return true;
}
// The parts of framed() no combination can change, checked once on the
// everything-on render: a guard only drops text, so no stray close tag or
// bad UTF-8 can appear in a smaller render that this one lacks.
constexpr bool source_law(Section s) {
    return framed(mn::render(mn::parse_checked(*marked_block(s)), kReachEverything), s);
}
static_assert(source_law(Section::FileEditing));
static_assert(source_law(Section::Shell));
static_assert(source_law(Section::OutputFormatting));
static_assert(source_law(Section::ToolBatching));
static_assert(source_law(Section::SearchStrategy));
static_assert(source_law(Section::ContextEconomy));
static_assert(source_law(Section::BigCodebases));
static_assert(source_law(Section::InHouseLanguages));
static_assert(source_law(Section::ConversationMemory));
static_assert(source_law(Section::ToolRules));
static_assert(source_law(Section::DoingWork));
static_assert(source_law(Section::OutputRules));
static_assert(source_law(Section::MemoryTools));
// How many slices a section's combinations take: the macro asserts 16, and
// a section that would need more fails slices(S) <= 16.
constexpr std::size_t slices(Section s) {
    return ((std::size_t{1} << guarded(mn::parse_checked(*marked_block(s))).size()) + kSlice - 1) / kSlice;
}
#define AGENTTY_SECTION_LAW(S)                                              \
    static_assert(section_law(S, 0)); static_assert(section_law(S, 1));    \
    static_assert(section_law(S, 2)); static_assert(section_law(S, 3));    \
    static_assert(section_law(S, 4)); static_assert(section_law(S, 5));    \
    static_assert(section_law(S, 6)); static_assert(section_law(S, 7));    \
    static_assert(section_law(S, 8)); static_assert(section_law(S, 9));    \
    static_assert(section_law(S, 10)); static_assert(section_law(S, 11));  \
    static_assert(section_law(S, 12)); static_assert(section_law(S, 13));  \
    static_assert(section_law(S, 14)); static_assert(section_law(S, 15));  \
    static_assert(slices(S) <= 16)
AGENTTY_SECTION_LAW(Section::FileEditing);
AGENTTY_SECTION_LAW(Section::Shell);
AGENTTY_SECTION_LAW(Section::OutputFormatting);
AGENTTY_SECTION_LAW(Section::ToolBatching);
AGENTTY_SECTION_LAW(Section::SearchStrategy);
AGENTTY_SECTION_LAW(Section::ContextEconomy);
AGENTTY_SECTION_LAW(Section::BigCodebases);
AGENTTY_SECTION_LAW(Section::InHouseLanguages);
AGENTTY_SECTION_LAW(Section::ConversationMemory);
AGENTTY_SECTION_LAW(Section::ToolRules);
AGENTTY_SECTION_LAW(Section::DoingWork);
AGENTTY_SECTION_LAW(Section::OutputRules);
AGENTTY_SECTION_LAW(Section::MemoryTools);
#undef AGENTTY_SECTION_LAW

// proof: exhaustive - the per-section lists in this file cover exactly the
// sections with fixed text (checked here once; the lists are hand-written).
constexpr std::array kFixedSections{
    Section::FileEditing, Section::Shell, Section::OutputFormatting, Section::ToolBatching,
    Section::SearchStrategy, Section::ContextEconomy, Section::BigCodebases,
    Section::InHouseLanguages, Section::ConversationMemory, Section::ToolRules,
    Section::DoingWork, Section::OutputRules, Section::MemoryTools,
};
constexpr bool every_marked_section_is_listed() {
    for (Section s : kSections) {
        bool listed = false;
        for (Section c : kFixedSections) listed = listed || c == s;
        if (marked_block(s).has_value() != listed) return false;
    }
    return true;
}
static_assert(every_marked_section_is_listed());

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

// ── 3. The marks did not change a byte the model sees ──

// With everything reachable, each block renders to the text it had before
// the marks (FNV-1a of the pre-markup text). A prose edit re-pins its hash; a
// markup edit must not.
constexpr std::uint64_t fnv1a(std::string_view t) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (char c : t) h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ull;
    return h;
}
constexpr bool unchanged(std::string_view marked, std::uint64_t hash) {
    return fnv1a(mn::render(mn::parse_checked(marked), kReachEverything)) == hash;
}
// proof: exhaustive - one assert per fixed section and identity line.
static_assert(unchanged(blocks::kFileEditing, 0x73dcc5d9a712a75aull));
static_assert(unchanged(blocks::kShell, 0xb31f3a338242e97full));
static_assert(unchanged(blocks::kOutputFormatting, 0x8c3c9ccd9711e965ull));
static_assert(unchanged(blocks::kToolBatching, 0xe93ae900ad16f61aull));
static_assert(unchanged(blocks::kSearchStrategy, 0x692f2587c166f9f5ull));
static_assert(unchanged(blocks::kContextEconomy, 0xfd35289ba0d2f59bull));
static_assert(unchanged(blocks::kBigCodebases, 0x34df8a0ede5aecb8ull));
static_assert(unchanged(blocks::kInHouseLanguages, 0xa51047067849403bull));
static_assert(unchanged(blocks::kConversationMemory, 0xd3596b4f345720fbull));
static_assert(unchanged(blocks::kToolRules, 0x0864a00ba6fda30dull));
static_assert(unchanged(blocks::kDoingWork, 0x3f5f30f20af1ae34ull));
static_assert(unchanged(blocks::kOutputRules, 0x76fb7f5570131cd3ull));
static_assert(unchanged(blocks::kMemoryTools, 0x7c7204ae068f34bcull));
static_assert(unchanged(blocks::kAgenttyIdentity, 0xd0b17d7f2875e04dull));
static_assert(unchanged(blocks::kCompactIdentity, 0xf40590ae828fdf9eull));

// ── 4. M1b: what each preset reads ──

// Presets keep their tool groups; each section they turn on reads correctly
// through its fallbacks. This table is what every preset gets, so a block or
// preset edit that changes it fails here and is a deliberate choice.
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

// proof: exhaustive - for one section, over every preset that turns it on:
// it is sent with tool_search on the wire or off (the plan's call), and it
// falls back exactly as the table says.
constexpr bool presets_hold(Section s) {
    const auto m = mn::parse_checked(*marked_block(s));
    for (Profile p : kProfiles) {
        if (p == Profile::Custom) continue;
        const Config c = apply_profile({}, p);
        if (!c.sections.has(s)) continue;
        if (!mn::sendable(m, Reach{c.tools, true, true}) || !mn::sendable(m, Reach{c.tools, false, true}))
            return false;
        std::string_view want;
        for (const auto& f : kPresetFallbacks)
            if (f.profile == p && f.section == s) want = f.off;
        if (joined(mn::fell_back(m, Reach{c.tools, true, true})) != want) return false;
    }
    return true;
}
static_assert(presets_hold(Section::FileEditing));
static_assert(presets_hold(Section::Shell));
static_assert(presets_hold(Section::OutputFormatting));
static_assert(presets_hold(Section::ToolBatching));
static_assert(presets_hold(Section::SearchStrategy));
static_assert(presets_hold(Section::ContextEconomy));
static_assert(presets_hold(Section::BigCodebases));
static_assert(presets_hold(Section::InHouseLanguages));
static_assert(presets_hold(Section::ConversationMemory));
static_assert(presets_hold(Section::ToolRules));
static_assert(presets_hold(Section::DoingWork));
static_assert(presets_hold(Section::OutputRules));
static_assert(presets_hold(Section::MemoryTools));

// proof: exhaustive - every table row names a preset that turns its section
// on, so no row is dead (presets_hold checks what the rows say).
constexpr bool fallback_rows_live() {
    for (const auto& f : kPresetFallbacks)
        if (!apply_profile({}, f.profile).sections.has(f.section) || !marked_block(f.section)) return false;
    return true;
}
static_assert(fallback_rows_live());

// ── 5. The engine: evidence: witnesses ──

// Each fault class of the markup is rejected.
static_assert(mn::fault("use `@grep` and `@read`\n").empty());
static_assert(!mn::fault("use `@grpe`\n").empty());                     // unknown tool
static_assert(!mn::fault("use `grep` here\n").empty());                 // unmarked code span
static_assert(!mn::fault("call find_definition now\n").empty());        // unmarked _ name
static_assert(!mn::fault("{?task}fan out\n").empty());                  // unclosed guard
static_assert(!mn::fault("text{/}\n").empty());                         // stray close
static_assert(!mn::fault("a{:}b\n").empty());                           // stray else
static_assert(!mn::fault("{?task}a{:}b{:}c{/}\n").empty());             // second else
static_assert(!mn::fault("{?task}a{:}`@task`{/}\n").empty());           // fallback names its tool
static_assert(!mn::fault("{?toolsearch}x{/}\n").empty());               // guard on no tool
static_assert(!mn::fault("{?}x{/}\n").empty());                         // empty guard
static_assert(mn::fault("{?tool_search}`@tool_search`{/}\n").empty());  // tool_search guards like any tool
static_assert(mn::fault("mail me@@example.org\n").empty());
static_assert(mn::render("mail me@@example.org", Reach{}) == "mail me@example.org");

// Guards pick a branch, nest, and needs() is what no guard covers.
constexpr Reach with(std::initializer_list<std::string_view> names) {
    Reach on;
    on.any = true;
    for (auto n : names) {
        if (n == kSearchTool) on.search = true;
        else on.natives.set_tool(n, true);
    }
    return on;
}
constexpr std::string_view kNested = "`@grep`{?task}, `@task`{?skill} and `@skill`{/}{:}, alone{/}.";
static_assert(mn::render(kNested, with({"grep", "task", "skill"})) == "`grep`, `task` and `skill`.");
static_assert(mn::render(kNested, with({"grep", "task"})) == "`grep`, `task`.");
static_assert(mn::render(kNested, with({"grep", "skill"})) == "`grep`, alone.");
static_assert(mn::needs(mn::parse(kNested)) == std::vector<std::string_view>{"grep"});
static_assert(mn::fell_back(mn::parse(kNested), with({"grep"}))
              == std::vector<std::string_view>{"task"});
static_assert(mn::fell_back(mn::parse(kNested), with({"grep", "task"}))
              == std::vector<std::string_view>{"skill"});
// tool_search is reachable only when the plan sends it: a mention needs it.
static_assert(mn::render("a{?tool_search} b `@tool_search`{/}.", with({"read"})) == "a.");
static_assert(mn::render("a{?tool_search} b `@tool_search`{/}.", with({"tool_search"}))
              == "a b `tool_search`.");
static_assert(!mn::sendable(mn::parse("use `@tool_search`"), with({"read"})));
// "@@" is a literal '@', so "@@@task" is '@' then the tool task, rendered bare.
static_assert(mn::fault("@@@task\n").empty());
static_assert(mn::render("@@@task", with({"task"})) == "@task");
static_assert(mn::needs(mn::parse("@@@task")) == std::vector<std::string_view>{"task"});

// The pane notes, per preset; the local profile's tool-rules loses its
// tool_search line when no plan sends it.
constexpr std::string note(Section s, const Reach& on) {
    return fixed_note(mn::parse_checked(*marked_block(s)), on);
}
static_assert(note(Section::BigCodebases, assumed_reach(apply_profile({}, Profile::Build)))
              == "`task` off: shorter");
static_assert(note(Section::BigCodebases, assumed_reach(apply_profile({}, Profile::Agentty))).empty());
static_assert(note(Section::ToolRules, Reach{apply_profile({}, Profile::Local).tools, false, true})
              == "`tool_search` off: shorter");
static_assert(!sends_dynamic(Section::Skills, assumed_reach(apply_profile({}, Profile::Build))));

} // namespace
} // namespace agentty::prefill
