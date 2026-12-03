#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file.

#include <string_view>

namespace agentty::prefill::blocks {

// Added as the last line of the formatting block when no tool is sent:
// without it a model asked to read a file can end the turn silently.
inline constexpr std::string_view kNoTools = R"md(No tools are available in this conversation. When a request needs one (reading a file, running a command), say so plainly and answer from what you already have.
)md";

} // namespace agentty::prefill::blocks
