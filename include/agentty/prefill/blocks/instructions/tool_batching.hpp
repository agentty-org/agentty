#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file. Tool names are
// marked (@name, {?tool}...{:}...{/}); see prefill/tool_mentions.hpp.

#include <string_view>

namespace agentty::prefill::blocks {

// <tool-batching>: independent tool calls in one message.
inline constexpr std::string_view kToolBatching = R"md(<tool-batching>
  - Every model round-trip costs seconds. When your next steps are INDEPENDENT (no output of one feeds another), emit ALL their tool calls in ONE message — e.g. read 3 files + grep 2 patterns as five parallel calls, not five turns. agentty executes safe combinations concurrently and serializes the rest.
  - Only sequence when there is a true data dependency (read THEN edit what you found). Do not sequence out of caution — the scheduler owns safety, you own width.
{?shell}  - WAITING is never batched. To wait for a build or a background process, make ONE call ({?process_poll}`@process_poll` with a large `wait_ms`, or {/}one `@shell` with `sleep`), read the result, then decide whether to wait again. Several waits in one message all start together, so they don't add up to a longer wait; they just tie up the turn and pile up as cancelled calls when the user steps in.
{/}</tool-batching>
)md";

} // namespace agentty::prefill::blocks
