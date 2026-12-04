#include "agentty/prefill/policy.hpp"

#include <cstdlib>

#include "agentty/provider/openai/transport.hpp"
#include "agentty/prefill/compose.hpp"
#include "agentty/prefill/gather.hpp"
#include "agentty/provider/selection.hpp"

namespace agentty::prefill {

std::string system_prompt_for(Io io, const provider::Selection& selection,
                              std::optional<prefill::ToolSelection> sendable) {
    // An ACP backend is a delegated agent, not a model wire transport. Its
    // session owns instructions; provider::Request.system_prompt is ignored.
    if (selection.kind == provider::Kind::ExternalAcp) return {};

    if (selection.kind == provider::Kind::OpenAI) {
        // ChatGPT/Codex carries a localhost:0 sentinel Endpoint because its
        // long-lived transport does not use the generic endpoint at all. Its
        // registry capability must win before localhost detection.
        if (selection.is_oauth_native())
            return system_prompt_with_overlay(io, "chatgpt", false, sendable);

        // Compact prompting is a model/endpoint capability decision, not a
        // provider-brand decision. Keep it for self-hosted servers (Ollama's
        // native API, or an OpenAI-compatible one), where small models
        // benefit from short imperative instructions. "Self-hosted" means a
        // server YOU run -- loopback, a LAN box (192.168.x.x, gpu-box,
        // *.local), a tailnet -- the same rule the window probe uses. It used
        // to be loopback-only, so a llama.cpp/vLLM on another machine fed
        // gpt-oss the long hosted prompt and none of the local action rules
        // (#91).
        if (uses_local_prompt(selection))
            return local_system_prompt(io, sendable);

        // Hosted OpenAI-compatible model on the shared base + any openai delta.
        return system_prompt_with_overlay(io, "openai", false, sendable);
    }

    // Anthropic (and any other wire that reaches here) receives the shared
    // agent/tool/RAG policy plus its provider overlay. Provider adapters only
    // decide how this string is encoded on their wire.
    return system_prompt_with_overlay(io, "anthropic", false, sendable);
}

std::string system_prompt_for(Io io, const provider::Selection& selection,
                              const prefill::Config& config,
                              std::string_view custom_identity,
                              std::optional<prefill::ToolSelection> sendable) {
    if (selection.kind == provider::Kind::ExternalAcp) return {};
    const Composition c{config.identity, config.sections, custom_identity,
                        !prefill::advertises_tools(config), sendable.value_or(config.tools)};
    return with_overlay(compose(c, gather(io, c.sections)),
                        selection.kind != provider::Kind::OpenAI ? "anthropic"
                        : selection.is_oauth_native()            ? "chatgpt"
                                                                 : "openai");
}

PrefillPin parse_prefill_pin(const char* env_value) {
    if (env_value == nullptr || *env_value == '\0') return {};
    if (auto p = prefill::parse_profile(env_value)) return {p, {}};
    return {std::nullopt, env_value};
}

const PrefillPin& prefill_pin() noexcept {
    static const PrefillPin pin = parse_prefill_pin(std::getenv("AGENTTY_PREFILL_PROFILE"));
    return pin;
}

prefill::Config effective_prefill(const prefill::Config& stored) {
    if (const auto& p = prefill_pin().pinned) return prefill::apply_profile(stored, *p);
    return stored;
}

bool uses_local_prompt(const provider::Selection& selection) {
    if (selection.kind != provider::Kind::OpenAI || selection.is_oauth_native()) return false;
    const auto& ep = selection.openai_endpoint;
    // Ollama's native API is always a server you run.
    if (ep.native_api) return true;
    return !ep.use_tls && provider::openai::detail::is_local_endpoint(ep);
}

bool is_local_model(const provider::Selection& selection, std::string_view model_id) {
    if (!uses_local_prompt(selection)) return false;
    return !(model_id.ends_with("-cloud") || model_id.ends_with(":cloud"));
}

std::string local_prefill_notice(const provider::Selection& selection, std::string_view model_id,
                                 const prefill::Config& effective, bool pinned) {
    if (!is_local_model(selection, model_id)) return {};
    if (prefill::detect_profile(effective) == prefill::Profile::Local) return {};
    std::string name = model_id.empty() ? std::string{"this model"} : std::string{model_id};
    return name + " runs on a local server: the local prefill profile usually performs "
           "best there \xc2\xb7 "
         + (pinned ? std::string{"pinned by AGENTTY_PREFILL_PROFILE"}
                   : std::string{"Settings \xe2\x86\x92 Prefill \xe2\x86\x92 Profile"});
}

std::string local_system_prompt(Io io, std::optional<prefill::ToolSelection> sendable) {
    const auto c = prefill::apply_profile({}, prefill::Profile::Local);
    return compose({c.identity, c.sections, {}, false, sendable.value_or(c.tools)},
                   gather(io, c.sections));
}

} // namespace agentty::prefill
