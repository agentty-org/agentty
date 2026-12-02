#pragma once
// agentty::provider — the SHARED system-prompt policy: the agent/tool/RAG
// instruction text plus CLAUDE.md-tier and learned-memory assembly, used by
// EVERY provider (Anthropic, native ChatGPT/Codex, hosted OpenAI-compatible).
//
// This used to live under provider::anthropic, which was a layering bug: a
// Claude-namespaced function was the single source of truth for all wires. It
// now sits at the provider:: root so the SSOT isn't misfiled, and per-provider
// divergence goes through prompt_overlay() (a small appended DELTA) rather than
// forking the whole base. Pure string building — no wire, no SSE, no network.
// The prompt is composed in C++ and baked into the binary; nothing is read
// from disk at runtime, so there is no prompt-injection surface. See prompt.cpp.

#include <string>
#include <string_view>
#include <vector>

#include "agentty/domain/prefill_config.hpp"
#include "agentty/provider/provider.hpp"   // provider::ToolSpec
#include "agentty/util/io.hpp"

namespace agentty::provider {

using ToolSpec = provider::ToolSpec;

// The text parts of a prefill: who the model is and which blocks are emitted.
// Tools are not text; they are planned separately.
struct Composition {
    prefill::Identity identity = prefill::Identity::Agentty;
    prefill::SectionSet sections;
    // The verified IDENTITY.md body, used when identity == Custom.
    std::string_view custom_identity;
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

// The single builder of the system prompt text. Blocks are emitted in a fixed
// order, each only when its section is on. SmartMode is per-turn and added by
// the turn builder, so compose ignores it. The Compact identity and the four
// compact sections are not emitted yet (the local prompt still has its own
// builders).
[[nodiscard]] std::string compose(Io, const Composition&);

// The shared base system prompt with live env info (OS/shell stanza, CLAUDE.md
// tiers, learned-memory blocks, skills catalog).
//
// `lean` builds a trimmed variant for SUBAGENTS: it keeps the operational
// discipline (file-editing, shell, context-economy, big-codebases,
// in-house-languages, environment) but OMITS the memory-tools protocol and the
// on-demand skills catalog — a subagent never calls remember/forget/wipe (not
// in its allowlist) and doesn't persist facts, so that large block is pure
// billed dead-weight on its prefix. Default (false) is the full parent prompt.
// Equivalent to compose() with the agentty preset's text (lean = false) or
// kLeanSections (lean = true), both with the agentty identity.
[[nodiscard]] std::string default_system_prompt(Io, bool lean = false);

// Per-provider prompt OVERLAY — a small delta appended to the shared base so a
// specific (usually "pedantic") model can get extra rules or tone tweaks
// WITHOUT forking the whole prompt. `provider_id` is the canonical provider id
// (e.g. "anthropic", "chatgpt", "openai", "ollama"); an unknown or overlay-less
// provider returns an empty string. Baked into the binary like the base.
[[nodiscard]] std::string prompt_overlay(std::string_view provider_id);

// The base prompt with the provider's overlay applied. Callers that know the
// provider id should prefer this over default_system_prompt() so overlays take
// effect; the policy layer (prompt_policy.cpp) uses it.
[[nodiscard]] std::string system_prompt_with_overlay(Io, std::string_view provider_id,
                                                     bool lean = false);

// Tool specs corresponding to our local tool implementations.
[[nodiscard]] std::vector<ToolSpec> default_tools();

} // namespace agentty::provider
