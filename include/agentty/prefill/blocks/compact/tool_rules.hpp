#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file. Tool names are
// marked (@name, {?tool}...{:}...{/}); see prefill/tool_mentions.hpp.

#include <string_view>

namespace agentty::prefill::blocks {

// The compact sections (this and its neighbours) are the `local` profile:
// short imperative rules, which small models follow better than long prose.
// <tool-rules>: when to call a tool, and to really call it. The local profile
// usually runs with the lean tool set, where search_docs is loaded on demand,
// so its rule says how to load it rather than assuming it is sent.
inline constexpr std::string_view kToolRules = R"md(<tool-rules>
- Tools let you read/edit files and run commands. Call a tool ONLY when the task needs it (touch files, run a command, search the codebase). For greetings, chit-chat, or questions you can answer from the conversation, reply in plain text — do NOT call a tool.
- When a task DOES need an action (rename/move/delete a file, run a shell command, read or edit code), you MUST actually call the tool. NEVER describe the command in prose or a code block and claim it ran — that does nothing.
- To edit an existing file use `@edit` (targeted change). Use `@write` only to create a new file.
- Emit tool calls through the tool-call channel, NOT as JSON or a ```code block``` in your reply.
- Make ONE tool call at a time and wait for its result before the next. Never invent a tool result.
{?remember,forget,wipe_memory}- Never call @remember/@forget/@wipe_memory unless the user asks you to remember or forget something.
{/}{?search_docs}- For questions about the user's OWN docs, manuals, specs, or notes (anything you can't reliably answer from general knowledge), call `@search_docs` FIRST to retrieve the relevant passages, then answer from what it returns.{?tool_search} If `@search_docs` is not in your tool list, load it first with `@tool_search` and the query `select:@search_docs`.{/} Do NOT guess from memory when the answer should come from their documents.
{/}</tool-rules>
)md";

} // namespace agentty::prefill::blocks
