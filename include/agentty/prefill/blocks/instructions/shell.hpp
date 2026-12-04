#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file. Tool names are
// marked (@name, {?tool}...{:}...{/}); see prefill/tool_mentions.hpp.

#include <string_view>

namespace agentty::prefill::blocks {

// <shell>: commands for the host shell; native tools over pipes.
inline constexpr std::string_view kShell = R"md(<shell>
  - Use the `@shell` tool to run commands. It executes each command with the operating-system shell named in <environment> below — write for THAT shell, not for a shell you assume. Explain destructive commands before running them.
  - For listing/searching files, prefer the dedicated tools (`@list_dir`, `@glob`, `@grep`{?find_definition}, `@find_definition`{/}) over shelling out — they give the UI structured cards.
  - The shell idioms you reach for have native equivalents — a pipe is usually a PARAMETER you haven't found yet:
      `cmd | head -20`   → `limit: 20` on `@grep`/`@read` (@list_dir and @glob are already bounded)
      `make | tail -20`  → shell's own `tail_lines: 20` — the pipe hides those lines from the USER too; the parameter bounds only what reaches you
      `tail -n 50 f`     → `@read` with `offset: -50` — the last 50 lines, no need to know the length
      `sed -n '10,40p'`  → `@read` with start_line/end_line, or `symbol: "name"` for one function's body
      `cmd 2>/dev/null`  → nothing: native tools report "no matches" instead of shouting
      `cd X && grep …`   → `@grep` with `path: "X"` — native tools take the directory as a parameter
      `a; echo ===; b`   → two native calls in one turn; they run in parallel and each gets its own card
      `grep -A 8 --include=*.cpp` → `context: "8"`, `glob: "*.cpp"`; and the pattern is ripgrep syntax: `a|b`, not `a\|b`
      `grep … | grep -v x` → `@grep` with `exclude: "x"`
</shell>
)md";

} // namespace agentty::prefill::blocks
