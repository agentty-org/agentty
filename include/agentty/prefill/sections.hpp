#pragma once
// agentty::prefill - the fixed sections' marked text and what each reads as
// for a request's reach. The markup engine is prefill/tool_mentions.hpp; this
// header is which block is which section, so it includes every block header
// and recompiles on a prose edit, while the engine does not.
//
// The constexpr functions serve the build-time proofs (blocks.cpp). Request
// paths use the Section overloads at the bottom, which parse each block once
// per process (compose.cpp) instead of on every turn.

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agentty/domain/prefill_config.hpp"
#include "agentty/prefill/blocks/compact/conversation_memory.hpp"
#include "agentty/prefill/blocks/compact/doing_work.hpp"
#include "agentty/prefill/blocks/compact/output_rules.hpp"
#include "agentty/prefill/blocks/compact/tool_rules.hpp"
#include "agentty/prefill/blocks/context/memory_tools.hpp"
#include "agentty/prefill/blocks/instructions/big_codebases.hpp"
#include "agentty/prefill/blocks/instructions/context_economy.hpp"
#include "agentty/prefill/blocks/instructions/file_editing.hpp"
#include "agentty/prefill/blocks/instructions/in_house_languages.hpp"
#include "agentty/prefill/blocks/instructions/output_formatting.hpp"
#include "agentty/prefill/blocks/instructions/search_strategy.hpp"
#include "agentty/prefill/blocks/instructions/shell.hpp"
#include "agentty/prefill/blocks/instructions/tool_batching.hpp"
#include "agentty/prefill/tool_mentions.hpp"

namespace agentty::prefill {

// The marked text of each fixed section, or nothing for a section built from
// Inputs or per turn. A switch without default: -Wswitch names a section left out.
[[nodiscard]] constexpr std::optional<std::string_view> marked_block(Section s) {
    switch (s) {
        case Section::FileEditing:        return blocks::kFileEditing;
        case Section::Shell:              return blocks::kShell;
        case Section::OutputFormatting:   return blocks::kOutputFormatting;
        case Section::ToolBatching:       return blocks::kToolBatching;
        case Section::SearchStrategy:     return blocks::kSearchStrategy;
        case Section::ContextEconomy:     return blocks::kContextEconomy;
        case Section::BigCodebases:       return blocks::kBigCodebases;
        case Section::InHouseLanguages:   return blocks::kInHouseLanguages;
        case Section::ConversationMemory: return blocks::kConversationMemory;
        case Section::ToolRules:          return blocks::kToolRules;
        case Section::DoingWork:          return blocks::kDoingWork;
        case Section::OutputRules:        return blocks::kOutputRules;
        case Section::MemoryTools:        return blocks::kMemoryTools;
        case Section::Environment:
        case Section::SandboxStanza:
        case Section::ShellNotes:
        case Section::AgentsMd:
        case Section::ClaudeMd:
        case Section::LearnedMemory:
        case Section::Skills:
        case Section::SmartMode:          return std::nullopt;
    }
    std::terminate();
}

// Sections whose whole subject is calling tools: not sent to a request that
// carries none, even when no tool name in them is marked (tool-batching's
// "emit ALL their tool calls in ONE message" means nothing without tools).
[[nodiscard]] constexpr bool about_tools(Section s) noexcept {
    return s == Section::ToolBatching || s == Section::ToolRules;
}

// Whether a section built per turn is sent with the tools in `on`. The skills
// catalog tells the model to load a skill with `skill` and `read` its files.
[[nodiscard]] constexpr bool sends_dynamic(Section s, const Reach& on) noexcept {
    return s != Section::Skills || (on.has("skill") && on.has("read"));
}

// A fixed block's text for the tools in `on`, or nothing when a tool it needs
// is off.
[[nodiscard]] constexpr std::optional<std::string> fixed_text(const mentions::Marked& m,
                                                              const Reach& on) {
    if (!mentions::sendable(m, on)) return std::nullopt;
    return mentions::render(m, on);
}

// fixed_text for section `s`: also nothing when `s` is about calling tools
// and the request carries none.
[[nodiscard]] constexpr std::optional<std::string> fixed_text(Section s, const mentions::Marked& m,
                                                              const Reach& on) {
    if (about_tools(s) && !on.any) return std::nullopt;
    return fixed_text(m, on);
}

// What the pane says about a fixed block under `on`: "" when it is sent as
// written, else why it is shorter or not sent ("`task` off: shorter").
[[nodiscard]] constexpr std::string fixed_note(const mentions::Marked& m, const Reach& on) {
    const auto join = [](const std::vector<std::string_view>& names) {
        std::string out;
        for (auto n : names) out += (out.empty() ? "`" : ", `") + std::string{n} + "`";
        return out;
    };
    std::vector<std::string_view> missing;
    for (auto n : mentions::needs(m)) if (!mentions::sent(on, n)) missing.push_back(n);
    if (!missing.empty()) return join(missing) + " off: not sent";
    const auto fell = mentions::fell_back(m, on);
    if (!fell.empty()) return join(fell) + " off: shorter";
    return {};
}

// ── Request paths: each block parsed once per process (compose.cpp) ──

// The parsed block of a fixed section, or nullptr for any other section.
// (fixed_text(Section, Reach) below is fixed_text(s, *parsed_block(s), on).)
[[nodiscard]] const mentions::Marked* parsed_block(Section s);

// fixed_text above, for a section; nothing for a section that is not fixed.
[[nodiscard]] std::optional<std::string> fixed_text(Section s, const Reach& on);

// The pane's note for any section: fixed_note, or why a per-turn block is not
// sent ("`skill` or `read` off: not sent").
[[nodiscard]] std::string section_note(Section s, const Reach& on);

} // namespace agentty::prefill
