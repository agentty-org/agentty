#pragma once
// agentty::prefill::gather - reads the world compose() needs, once per turn.
//
// The imperative half of the prompt builder: the working directory, the
// sandbox posture, the user's AGENTS.md and CLAUDE.md files, learned memory
// and the skills catalog. compose() (compose.hpp) turns the result into text
// without touching anything else, so the token gauge and the turn build from
// the same values.

#include <optional>
#include <string>
#include <vector>

#include "agentty/domain/prefill_config.hpp"
#include "agentty/prefill/compose.hpp"
#include "agentty/util/io.hpp"

namespace agentty::prefill {

// Reads only what an `on` section shows; every other field stays empty.
[[nodiscard]] Inputs gather(Io, SectionSet on);

// The learned-memory records a prompt with `shown` sections shows, for both
// scopes, by id: none when LearnedMemory is off. The one selection rule,
// shared with retrieval's "is this fact already in the prompt?"
[[nodiscard]] std::vector<std::string> learned_ids_in_prompt(SectionSet shown);

// The system prompt for the agentty preset (lean = false) or kLeanSections
// with the agentty identity (lean = true, for subagents, which never call the
// memory tools and do not drive skills). Gathers, then composes. `sendable`
// is the native tools the request can carry (see Composition::tools); nullopt
// renders every block as written.
[[nodiscard]] std::string default_system_prompt(Io, bool lean = false,
                                                std::optional<ToolSelection> sendable = {});

// default_system_prompt() with the provider's overlay (prompt_overlay)
// appended; the policy layer uses it so overlays take effect.
[[nodiscard]] std::string system_prompt_with_overlay(Io, std::string_view provider_id,
                                                     bool lean = false,
                                                     std::optional<ToolSelection> sendable = {});

} // namespace agentty::prefill
