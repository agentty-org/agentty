#pragma once
// Canonical agent prompt policy.
//
// Prompt selection is runtime policy, not a wire-transport concern. Every
// entry point (TUI, ACP server, tests) calls this function so a provider switch
// cannot silently change tool/RAG behavior through a duplicated if/else tree.

#include <optional>
#include <string>
#include <string_view>

#include "agentty/domain/prefill_config.hpp"
#include "agentty/util/io.hpp"

namespace agentty::provider {

struct Selection;

// Build the product-level system prompt for a selected backend. Hosted capable
// models share the full agent prompt; constrained local endpoints receive the
// compact local profile. External ACP agents own their own prompt/session.
[[nodiscard]] std::string system_prompt_for(Io, const Selection& selection);

// The interactive TUI turn: the user's prefill config decides the text on
// every model. ACP still gets "" and the ChatGPT overlay still applies.
// `custom_identity` is the verified IDENTITY.md body (empty when unused).
[[nodiscard]] std::string system_prompt_for(Io, const Selection& selection,
                                            const prefill::Config& config,
                                            std::string_view custom_identity = {});

// AGENTTY_PREFILL_PROFILE, read once per process. `pinned` is the profile it
// names; `invalid` holds the raw value when it names none (so the caller can
// warn). Never written to settings.
struct PrefillPin {
    std::optional<prefill::Profile> pinned;
    std::string invalid;
};
[[nodiscard]] const PrefillPin& prefill_pin() noexcept;
[[nodiscard]] PrefillPin parse_prefill_pin(const char* env_value);

// The config a TUI turn uses: the pinned preset when the env names one,
// otherwise the stored config.
[[nodiscard]] prefill::Config effective_prefill(const prefill::Config& stored);

// True when `selection` gets the compact local-model prompt: an OpenAI-compat
// server you run (loopback / LAN, plain HTTP). Shared so the main turn and
// subagents / `agentty run` can't disagree about which prompt a model gets.
[[nodiscard]] bool uses_local_prompt(const Selection& selection);

// The compact prompt for a selection uses_local_prompt() accepts: the `local`
// prefill profile, the same text on every endpoint.
[[nodiscard]] std::string local_system_prompt(Io);

} // namespace agentty::provider
