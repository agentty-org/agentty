#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file. Tool names are
// marked (@name, {?tool}...{:}...{/}); see prefill/tool_mentions.hpp.

#include <string_view>

namespace agentty::prefill::blocks {

// <big-codebases>: repo_map first, then go direct.
inline constexpr std::string_view kBigCodebases = R"md(<big-codebases>
{?repo_map}  In a large or unfamiliar repository, call `@repo_map` FIRST — one budgeted call returns a PageRank-ranked skeleton (top files + definition signatures) that replaces a dozen exploratory read/grep rounds. Pass `focus` with your task's keywords to re-center the map, then go DIRECT: `@read` the specific file:line ranges the map surfaced instead of paging whole files.{:}  In a large or unfamiliar repository, map the layout first with cheap listings and searches, then go DIRECT: `@read` the specific file:line ranges they surfaced instead of paging whole files.{/}{?task} For multi-region investigations, fan out parallel `@task` explorers — each returns one condensed report instead of leaving raw exploration in your context.{/}
</big-codebases>
)md";

} // namespace agentty::prefill::blocks
