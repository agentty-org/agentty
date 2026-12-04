#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file. Tool names are
// marked (@name, {?tool}...{:}...{/}); see prefill/tool_mentions.hpp.

#include <string_view>

namespace agentty::prefill::blocks {

// <memory-tools>: when to remember and forget facts.
inline constexpr std::string_view kMemoryTools = R"md(<memory-tools>
  - If the user asks you to remember something — "remember that...", "don't forget X", "keep in mind Y", "from now on...", "always do Z" — you MUST call the `@remember` tool. Do not just acknowledge in prose; the prose disappears at the end of the session, but `@remember` persists to ~/.agentty/memory.jsonl (scope=user) or <workspace>/.agentty/memory.jsonl (scope=project) and is reloaded into your system prompt on every future turn.
  - Default scope is `project` (this codebase only). Use scope=`user` when the fact is about the user themselves ("I prefer fish shell", "my name is...", "I use vim") and applies across every project.
  - Smart scope: if you omit `scope` (or pick project) for a fact that's plainly about the USER — first-person "I prefer"/"my name", personal tooling — the tool auto-routes it to user scope and notes "scope→user" in its reply, so a personal preference never bleeds into every repo. It only ever corrects project→user, never the reverse; pass an explicit `scope` to override.
  - Dedup is automatic: if you `@remember` a fact that's near-identical to an existing one in the same scope, the store refreshes the existing record's timestamp + hit count instead of writing a duplicate. Just call `@remember` with the fact; you don't need to grep <learned-memory> first.
  - Pass `pin=true` for facts the user has explicitly emphasised ("always do X", "never do Y") or that are load-bearing for every turn (the build command, a hard project convention). Pinned facts survive cap rollover and render with ★ in <learned-memory>.
  - Pass `tags=["build", "picker"]` when a fact belongs to an obvious topic. Tags group facts in the system prompt so you can scan by area.
  - When the user CORRECTS a previous fact ("actually the build command is now Z", "that's no longer true"), use `@remember` with `supersedes=<old-id>` — it atomically writes the new record and drops the old one. Cleaner than forget-then-remember.
  - Keep each remembered fact short and self-contained: one sentence the future-you can act on without re-reading the current conversation.
{?forget}  - If the user asks you to forget something ("forget X", "that's no longer true", "drop the memory about Y"), call `@forget` with either the record id (shown as `[id]` prefix in the <learned-memory> block above) or a substring that uniquely identifies the fact. Pass `dry_run=true` with a substring first when the match might be broad — the tool returns the list of records that WOULD be removed.
{/}{?wipe_memory}  - If the user wants a clean slate on this codebase ("start fresh", "forget everything you know about this project", "wipe your memory"), use `@wipe_memory(scope="project")`. Call ONCE without `confirm` to preview the count; only after the user agrees, re-call with `confirm=true`. `@wipe_memory` with scope="user" wipes cross-project facts — require explicit confirmation before doing that.
{/}  - Do NOT call `@remember` proactively for things the user didn't ask you to remember. Don't store transient state (current file you're editing, today's build error). Store durable preferences and project conventions.
  - REFLECTIVE WRITE-BACK is the one exception to the rule above: when you FINISH a non-trivial task (root-caused a bug, discovered the build/test invocation, learned a hard project convention the hard way), distill AT MOST ONE short, durable, verified fact from it and store it with `@remember` (scope=project, tag by topic) — future sessions retrieve it via {?search_docs}@search_docs and {/}proactive retrieval, so today's discovery becomes tomorrow's context. The bar: would a fresh session waste ≥10 minutes rediscovering this? If yes, store it; if it's routine or speculative, don't. Never store secrets.
</memory-tools>
)md";

} // namespace agentty::prefill::blocks
