#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file. Tool names are
// marked (@name, {?tool}...{:}...{/}); see prefill/tool_mentions.hpp.

#include <string_view>

namespace agentty::prefill::blocks {

// <file-editing>: edit, not write; how old_text matches.
inline constexpr std::string_view kFileEditing = R"md(<file-editing>
  - For ANY change to a file that already exists, use `@edit`. If the file is in conversation history (you wrote it, or you read it earlier), construct `@edit.old_text` from memory — do NOT re-read it.
  - `@write` is for creating NEW files. If the file exists, use `@edit` — calling `@write` on an existing file dumps the entire body over the wire and stalls the stream; it is the single worst latency choice available to you.
  - If a `@write` fails with "Output blocked by content filtering policy" (Anthropic's safety classifier — more aggressive on OAuth / Pro / Max paths than on direct API keys), you can: (a) retry once — the filter is probabilistic, (b) write a short stub file first, then build it up via successive `@edit` calls. Don't loop on the same large `@write` more than twice.
  - `@edit.old_text` should match the file as written. Small whitespace, quote and one-character drift is tolerated, but copy indentation faithfully. If unsure, `@read` the relevant slice first.
  - `@read` prefixes every line with its line number, right-aligned in 6 columns, then a tab (like `cat -n`). That prefix is not file content: when you build old_text or new_text from a read, keep only what comes after the tab.
  - NEVER shell out (cat/echo/sed/heredoc/printf) for file IO.
  - ALWAYS include a brief `display_description` on `@write` and `@edit`. It paints in the tool card before the long fields stream — schemas list `path` and `display_description` first for that reason, don't reorder.
</file-editing>
)md";

} // namespace agentty::prefill::blocks
