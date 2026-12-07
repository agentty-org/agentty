// prefill_budget_test - the token calculator agrees with what is sent.

#include "agtest.hpp"

#include "agentty/domain/prefill_config.hpp"
#include "agentty/domain/retrieved_context.hpp"
#include "agentty/prefill/budget.hpp"
#include "agentty/prefill/compose.hpp"
#include "agentty/prefill/gather.hpp"
#include "agentty/tool/registry.hpp"
#include "agentty/tool/tool_plan.hpp"

#include <string>
#include <vector>

namespace pf = agentty::prefill;
namespace tools = agentty::tools;

namespace {
auto io() { return ::agentty::IoAccess::grant(); }
// The test process's world, read once; compose() and measure() are pure over it.
pf::Inputs world() { return pf::gather(io(), pf::kAllSections); }

// The native registry priced the way priced_catalog() prices the live one.
std::vector<pf::PricedTool> natives() {
    std::vector<pf::PricedTool> out;
    for (const auto& t : tools::native_registry())
        if (t.advertise && !tools::withheld_by_policy(t))
            out.push_back({t.name.value, true, tools::plan::schema_tokens(t)});
    return out;
}
}

// The text bytes of the tally are exactly the composed prompt's, for every
// preset, with this session's real AGENTS.md, CLAUDE.md, memory and skills.
TEST_CASE("prefill budget: text bytes equal compose() for every preset") {
    const auto b = pf::measure(world(), natives());
    for (pf::Profile p : pf::kProfiles) {
        if (p == pf::Profile::Custom) continue;
        const auto c = pf::apply_profile({}, p);
        const auto t = pf::tally(b, c);
        const auto sent = pf::compose({c.identity, c.sections, {}, !pf::advertises_tools(c), pf::assumed_reach(c)},
                                      world()).size();
        check(t.text_bytes + t.yours_bytes == sent, std::string{pf::to_string(p)} + " text matches");
    }
    // Both memory tiers on and off, sandbox without environment: the two
    // corrections hold off the presets too.
    pf::Config odd = pf::apply_profile({}, pf::Profile::Agentty);
    odd.sections.set(pf::Section::Environment, false);
    odd.sections.set(pf::Section::ClaudeMd, false);
    const auto t = pf::tally(b, odd);
    check(t.text_bytes + t.yours_bytes == pf::compose({odd.identity, odd.sections, {}, false, pf::assumed_reach(odd)}, world()).size(),
          "custom mix matches");
    // Chat sends no tool, so its text carries the no-tools line.
    pf::Config chat = pf::apply_profile({}, pf::Profile::Chat);
    check(b.no_tools_bytes > 0, "the no-tools line is measured");
    const auto with_note = pf::tally(b, chat).text_bytes;
    chat.tools.set_tool("read", true);
    check(pf::tally(b, chat).text_bytes + b.no_tools_bytes == with_note,
          "one advertised tool drops the line");
    // Compact formatting with no tools: the tally still equals what is sent.
    pf::Config small = pf::apply_profile({}, pf::Profile::Chat);
    small.sections.set(pf::Section::OutputFormatting, false);
    small.sections.set(pf::Section::OutputRules, true);
    check(b.no_tools_compact_bytes > 0, "the compact no-tools line is measured");
    const auto st = pf::tally(b, small);
    check(st.text_bytes + st.yours_bytes
              == pf::compose({small.identity, small.sections, {}, true, pf::assumed_reach(small)}, world()).size(),
          "compact formatting without tools matches");

    // smart-mode costs nothing unless Smart Mode orchestrates; then it is the
    // standard block, and switching `task` off removes it again.
    const auto full = pf::default_config();
    const auto idle = pf::tally(b, full).text_bytes;
    const auto busy = pf::measure(world(), natives(), {}, true);
    check(busy.smart_mode_bytes
              == pf::smart_mode_block(agentty::smart::Complexity::Standard).size(),
          "the standard block is measured");
    check(pf::tally(busy, full).text_bytes == idle + busy.smart_mode_bytes,
          "orchestrating adds the block");
    auto no_task = full;
    no_task.tools.set_tool("task", false);
    check(pf::tally(busy, no_task).text_bytes
              == pf::compose({full.identity, full.sections, {}, false, pf::assumed_reach(no_task)}, world()).size()
                     - pf::tally(busy, no_task).yours_bytes,
          "no `task`, no block, and the blocks naming it are shorter");

    // The retrieval notice is appended after compose(), so the tally adds
    // exactly its bytes, and only for a thread whose requests carry it.
    const auto noticed = pf::measure(world(), natives(), {}, false, true);
    check(noticed.retrieval_notice_bytes == agentty::retrieved_context::kNotice.size(),
          "the notice is measured");
    check(pf::tally(b, full).text_bytes == idle, "no retrieval, no notice");
    check(pf::tally(noticed, full).text_bytes == idle + noticed.retrieval_notice_bytes,
          "proactive retrieval adds the notice");
}

// Any single tool off, from the full preset: the tally follows each block's
// fallback text byte for byte (tool_mentions.hpp).
TEST_CASE("prefill budget: each tool off prices the text that is sent") {
    const auto b = pf::measure(world(), natives());
    for (const auto& e : pf::kToolTable) {
        auto c = pf::default_config();
        c.tools.set_tool(e.name, false);
        const auto t = pf::tally(b, c);
        const auto sent = pf::compose({c.identity, c.sections, {}, false, pf::assumed_reach(c)}, world()).size();
        check(t.text_bytes + t.yours_bytes == sent, std::string{e.name} + " off matches");
    }
}

TEST_CASE("prefill budget: custom identity is the user's, and counted") {
    const std::string persona = "You are a terse reviewer.";
    const auto b = pf::measure(world(), {}, persona);
    pf::Config c{};
    c.identity = pf::Identity::Custom;
    const auto t = pf::tally(b, c);
    check(t.text_bytes == 0, "no agentty text");
    check(t.yours_bytes == pf::compose({pf::Identity::Custom, {}, persona, false, pf::kReachEverything}, world()).size(),
          "persona bytes counted as yours");
    // Unverified: the turn sends the agentty line, so the calculator does too.
    const auto fallback = pf::measure(world(), {});
    check(pf::tally(fallback, c).yours_bytes
              == pf::compose({pf::Identity::Agentty, {}, {}, false, pf::kReachEverything}, world()).size(),
          "fallback priced as the agentty line");
}

TEST_CASE("prefill budget: tools follow the selection") {
    const auto cat = natives();
    const auto b = pf::measure(world(), cat);
    std::size_t all = 0;
    for (const auto& t : cat) all += t.tokens;

    const auto agentty = pf::apply_profile({}, pf::Profile::Agentty);
    check(pf::tally(b, agentty).tool_tokens == all, "agentty prices every advertised native");
    check(pf::tally(b, pf::apply_profile({}, pf::Profile::Chat)).tool_tokens == 0, "chat has no tools");

    auto less = agentty;
    less.tools.set_tool("edit", false);
    const auto edit = b.tool_tokens[pf::tool_index("edit")];
    check(edit > 0, "edit has a cost");
    check(pf::tally(b, less).tool_tokens == all - edit, "turning a tool off removes its cost");

    // The ladder costs more at every rung.
    std::size_t prev = 0;
    for (pf::Profile p : {pf::Profile::Chat, pf::Profile::Draft, pf::Profile::Refine,
                          pf::Profile::Build, pf::Profile::Agentty}) {
        const auto n = pf::tally(b, pf::apply_profile({}, p)).total_tokens();
        check(n >= prev, std::string{pf::to_string(p)} + " costs at least the rung below");
        prev = n;
    }
}
