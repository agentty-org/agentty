// Compile-time laws over the prefill blocks (include/agentty/prefill/blocks).
// The blocks are hand-edited prose; these catch an edit that breaks the
// frame compose() relies on, at build time.

#include "agentty/domain/prefill_config.hpp"
#include "agentty/prefill/blocks/compact/conversation_memory.hpp"
#include "agentty/prefill/blocks/compact/doing_work.hpp"
#include "agentty/prefill/blocks/compact/output_rules.hpp"
#include "agentty/prefill/blocks/compact/tool_rules.hpp"
#include "agentty/prefill/blocks/context/memory_tools.hpp"
#include "agentty/prefill/blocks/identity.hpp"
#include "agentty/prefill/blocks/instructions/big_codebases.hpp"
#include "agentty/prefill/blocks/instructions/context_economy.hpp"
#include "agentty/prefill/blocks/instructions/file_editing.hpp"
#include "agentty/prefill/blocks/instructions/in_house_languages.hpp"
#include "agentty/prefill/blocks/instructions/output_formatting.hpp"
#include "agentty/prefill/blocks/instructions/search_strategy.hpp"
#include "agentty/prefill/blocks/instructions/shell.hpp"
#include "agentty/prefill/blocks/instructions/tool_batching.hpp"
#include "agentty/prefill/blocks/no_tools.hpp"

#include <exception>
#include <optional>
#include <string_view>

namespace agentty::prefill {
namespace {

// One tagged block: opens with "<tag>\n", closes with "</tag>\n", the close
// tag occurs once and is the last line, and the text is valid UTF-8.
constexpr bool framed(std::string_view text, Section s) {
    const std::string_view tag = tag_name(s);
    if (!text.starts_with("<") || text.size() < 2 * tag.size() + 6) return false;
    if (text.substr(1, tag.size()) != tag || text[1 + tag.size()] != '>') return false;
    if (text[2 + tag.size()] != '\n') return false;
    const std::size_t close = text.size() - tag.size() - 4;
    if (text.substr(close, 2) != "</" || text.substr(close + 2, tag.size()) != tag
        || text.substr(close + 2 + tag.size()) != ">\n") return false;
    if (close == 0 || text[close - 1] != '\n') return false;
    for (std::size_t i = 0; i + 1 < close; ++i)
        if (text[i] == '<' && text[i + 1] == '/' && text.substr(i + 2, tag.size()) == tag
            && i + 2 + tag.size() < text.size() && text[i + 2 + tag.size()] == '>')
            return false;
    return detail::valid_utf8(text);
}

// The fixed text of each section, or nothing for a section built from Inputs
// or per turn. A switch without default: -Wswitch names a section left out.
constexpr std::optional<std::string_view> fixed_block(Section s) {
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

// proof: exhaustive - every section with fixed text is framed by its own tag.
constexpr bool every_block_framed() {
    for (Section s : kSections)
        if (const auto text = fixed_block(s); text && !framed(*text, s)) return false;
    return true;
}
static_assert(every_block_framed());

// Plain lines: one paragraph ending in exactly one newline, valid UTF-8.
constexpr bool one_line(std::string_view t) {
    return !t.empty() && t.ends_with("\n") && !t.ends_with("\n\n")
        && t.find('\n') == t.size() - 1 && detail::valid_utf8(t);
}
static_assert(one_line(blocks::kAgenttyIdentity));
static_assert(one_line(blocks::kCompactIdentity));
static_assert(one_line(blocks::kNoTools));

} // namespace
} // namespace agentty::prefill
