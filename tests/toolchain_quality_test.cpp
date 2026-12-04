// toolchain_quality_test - measurable properties of the tools the model sees.
//
// prefill_wire_matrix_test checks that the prompt and the wire agree. This
// checks that what rides the wire is fit for use, and pins the numbers so a
// regression shows as a diff:
//
//   cost       prompt text and schema tokens per preset under a ceiling, and
//              each native's schema under a per-tool ceiling
//   discovery  for every guarded clause, the words the prompt uses for the
//              tool find that tool with tool_search's own ranking
//   names      no alias shadows a real tool, every alias resolves to a tool
//              that exists, case variants resolve, select: is unambiguous
//   schemas    every required argument is described in properties, every
//              property has a type, descriptions stay within the length the
//              providers take
//   errors     an unknown tool's error names the tools that exist
//   cache      the encoded tool list is byte-stable across turns, and a load
//              changes only the loaded tool (reports how much prefix survives)
//
// Ceilings sit ~25% over today so growth is a deliberate edit, like
// tool_latency.py's: tighten them when a cost drops for good.

#include "agtest.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "agentty/domain/prefill_config.hpp"
#include "agentty/prefill/budget.hpp"
#include "agentty/prefill/compose.hpp"
#include "agentty/prefill/gather.hpp"
#include "agentty/prefill/tool_mentions.hpp"
#include "agentty/provider/provider.hpp"
#include "agentty/tool/registry.hpp"
#include "agentty/tool/tool_loading.hpp"
#include "agentty/tool/tool_plan.hpp"

namespace pf = agentty::prefill;
namespace tl = agentty::tools::tool_loading;
namespace tp = agentty::tools::plan;
using agentty::tools::ToolDef;
using agentty::tools::ToolOrigin;

namespace {

auto io() { return ::agentty::IoAccess::grant(); }

// The natives a fresh process advertises, as the gauge prices them.
std::vector<pf::PricedTool> natives() {
    std::vector<pf::PricedTool> out;
    for (const auto& t : agentty::tools::native_registry())
        if (t.advertise && !agentty::tools::withheld_by_policy(t))
            out.push_back({t.name.value, true, tp::schema_tokens(t)});
    return out;
}

// No user files: the ceilings measure agentty's own text, not this machine's
// AGENTS.md or memory.
pf::Inputs bare() {
    pf::Inputs in = pf::gather(io(), pf::kAllSections);
    in.agents_md = {};
    in.claude_user = in.claude_project = in.claude_local = {};
    in.learned_user = in.learned_project = {};
    in.skills = {};
    return in;
}

} // namespace

TEST_CASE("toolchain cost: each preset stays under its token ceiling") {
    struct Ceiling { pf::Profile profile; std::size_t text, tools; };
    // Measured on this branch with no user files (text tokens: chat ~430,
    // draft ~1.3k, refine ~2.6k, build ~3.0k, local ~1.0k, agentty ~4.1k;
    // native schema tokens: draft ~4.2k, refine ~7.6k, build ~10.4k, every
    // tool ~13.8k), plus ~25%.
    constexpr Ceiling kCeilings[] = {
        {pf::Profile::Chat, 550, 0},         {pf::Profile::Draft, 1650, 5300},
        {pf::Profile::Refine, 3300, 9500},   {pf::Profile::Build, 3800, 13000},
        {pf::Profile::Local, 1300, 17500},   {pf::Profile::Agentty, 5200, 17500},
    };
    const auto b = pf::measure(bare(), natives());
    std::printf("toolchain cost (tokens):\n");
    for (const auto& c : kCeilings) {
        const auto t = pf::tally(b, pf::apply_profile({}, c.profile));
        std::printf("  %-8s text %5zu / %5zu   tools %6zu / %6zu\n",
                    std::string{pf::to_string(c.profile)}.c_str(),
                    t.text_tokens(), c.text, t.tool_tokens, c.tools);
        check(t.text_tokens() <= c.text, std::string{pf::to_string(c.profile)} + ": prompt text under ceiling");
        check(t.tool_tokens <= c.tools, std::string{pf::to_string(c.profile)} + ": tool schemas under ceiling");
    }
}

TEST_CASE("toolchain cost: no native schema outgrows its share") {
    // The heaviest native today is edit at ~910 tokens. A tool past 1150
    // costs every request that much; split it or trim its description.
    constexpr std::size_t kPerTool = 1150;
    std::vector<std::pair<std::size_t, std::string>> rows;
    std::size_t total = 0;
    for (const auto& t : natives()) {
        rows.emplace_back(t.tokens, t.name);
        total += t.tokens;
        check(t.tokens <= kPerTool, t.name + ": schema under the per-tool ceiling");
    }
    std::ranges::sort(rows, std::greater{});
    std::printf("toolchain cost: %zu natives, %zu schema tokens; heaviest:\n", rows.size(), total);
    for (std::size_t i = 0; i < std::min<std::size_t>(rows.size(), 8); ++i)
        std::printf("  %-20s %5zu\n", rows[i].second.c_str(), rows[i].first);

    // Lean exists to be small: its wire is a fraction of the full one.
    tl::Request r;
    for (const auto& t : agentty::tools::native_registry())
        if (t.advertise && !agentty::tools::withheld_by_policy(t)) r.pool.push_back(&t);
    r.limits.lean = true;
    std::vector<agentty::provider::ToolSpec> lean;
    const auto p = tl::plan_into(r, lean);
    std::printf("  lean wire: %zu tools, %zu schema tokens (%.0f%% of full)\n", lean.size(),
                p.schema_tokens, 100.0 * static_cast<double>(p.schema_tokens) / static_cast<double>(total));
    check(p.schema_tokens * 4 <= total, "lean wire costs at most a quarter of the full one");
}

// The prompt teaches a tool by describing it; a model that reaches for the
// tool through tool_search types those same words. Each guarded clause's own
// text should rank its tool in tool_search's top 5 (the 5 it loads). Measured
// today: 15 of 16. The known miss is listed so the count can only improve.
TEST_CASE("toolchain discovery: the prompt's words for a tool find it") {
    // search-strategy's "e.g. `repo_map` to find the 3 files a subsystem
    // lives in" is too short to rank repo_map; big-codebases teaches it.
    constexpr std::pair<std::string_view, std::string_view> kKnownMisses[] = {
        {"search-strategy", "repo_map"},
    };
    const auto& reg = agentty::tools::native_registry();
    std::vector<ToolDef> searchable;
    for (const auto& t : reg)
        if (t.advertise && !tp::is_lean_core(t.name.value)) searchable.push_back(t);

    std::size_t probes = 0, found_n = 0;
    for (pf::Section s : pf::kSections) {
        const auto marked = pf::marked_block(s);
        if (!marked) continue;
        const auto m = pf::mentions::parse_checked(*marked);
        for (std::size_t g = 0; g < m.guards.size(); ++g) {
            // The guard's text with its own tool names removed: what the
            // prompt says the tool is for, in the prompt's words.
            std::string words;
            for (const auto& part : m.parts)
                if (part.guard == static_cast<int>(g) && !part.fallback && !part.ref) words += part.text;
            for (auto name : m.guards[g].tools) {
                if (tp::is_lean_core(name) || words.size() < 40) continue;
                ++probes;
                const auto hits = tp::search(searchable, words, 5);
                const bool found = std::ranges::any_of(hits, [&](const tp::Hit& h) {
                    return h.tool->name.value == name;
                });
                found_n += found ? 1 : 0;
                const bool known = std::ranges::any_of(kKnownMisses, [&](const auto& k) {
                    return k.first == pf::tag_name(s) && k.second == name;
                });
                check(found != known, std::string{pf::tag_name(s)} + ": the clause about `" + std::string{name}
                                          + (found ? "` now finds it: drop it from kKnownMisses"
                                                   : "` does not find it in tool_search's top 5"));
            }
        }
    }
    std::printf("toolchain discovery: %zu of %zu clauses find their tool\n", found_n, probes);
    check(probes >= 16, "the probe covers the guarded clauses");
}

TEST_CASE("toolchain names: aliases resolve, never shadow, and select: is exact") {
    const auto& reg = agentty::tools::native_registry();
    std::set<std::string> names;
    for (const auto& t : reg) names.insert(t.name.value);

    // Case variants of every core tool resolve to it (Claude Code's "Read").
    for (auto n : tp::kLeanCore) {
        std::string upper{n};
        upper[0] = static_cast<char>(upper[0] - 'a' + 'A');
        const auto f = agentty::tools::find(upper);
        check(f && f->name.value == n, upper + " resolves to " + std::string{n});
    }
    // The names other harnesses train on resolve, and to a tool that exists.
    for (auto [from, to] : {std::pair{"bash", "shell"}, {"str_replace", "edit"}, {"read_file", "read"},
                            {"ls", "list_dir"}, {"apply_diff", "apply_patch"}, {"todowrite", "todo"}}) {
        const auto f = agentty::tools::find(from);
        check(f && f->name.value == to, std::string{from} + " resolves to " + to);
        check(names.contains(to), std::string{to} + " exists");
    }
    // A real tool's own name always finds itself, never an alias target.
    for (const auto& n : names) {
        const auto f = agentty::tools::find(n);
        check(f && f->name.value == n, n + " finds itself");
    }
    // select: of each native loads exactly that native.
    for (const auto& n : names) {
        const auto hits = tp::search(reg, "select:" + n, 5);
        check(hits.size() == 1 && hits.front().tool->name.value == n, "select:" + n + " is exact");
    }
}

TEST_CASE("toolchain schemas: every argument is described and typed") {
    for (const auto& t : agentty::tools::native_registry()) {
        const auto& s = t.input_schema;
        check(s.is_object() && s.value("type", "") == "object", t.name.value + ": object schema");
        const auto props = s.value("properties", nlohmann::json::object());
        for (const auto& req : s.value("required", nlohmann::json::array()))
            check(req.is_string() && props.contains(req.get<std::string>()),
                  t.name.value + ": required '" + req.dump() + "' is a property");
        for (const auto& [k, v] : props.items()) {
            const bool typed = v.contains("type") || v.contains("enum") || v.contains("anyOf")
                            || v.contains("oneOf") || v.contains("$ref");
            check(typed, t.name.value + "." + k + ": has a type");
        }
        // Anthropic and OpenAI both take long descriptions, but past ~1200
        // characters a description costs more than it teaches; edit is the
        // longest today.
        check(!t.description.empty() && t.description.size() <= 1500,
              t.name.value + ": description present and under 1500 chars");
        check(t.name.value.size() <= 64, t.name.value + ": name fits every provider's 64-char limit");
    }
}

TEST_CASE("toolchain errors: an unknown tool's error points at the real ones") {
    const auto msg = agentty::tools::unknown_tool_error("frobnicate");
    check(msg.find("frobnicate") != std::string::npos, "names the tool that was called");
    for (auto n : {"read", "edit", "shell", "grep"})
        check(msg.find(n) != std::string::npos, std::string{"lists "} + n);
}

// Every turn re-plans the same thread. The tool list is part of the cached
// prefix, so equal inputs must give equal bytes, and a tool loading mid-thread
// may only append (tool_plan_test pins the planner; this pins the encoded
// specs, which is what the provider hashes).
TEST_CASE("toolchain cache: the encoded tool list is stable and append-only") {
    const auto& reg = agentty::tools::native_registry();
    auto plan = [&](const tp::Loaded& loaded, tp::Limits lim) {
        tl::Request r;
        for (const auto& t : reg)
            if (t.advertise && !agentty::tools::withheld_by_policy(t)) r.pool.push_back(&t);
        r.loaded = loaded;
        r.limits = lim;
        std::vector<agentty::provider::ToolSpec> specs;
        (void)tl::plan_into(r, specs);
        std::vector<std::string> out;
        for (const auto& s : specs) out.push_back(s.name + "\n" + s.description + "\n" + s.input_schema.dump());
        return out;
    };
    tp::Limits lean;
    lean.lean = true;
    tp::Limits openai;
    openai.max_tools = 128;
    for (const auto& lim : {lean, openai}) {
        const auto a = plan({}, lim), b = plan({}, lim);
        check(a == b, std::string{lim.lean ? "lean" : "openai"} + ": two turns, identical tool bytes");
    }
    // Lean: loading an on-demand native keeps every earlier spec, byte for
    // byte and in order. The plan follows catalog order, so a native loads
    // where it sits in the catalog, not at the end: report how much of the
    // cached prefix survives (tool_plan_test pins append-only for MCP tools,
    // which sit last).
    const auto before = plan({}, lean);
    const auto after = plan({"git_diff"}, lean);
    std::size_t j = 0;
    for (const auto& spec : after) if (j < before.size() && spec == before[j]) ++j;
    check(j == before.size() && after.size() == before.size() + 1,
          "lean: a load adds one tool and keeps every other spec unchanged and in order");
    std::size_t prefix = 0;
    while (prefix < before.size() && before[prefix] == after[prefix]) ++prefix;
    std::printf("toolchain cache: loading git_diff on lean keeps %zu of %zu specs as the cached prefix\n",
                prefix, before.size());
}
