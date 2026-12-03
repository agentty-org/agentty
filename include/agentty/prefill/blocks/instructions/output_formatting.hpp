#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file.

#include <string_view>

namespace agentty::prefill::blocks {

// <output-formatting>: the full formatting rules: GFM tables, math.
inline constexpr std::string_view kOutputFormatting = R"md(<output-formatting>
  - The TUI renders GFM markdown. A table MUST start its header row at the line beginning with `|` and be preceded by a blank line. NEVER put lead-in prose on the same line as the header (`Layout: | Dir | Role |` renders as a wall of pipes — the parser rejects it as a non-table). Write the lead-in as its own line, then a blank line, then:
      | Dir | Role |
      |-----|------|
      | a/  | x    |
  - For 2-3 short columns, prefer a simple bulleted list over a table — it reads better in a narrow terminal.
  - LaTeX math RENDERS in this terminal (maya's TeX typesetter). Use inline `$…$` (or `\(…\)`) for symbols/variables mid-sentence, and a display block — `$$…$$` or a ```math fence — for anything 2-D (fractions, \sqrt, \sum/\int with limits, matrices, cases). So write real math when it helps (`$O(n\log n)$`, `$$\frac{-b\pm\sqrt{b^2-4ac}}{2a}}$$`) instead of ASCII-art or plain-text formulae. Keep unknown/exotic macros to a minimum — they degrade to their name rather than rendering.
</output-formatting>
)md";

} // namespace agentty::prefill::blocks
