#pragma once
// agentty::prefill - the prefill token calculator (Settings -> Prefill).
//
// measure() is pure: from one gather() result (this session's AGENTS.md,
// CLAUDE.md, memory, skills, sandbox) and the priced catalog, it composes
// every block alone. priced_catalog() is the IO. tally() is pure, so the
// pane can re-total on every toggle without touching the disk.
//
// Text is measured in bytes through compose() itself, so the sum cannot drift
// from what is sent: tally's text bytes equal compose(config).size() exactly.
// Tokens use agentty's one estimator, bytes / 3.5 (tools::plan::schema_tokens).

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "agentty/domain/prefill_config.hpp"
#include "agentty/prefill/compose.hpp"   // Inputs

namespace agentty::prefill {

// One advertised tool as the calculator sees it. Plain values, so this header
// stays below tool/registry.hpp, which the panel slot cannot include.
struct PricedTool {
    std::string name;
    bool native = true;
    std::size_t tokens = 0;   // tools::plan::schema_tokens
};

// The catalog to price: advertised, non-withheld tools (tool/registry.hpp).
[[nodiscard]] std::vector<PricedTool> priced_catalog();

struct PrefillBudget {
    // Bytes each block adds when on, with every tool on. SandboxStanza is
    // measured inside <environment>; it adds nothing without it. A fixed
    // section's text depends on the tools (tool_mentions.hpp), so tally()
    // renders those against the config instead of reading them here.
    std::array<std::size_t, prefill::kSections.size()> section_bytes{};
    std::array<std::size_t, prefill::kIdentities.size()> identity_bytes{};
    // The <memory> wrapper counted in both ClaudeMd and LearnedMemory; taken
    // off once when both are on.
    std::size_t memory_overlap_bytes = 0;
    // What the learned-memory intros lose when `remember` / `forget` is off
    // (the clauses naming them fall back); 0 when no learned memory is shown.
    std::size_t learned_remember_bytes = 0;
    std::size_t learned_forget_bytes = 0;
    // The no-tools line inside <output-formatting> and <output-rules>, sent
    // when no tool is.
    std::size_t no_tools_bytes = 0;
    std::size_t no_tools_compact_bytes = 0;
    // The <smart-mode> block at standard complexity, and whether Smart Mode
    // orchestrates now; the block is sent only then (sends_smart_mode).
    std::size_t smart_mode_bytes = 0;
    bool orchestrating = false;
    // The retrieval notice, and whether this thread's requests carry it. It is
    // not a section, so it has no row: it only adds to the total.
    std::size_t retrieval_notice_bytes = 0;
    bool retrieval_notice = false;

    // Schema tokens per listed native tool, the unlisted natives together,
    // and every MCP / passthrough tool together. Withheld tools cost 0.
    std::array<std::size_t, prefill::kToolTable.size()> tool_tokens{};
    std::size_t other_tool_tokens = 0;
    std::size_t mcp_tokens = 0;
};

// The three parts of the gauge.
struct PrefillTally {
    std::size_t text_bytes = 0;    // agentty's own sections and identity
    std::size_t yours_bytes = 0;   // AGENTS.md, CLAUDE.md, memory, skills, IDENTITY.md
    std::size_t tool_tokens = 0;

    [[nodiscard]] std::size_t text_tokens() const noexcept;
    [[nodiscard]] std::size_t yours_tokens() const noexcept;
    [[nodiscard]] std::size_t total_tokens() const noexcept;
};

[[nodiscard]] std::size_t tokens_of_bytes(std::size_t bytes) noexcept;

// `in` is gather()'s result with every section on, so each block is priced
// from the same values the turn will send. `custom_identity` is the verified
// IDENTITY.md text, or empty.
[[nodiscard]] PrefillBudget measure(const Inputs& in, const std::vector<PricedTool>& catalog,
                                    std::string_view custom_identity = {},
                                    bool orchestrating = false,
                                    bool retrieval_notice = false);

[[nodiscard]] PrefillTally tally(const PrefillBudget&, const prefill::Config&);

// What one section would add to `config` if turned on (or what it costs now).
// For the dimmed cost of an off row.
[[nodiscard]] std::size_t section_tokens(const PrefillBudget&, prefill::Section);

} // namespace agentty::prefill
