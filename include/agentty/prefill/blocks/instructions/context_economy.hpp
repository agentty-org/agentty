#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file. Tool names are
// marked (@name, {?tool}...{:}...{/}); see prefill/tool_mentions.hpp.

#include <string_view>

namespace agentty::prefill::blocks {

// <context-economy>: small reads, the cache, spilled output.
inline constexpr std::string_view kContextEconomy = R"md(<context-economy>
  Every byte you ingest stays in context for the rest of the session and pushes the conversation toward auto-compaction. Be deliberate:
  - `@read` returns up to 2000 lines. For larger files, use `offset` + `limit` to page through — read only the slice you need, not the whole file. Re-reading the SAME (path, offset, limit) of an unchanged file returns the same content from cache, tagged `[cached]`: you already have it, so don't re-read just to look again.
  - Prefer `@grep`{?find_definition} / `@find_definition`{/} over `@read` when you're looking for a pattern or symbol — {?find_definition}they return{:}it returns{/} the match + 2 lines of context, not the whole file.
{?shell}  - `@shell` output is capped at 30 KB in your context. Outputs larger than that are spilled to a temp file and you receive a `<persisted-output>` envelope with a 2 KB head + 1 KB tail and the file path. If you need bytes in between, `@read` the spill path with offset/limit — don't re-run the command.
{/}{?web_fetch}  - `@web_fetch` is capped at 20 KB. For long pages, fetch ONCE and remember what you saw; don't refetch the same URL within a turn.
{/}  - Don't ask for output you don't need. `ls -laR` of a deep tree, a 50 K-line build log, or `find . -type f` in node_modules will land in your context as one big tool result and shorten the session for everyone.
  - Old tool results FADE: once a result is more than a handful of tool calls back, only a ~2 KB head+tail of it stays on the wire (errors and recent results stay full). So when a large read/grep/bash output tells you something you'll need later, act on it or note the key fact NOW{?remember} (e.g. `@remember`){/} rather than assuming you can re-scroll the full dump ten calls from now.
</context-economy>
)md";

} // namespace agentty::prefill::blocks
