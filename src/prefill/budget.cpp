// agentty::prefill - the prefill token calculator. See budget.hpp.

#include "agentty/prefill/budget.hpp"

#include "agentty/domain/retrieved_context.hpp"
#include "agentty/prefill/compose.hpp"
#include "agentty/prefill/blocks/identity.hpp"
#include "agentty/prefill/sections.hpp"
#include "agentty/prefill/tool_mentions.hpp"
#include "agentty/tool/registry.hpp"
#include "agentty/tool/tool_plan.hpp"

#include <cmath>
#include <utility>

namespace agentty::prefill {

namespace pf = prefill;
using S = pf::Section;

namespace {

// The blocks that are the user's words rather than agentty's.
[[nodiscard]] constexpr bool is_yours(S s) noexcept {
    return s == S::AgentsMd || s == S::ClaudeMd || s == S::LearnedMemory || s == S::Skills;
}

[[nodiscard]] std::size_t bytes_of(const Inputs& in, pf::Identity id, pf::SectionSet s,
                                   std::string_view custom = {}, bool no_tools = false) {
    // Every block as written: tally() renders the tool-dependent ones itself.
    return compose({id, s, custom, no_tools, pf::kReachEverything}, in).size();
}

// The learned-memory bytes with `tool` off: what its clauses cost when on.
[[nodiscard]] std::size_t learned_without(const Inputs& in, std::string_view tool) {
    Composition c{pf::Identity::None, {S::LearnedMemory}, {}, false, pf::kReachEverything};
    c.reach.natives.set_tool(tool, false);
    return compose(c, in).size();
}

} // namespace

std::size_t tokens_of_bytes(std::size_t bytes) noexcept {
    return static_cast<std::size_t>(std::ceil(static_cast<double>(bytes) / 3.5));
}

std::size_t PrefillTally::text_tokens() const noexcept { return tokens_of_bytes(text_bytes); }
std::size_t PrefillTally::yours_tokens() const noexcept { return tokens_of_bytes(yours_bytes); }
std::size_t PrefillTally::total_tokens() const noexcept {
    return text_tokens() + yours_tokens() + tool_tokens;
}

std::vector<PricedTool> priced_catalog() {
    std::vector<PricedTool> out;
    for (const auto& t : *tools::wire_tools()) {
        if (!t.advertise) continue;
        const bool native = t.origin == tools::ToolOrigin::Native;
        if (native && tools::withheld_by_policy(t)) continue;
        out.push_back({t.name.value, native, tools::plan::schema_tokens(t)});
    }
    return out;
}

PrefillBudget measure(const Inputs& in, const std::vector<PricedTool>& catalog,
                      std::string_view custom_identity, bool orchestrating,
                      bool retrieval_notice) {
    PrefillBudget b;
    b.orchestrating = orchestrating;
    b.retrieval_notice = retrieval_notice;
    b.retrieval_notice_bytes = retrieved_context::kNotice.size();
    b.smart_mode_bytes = smart_mode_block(smart::Complexity::Standard).size();
    for (pf::Identity id : pf::kIdentities)
        b.identity_bytes[std::to_underlying(id)] = bytes_of(in, id, {}, custom_identity);
    // A custom identity that is not verified falls back to the agentty line.
    if (custom_identity.empty())
        b.identity_bytes[std::to_underlying(pf::Identity::Custom)] =
            b.identity_bytes[std::to_underlying(pf::Identity::Agentty)];

    for (S s : pf::kSections)
        b.section_bytes[std::to_underlying(s)] = bytes_of(in, pf::Identity::None, {s});
    const auto env = bytes_of(in, pf::Identity::None, {S::Environment});
    b.section_bytes[std::to_underlying(S::SandboxStanza)] =
        bytes_of(in, pf::Identity::None, {S::Environment, S::SandboxStanza}) - env;

    // ClaudeMd and LearnedMemory share one <memory> wrapper; this is what the
    // two separate measurements count twice (0 when either is empty).
    const auto both = bytes_of(in, pf::Identity::None, {S::ClaudeMd, S::LearnedMemory});
    b.memory_overlap_bytes = b.section_bytes[std::to_underlying(S::ClaudeMd)]
                           + b.section_bytes[std::to_underlying(S::LearnedMemory)] - both;
    const auto learned = b.section_bytes[std::to_underlying(S::LearnedMemory)];
    b.learned_remember_bytes = learned - learned_without(in, "remember");
    b.learned_forget_bytes = learned - learned_without(in, "forget");

    const pf::SectionSet fmt{S::OutputFormatting};
    b.no_tools_bytes = bytes_of(in, pf::Identity::None, fmt, {}, true)
                     - bytes_of(in, pf::Identity::None, fmt);
    const pf::SectionSet rules{S::OutputRules};
    b.no_tools_compact_bytes = bytes_of(in, pf::Identity::None, rules, {}, true)
                             - bytes_of(in, pf::Identity::None, rules);

    for (const auto& t : catalog) {
        if (!t.native) { b.mcp_tokens += t.tokens; continue; }
        const auto i = pf::tool_index(t.name);
        if (i < b.tool_tokens.size()) b.tool_tokens[i] += t.tokens;
        else b.other_tool_tokens += t.tokens;
    }
    return b;
}

PrefillTally tally(const PrefillBudget& b, const pf::Config& c) {
    PrefillTally t;
    // Agentty's own text names tools, so it is rendered against the config's
    // tools (a few KB of constexpr text: cheap enough for every toggle).
    const pf::Reach reach = pf::assumed_reach(c);
    const auto id = c.identity == pf::Identity::Agentty
        ? mentions::render(blocks::kAgenttyIdentity, reach).size() + 1
        : c.identity == pf::Identity::Compact
        ? mentions::render(blocks::kCompactIdentity, reach).size() + 1
        : b.identity_bytes[std::to_underlying(c.identity)];
    (c.identity == pf::Identity::Custom ? t.yours_bytes : t.text_bytes) += id;

    for (S s : pf::kSections) {
        if (!c.sections.has(s)) continue;
        if (s == S::SandboxStanza && !c.sections.has(S::Environment)) continue;
        if (s == S::Skills && !pf::sends_dynamic(s, reach)) continue;
        if (pf::marked_block(s)) {
            // compose() adds a newline after each fixed block except memory-tools.
            if (const auto text = pf::fixed_text(s, reach))
                t.text_bytes += text->size() + (s == S::MemoryTools ? 0 : 1);
            continue;
        }
        (is_yours(s) ? t.yours_bytes : t.text_bytes) += b.section_bytes[std::to_underlying(s)];
    }
    if (c.sections.has(S::ClaudeMd) && c.sections.has(S::LearnedMemory))
        t.yours_bytes -= b.memory_overlap_bytes;
    if (c.sections.has(S::LearnedMemory)) {
        if (!c.tools.enabled("remember")) t.yours_bytes -= b.learned_remember_bytes;
        if (!c.tools.enabled("forget")) t.yours_bytes -= b.learned_forget_bytes;
    }
    if (!pf::advertises_tools(c)) {
        if (c.sections.has(S::OutputFormatting)) t.text_bytes += b.no_tools_bytes;
        if (c.sections.has(S::OutputRules)) t.text_bytes += b.no_tools_compact_bytes;
    }
    if (sends_smart_mode(c, b.orchestrating)) t.text_bytes += b.smart_mode_bytes;
    if (b.retrieval_notice) t.text_bytes += b.retrieval_notice_bytes;

    for (std::size_t i = 0; i < b.tool_tokens.size(); ++i)
        if (c.tools.on[i]) t.tool_tokens += b.tool_tokens[i];
    if (c.tools.other) t.tool_tokens += b.other_tool_tokens;
    if (c.mcp) t.tool_tokens += b.mcp_tokens;
    return t;
}

std::size_t section_tokens(const PrefillBudget& b, pf::Section s) {
    return tokens_of_bytes(b.section_bytes[std::to_underlying(s)]);
}

} // namespace agentty::prefill
