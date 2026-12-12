#pragma once
// agentty::prefill - the system prompt's text and its assembly, used by every
// provider. compose() is pure: it takes the config and the gathered Inputs
// and touches nothing else, so equal inputs always give equal bytes. Reading
// the world is gather()'s job (gather.hpp). Per-provider divergence goes
// through prompt_overlay(), a small appended delta, rather than a fork.
// Every instruction is baked into the binary; only the user's own files are
// read at runtime, each into a tagged block of its own.

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agentty/domain/complexity.hpp"
#include "agentty/domain/prefill_config.hpp"
#include "agentty/domain/sandbox_config.hpp"

namespace agentty::prefill {

// The text parts of a prefill: who the model is and which blocks are emitted.
// Tools are not text; they are planned separately, but the text names only
// tools in `reach` (tool_mentions.hpp), so the caller composes after planning
// and passes what the plan was given and decided.
struct Composition {
    prefill::Identity identity = prefill::Identity::Agentty;
    prefill::SectionSet sections;
    // The verified IDENTITY.md body, used when identity == Custom.
    std::string_view custom_identity;
    // No tool is advertised: the formatting text that is on tells the model so.
    bool no_tools = false;
    // What the request lets the model reach: its pool's natives, whether its
    // plan sends tool_search, and whether it carries any tool. Nothing by
    // default, so a builder that forgets its plan names no tool; a request
    // passes tool_loading::reach_of, the gauge kReachEverything.
    prefill::Reach reach;
};

// The sections a subagent gets: the parent's operational discipline without
// memory-tools, AGENTS.md, memory, skills or smart-mode.
inline constexpr prefill::SectionSet kLeanSections{
    prefill::Section::FileEditing, prefill::Section::Shell,
    prefill::Section::ToolBatching, prefill::Section::OutputFormatting,
    prefill::Section::ContextEconomy, prefill::Section::BigCodebases,
    prefill::Section::SearchStrategy, prefill::Section::InHouseLanguages,
    prefill::Section::Environment, prefill::Section::SandboxStanza,
    prefill::Section::ShellNotes,
};

// Every section: what the token gauge gathers, so each row can be priced.
inline constexpr prefill::SectionSet kAllSections = [] {
    prefill::SectionSet s;
    for (prefill::Section x : prefill::kSections) s.set(x, true);
    return s;
}();

// The AGENTS.md tiers' contents, each already capped and trimmed; empty when
// the file is missing. Precedence low to high: global, root, package.
struct AgentsMd {
    std::string global;    // ~/.agentty/AGENTS.md (or ~/.agents, ~/.codex)
    std::string root;      // <workspace>/AGENTS.md
    std::string package;   // nearest AGENTS.md between cwd and the workspace
    friend bool operator==(const AgentsMd&, const AgentsMd&) = default;
};

// The sandbox facts the <environment> stanza states. Absent: no sandbox.
struct SandboxFacts {
    sandbox_cfg::NetMode net_mode = sandbox_cfg::NetMode::Full;
    std::vector<std::string> allow_hosts;
    // One line per wall this host could not build, phrased for the model.
    std::vector<std::string> host_limits;
    friend bool operator==(const SandboxFacts&, const SandboxFacts&) = default;
};

// One scope's learned memory as the prompt shows it: the selected records,
// each rendered to one line, and how many the byte budget left out.
struct LearnedMemory {
    std::vector<std::string> lines;
    std::size_t dropped = 0;
    friend bool operator==(const LearnedMemory&, const LearnedMemory&) = default;
};

// Everything compose() needs from the world, gathered once per turn by
// prefill::gather (gather.hpp). A field compose does not emit may be empty.
struct Inputs {
    std::string cwd;                        // UTF-8; empty when it could not be read
    std::optional<SandboxFacts> sandbox;
    AgentsMd agents_md;
    std::string claude_user, claude_project, claude_local;
    LearnedMemory learned_user, learned_project;
    std::string skills;                     // the <skills> catalog block, or ""
    friend bool operator==(const Inputs&, const Inputs&) = default;
};

// The single builder of the system prompt text. Blocks are emitted in a fixed
// order, each only when its section is on. SmartMode is per-turn and added by
// the turn builder, so compose ignores it.
[[nodiscard]] std::string compose(const Composition&, const Inputs&);

// The AGENTS.md tiers wrapped as <agents-md-global>, <agents-md> and
// <agents-md-package>, in that order (precedence low to high), each after its
// intro line. `intro` heads the root block. "" when global and root are empty.
[[nodiscard]] std::string agents_md_block(std::string_view intro, const AgentsMd&);

// The <smart-mode> orchestration block, appended to the system prompt by the
// turn builder. Byte-identical on every turn, so the cached prefix holds.
[[nodiscard]] std::string smart_mode_block();

// The per-turn sizing note (<turn-size>) for a classified turn, appended to
// that turn's user message on the wire; empty for Standard, which the block's
// default covers. Stored on the message (Message::turn_tier), so the note is
// the same bytes on every later request and never disturbs the cache.
[[nodiscard]] std::string smart_mode_turn_note(smart::Complexity);

// Whether the block is sent: the row is on, Smart Mode orchestrates, and
// `task`, the tool it tells the model to delegate with, is on the wire.
[[nodiscard]] bool sends_smart_mode(const prefill::Config&, bool orchestrating) noexcept;

// The turn's decision: as above, and the request's plan reaches `task` (the
// capability gate can withhold every tool the config enables).
[[nodiscard]] bool sends_smart_mode(const prefill::Config&, bool orchestrating,
                                    const prefill::Reach& reach) noexcept;

// Per-provider prompt OVERLAY — a small delta appended to the shared base so a
// specific (usually "pedantic") model can get extra rules or tone tweaks
// WITHOUT forking the whole prompt. `provider_id` is the canonical provider id
// (e.g. "anthropic", "chatgpt", "openai", "ollama"); an unknown or overlay-less
// provider returns an empty string. Baked into the binary like the base.
[[nodiscard]] std::string prompt_overlay(std::string_view provider_id);

// `base` with prompt_overlay(provider_id) appended after a blank line; `base`
// unchanged when the provider has none.
[[nodiscard]] std::string with_overlay(std::string base, std::string_view provider_id);

} // namespace agentty::prefill
