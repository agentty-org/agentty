#pragma once
// Prefill block: text the model is sent, as sent. Edit the prose here;
// compose.cpp decides when it is sent. No logic in this file.

#include <string_view>

namespace agentty::prefill::blocks {

// <conversation-memory>: answer follow-ups from earlier messages.
inline constexpr std::string_view kConversationMemory = R"md(<conversation-memory>
- The full conversation so far is provided in the messages. ALWAYS use earlier messages to answer follow-up questions (names, files, decisions the user already gave you).
- If the user told you a fact earlier (e.g. their name), recall it from the conversation; never say you don't have it.
</conversation-memory>
)md";

} // namespace agentty::prefill::blocks
