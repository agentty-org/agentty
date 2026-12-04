// prefill_wire_matrix_test - what the prompt names vs what the request carries.
//
// The prompt (prefill::compose) and the tool list (tools::plan) are built by
// two code paths from one pool (tool_loading::pool_of / reach_of). Codex
// #14046 is what happens when two predicates decide them: the text and the
// tool drift apart and the model gets neither. This walks the real native
// registry through every prefill preset, provider shape, loading mode and
// tool profile, plans the request the way the turn does, composes the prompt
// against the same pool, and checks:
//
//   1. every tool the prompt names is on the wire, or on demand while
//      tool_search rides the wire (tool_search reaches it)
//   2. loaded and on-demand are disjoint, and together are the enabled pool
//   3. a tool the config turns off is not on the wire, not searchable and not
//      named
//   4. tool_search, scoped by the plan, loads every on-demand tool by
//      select: and never a tool the config turns off
//   5. every tool on the wire resolves through the real dispatch lookup
//   6. a config that advertises no tool names none and carries none
//
// One gather(), pure composes; no network, no model.

#include "agtest.hpp"

#include <algorithm>
#include <cctype>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "agentty/domain/prefill_config.hpp"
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

// The tool names a composed prompt uses the way marks render them: `name`
// followed by a backtick, '.' or '('. User-authored blocks (AGENTS.md,
// CLAUDE.md, memory, skills) are the user's words and are cut off first, and
// <shell-notes> names host commands, not tools (Windows: "`grep`, `sed`").
std::set<std::string> named_in(std::string text) {
    if (const auto a = text.find("<shell-notes>"); a != std::string::npos)
        if (const auto b = text.find("</shell-notes>", a); b != std::string::npos) text.erase(a, b - a);
    for (auto tag : {"\n<agents-md", "\n\n<memory>", "\n\n<skills>"})
        if (const auto at = text.find(tag); at != std::string::npos) text.resize(at);
    std::set<std::string> out;
    for (std::size_t i = 0; (i = text.find('`', i)) != std::string::npos; ++i) {
        std::size_t j = i + 1;
        while (j < text.size() && (std::islower(static_cast<unsigned char>(text[j]))
                                   || std::isdigit(static_cast<unsigned char>(text[j]))
                                   || text[j] == '_'))
            ++j;
        if (j == i + 1 || j >= text.size()) continue;
        if (text[j] != '`' && text[j] != '.' && text[j] != '(') continue;
        const std::string name = text.substr(i + 1, j - i - 1);
        if (pf::mentions::known(name)) out.insert(name);
    }
    return out;
}

struct Shape {
    const char* name;
    tp::Limits limits;
};

// The provider shapes the planner distinguishes (tool_plan.hpp Limits).
std::vector<Shape> shapes() {
    tp::Limits anthropic;
    anthropic.context_window = 200000;
    anthropic.discovery = tp::Discovery::DeferredReferences;
    tp::Limits openai;
    openai.context_window = 400000;
    openai.max_tools = 128;
    tp::Limits small;
    small.context_window = 8192;
    small.max_tools = 128;
    small.search_capable = false;
    tp::Limits lean = openai;
    lean.lean = true;
    return {{"anthropic", anthropic}, {"openai-128", openai}, {"local-8k", small}, {"lean", lean}};
}

struct Built {
    std::string prompt;
    tp::Plan plan;
    std::vector<std::string> pool;
    std::vector<agentty::provider::ToolSpec> specs;
};

// What the turn does (cmd_factory launch_stream), minus IO already gathered:
// plan the pool, then compose against what the plan lets the model reach.
Built build(const pf::Config& cfg, const Shape& shape, tp::Loading mode, const pf::Inputs& in,
            const tp::Loaded& loaded = {}) {
    Built b;
    const auto& reg = agentty::tools::native_registry();
    // cmd_factory's prefill_allows: natives by their switch, the rest by MCP.
    auto pool = tl::pool_of(reg, [&](const ToolDef& t) {
        return t.origin == ToolOrigin::Native ? cfg.tools.enabled(t.name.value) : cfg.mcp;
    });
    for (const auto* t : pool) b.pool.push_back(t->name.value);
    tl::Request r;
    r.pool = std::move(pool);
    r.loaded = loaded;
    r.limits = shape.limits;
    r.mode = mode;
    b.plan = tl::plan_into(r, b.specs);
    const pf::Composition c{cfg.identity, cfg.sections, {}, !pf::advertises_tools(cfg),
                            tl::reach_of(r.pool, b.plan)};
    b.prompt = pf::compose(c, in);
    return b;
}

bool contains(const std::vector<std::string>& v, std::string_view s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}

} // namespace

TEST_CASE("wire matrix: the prompt names only tools the request can reach") {
    const auto in = pf::gather(io(), pf::kAllSections);
    std::size_t combos = 0;
    for (pf::Profile p : pf::kProfiles) {
        if (p == pf::Profile::Custom) continue;
        const auto cfg = pf::apply_profile({}, p);
        for (const auto& shape : shapes())
            for (tp::Loading mode : {tp::Loading::Auto, tp::Loading::All, tp::Loading::OnDemand}) {
                ++combos;
                const auto b = build(cfg, shape, mode, in);
                const std::string at = std::string{pf::to_string(p)} + "/" + shape.name + "/"
                                     + std::string{tp::to_string(mode)};

                // On the wire and callable now; Anthropic's deferred entries
                // are on demand (defer_loading) and count as such. Read from
                // the encoded specs: plan_into nulls Plan::wire's pointers.
                std::vector<std::string> wire, deferred;
                for (const auto& s : b.specs)
                    (s.defer_loading ? deferred : wire).push_back(s.name);
                const bool search = contains(wire, tp::kSearchToolName);
                const auto& od = b.plan.scope.on_demand;
                for (const auto& n : deferred)
                    check(contains(od, n), at + ": deferred " + n + " is not on demand");

                // 1. named -> on the wire, or on demand behind tool_search
                for (const auto& n : named_in(b.prompt)) {
                    const bool reachable = contains(wire, n) || (search && contains(od, n));
                    check(reachable, at + ": prompt names `" + n + "`, which the request cannot reach");
                }
                // 2. loaded and on demand partition the pool
                for (const auto& n : od)
                    check(!contains(b.plan.scope.loaded, n), at + ": " + n + " is both loaded and on demand");
                for (const auto& n : b.pool)
                    check(contains(b.plan.scope.loaded, n) || contains(od, n),
                          at + ": pool tool " + n + " is neither loaded nor on demand");
                // 3. off -> absent everywhere
                for (const auto& e : pf::kToolTable) {
                    if (cfg.tools.enabled(e.name)) continue;
                    const std::string n{e.name};
                    check(!contains(wire, n) && !contains(deferred, n) && !contains(od, n),
                          at + ": off tool " + n + " is reachable");
                }
                // 4. tool_search, run with this plan's scope, loads every
                //    on-demand tool by select: and loads no off tool
                if (search && mode == tp::Loading::Auto) {
                    const auto& reg = agentty::tools::native_registry();
                    for (const auto& n : od) {
                        const auto r = tl::run_search(reg, b.plan.scope, {{"query", "select:" + n}});
                        check(r && r->text.find(std::string{tp::kLoadedMarker} + n) != std::string::npos,
                              at + ": select:" + n + " does not load an on-demand tool");
                    }
                    for (const auto& e : pf::kToolTable) {
                        if (cfg.tools.enabled(e.name)) continue;
                        const std::string n{e.name};
                        const auto r = tl::run_search(reg, b.plan.scope, {{"query", "select:" + n}});
                        check(!r || r->text.find(std::string{tp::kLoadedMarker} + n) == std::string::npos,
                              at + ": select:" + n + " loads a tool the config turned off");
                    }
                }
                // 5. every wire tool dispatches
                for (const auto& n : wire)
                    check(n == tp::kSearchToolName || static_cast<bool>(agentty::tools::find(n)),
                          at + ": wire tool " + n + " does not resolve");
                // 6. no tools -> no names, no wire
                if (!pf::advertises_tools(cfg)) {
                    check(named_in(b.prompt).empty(), at + ": a tool-less prompt names a tool");
                    check(wire.empty() && deferred.empty(), at + ": a tool-less config put tools on the wire");
                }
            }
    }
    check(combos == (pf::kProfiles.size() - 1) * 4 * 3, "every combination ran");
}

// Each tool off on its own, from the full preset: the generic case a custom
// profile reaches. Rules 1 and 3 must hold for every single-tool toggle.
TEST_CASE("wire matrix: any one tool off keeps the prompt and the wire in step") {
    const auto in = pf::gather(io(), pf::kAllSections);
    const auto shape = shapes()[0];
    for (const auto& e : pf::kToolTable) {
        auto cfg = pf::default_config();
        cfg.tools.set_tool(e.name, false);
        const auto b = build(cfg, shape, tp::Loading::Auto, in);
        const auto named = named_in(b.prompt);
        check(!named.contains(std::string{e.name}), std::string{e.name} + " off: still named");
        for (const auto& n : named)
            check(n == tp::kSearchToolName || contains(b.pool, n),
                  std::string{e.name} + " off: prompt names `" + n + "` outside the pool");
    }
}

// The prompt follows the plan, so it may change only when the tool list
// does in a way that matters to it: when tool_search appears or goes. Both
// providers cache the tools before the system prompt, so that costs no extra
// miss; any other load must leave the prompt byte-identical.
TEST_CASE("wire matrix: a mid-thread load changes the prompt only with tool_search") {
    const auto in = pf::gather(io(), pf::kAllSections);
    for (pf::Profile p : {pf::Profile::Agentty, pf::Profile::Local}) {
        const auto cfg = pf::apply_profile({}, p);
        for (const auto& shape : shapes()) {
            const auto before = build(cfg, shape, tp::Loading::Auto, in);
            const std::string at = std::string{pf::to_string(p)} + "/" + shape.name;
            if (before.plan.scope.on_demand.empty()) continue;
            tp::Loaded loaded;
            loaded.touch(before.plan.scope.on_demand.front());
            const auto after = build(cfg, shape, tp::Loading::Auto, in, loaded);
            check(contains(after.plan.scope.loaded, before.plan.scope.on_demand.front()),
                  at + ": the load took effect");
            if (after.plan.search == before.plan.search)
                check(after.prompt == before.prompt, at + ": prompt unchanged by a load");
        }
        // Loading every on-demand tool leaves nothing to search: tool_search
        // leaves the wire, and the prompt stops naming it with it.
        const auto lean = shapes()[3];
        const auto before = build(cfg, lean, tp::Loading::Auto, in);
        tp::Loaded all;
        for (const auto& n : before.plan.scope.on_demand) all.touch(n);
        const auto after = build(cfg, lean, tp::Loading::Auto, in, all);
        const std::string at{pf::to_string(p)};
        check(before.plan.search && !after.plan.search, at + ": all loaded, tool_search leaves the wire");
        check(!named_in(after.prompt).contains(std::string{tp::kSearchToolName}),
              at + ": all loaded, the prompt no longer names tool_search");
    }
}

// Requests that carry no tool (compaction, ACP's tool-free retry, a model
// without tools, a subagent's final report) compose against an empty reach:
// every preset's text then names no tool and, where it has a formatting
// block, tells the model it has none.
TEST_CASE("wire matrix: a tool-less request names no tool and says so") {
    const auto in = pf::gather(io(), pf::kAllSections);
    for (pf::Profile p : pf::kProfiles) {
        if (p == pf::Profile::Custom) continue;
        const auto cfg = pf::apply_profile({}, p);
        const auto text = pf::compose({cfg.identity, cfg.sections, {}, false, pf::Reach{}}, in);
        const std::string at{pf::to_string(p)};
        check(named_in(text).empty(), at + ": a tool-less request names a tool");
        const bool formats = cfg.sections.has(pf::Section::OutputFormatting)
                          || cfg.sections.has(pf::Section::OutputRules);
        check(!formats || text.find("No tools are available") != std::string::npos,
              at + ": a tool-less request is not told it has no tools");
        check(text.find("<tool-batching>") == std::string::npos
                  && text.find("<tool-rules>") == std::string::npos,
              at + ": a tool-less request gets advice about calling tools");
        // The turn appends smart-mode after compose; it must follow the
        // reach too, or it names `task` to a model with no tools.
        check(!pf::sends_smart_mode(cfg, true, pf::Reach{}),
              at + ": smart-mode is sent to a request with no tools");
    }
    // With the plan reaching `task`, an orchestrating agentty turn sends it.
    const auto agentty = pf::default_config();
    check(pf::sends_smart_mode(agentty, true, pf::assumed_reach(agentty)),
          "smart-mode is sent when the plan reaches `task`");
}
