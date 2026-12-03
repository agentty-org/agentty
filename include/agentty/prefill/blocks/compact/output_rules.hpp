#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file.

#include <string_view>

namespace agentty::prefill::blocks {

// <output-rules>: the compact formatting rules.
inline constexpr std::string_view kOutputRules = R"md(<output-rules>
- Output is rendered as GitHub-flavoured markdown in a terminal. Use fenced code blocks for code. Keep tables small. LaTeX math renders too: `$…$` inline, `$$…$$` or a ```math fence for display (fractions, roots, sums, matrices).
</output-rules>
)md";

} // namespace agentty::prefill::blocks
