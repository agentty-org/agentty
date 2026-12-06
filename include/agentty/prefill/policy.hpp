#pragma once
// Canonical agent prompt policy.
//
// Prompt selection is runtime policy, not a wire-transport concern. Every
// entry point (TUI, ACP server, tests) calls this function so a provider switch
// cannot silently change tool/RAG behavior through a duplicated if/else tree.

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include "agentty/domain/prefill_config.hpp"
#include "agentty/util/io.hpp"

namespace agentty::provider { struct Selection; }

namespace agentty::prefill {

// The system prompt for every entry point except the TUI turn (ACP, run,
// subagents): hosted models get the full prompt, self-hosted endpoints the
// `local` profile. External ACP agents own their own prompt. `reach` is what
// the request's plan lets the model reach (tool_loading::reach_of). Required:
// a prompt that names tools the request lacks is the bug this guards.
[[nodiscard]] std::string system_prompt_for(Io, const provider::Selection& selection,
                                            const prefill::Reach& reach);

// The interactive TUI turn: the user's prefill config decides the text on
// every model. ACP still gets "" and the ChatGPT overlay still applies.
// `custom_identity` is the verified IDENTITY.md body (empty when unused).
// `reach` is what the turn's plan lets the model reach, so the text names
// only tools the request can carry.
[[nodiscard]] std::string system_prompt_for(Io, const provider::Selection& selection,
                                            const prefill::Config& config,
                                            std::string_view custom_identity,
                                            const prefill::Reach& reach);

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
[[nodiscard]] bool uses_local_prompt(const provider::Selection& selection);

// A model served by a server you run: uses_local_prompt, minus Ollama cloud
// models (`*-cloud`, `*:cloud`), which the local daemon forwards to
// ollama.com and which are large hosted models (D15).
[[nodiscard]] bool is_local_model(const provider::Selection& selection, std::string_view model_id);

// The one-line notice for a local model on a profile other than `local`, or
// empty when there is nothing to say. It sets nothing (D9).
[[nodiscard]] std::string local_prefill_notice(const provider::Selection& selection,
                                               std::string_view model_id,
                                               const prefill::Config& effective,
                                               bool pinned);

// The compact prompt for a selection uses_local_prompt() accepts: the `local`
// prefill profile, the same text on every endpoint. `reach` as above.
[[nodiscard]] std::string local_system_prompt(Io, const prefill::Reach& reach);

// A subagent's system prompt: the prompt the main turn would get on this
// selection (local or lean), then a <subagent> section with the agent type's
// `role`, the rules (blocks/subagent.hpp), its budget and, for a read-only
// type, that it can't change anything. Tools are named only within `reach`.
[[nodiscard]] std::string subagent_prompt(Io, const provider::Selection& selection,
                                          std::string_view role, bool read_only,
                                          int max_turns, std::chrono::seconds wall,
                                          const prefill::Reach& reach);

} // namespace agentty::prefill
