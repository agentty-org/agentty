// prefill_compose_test - provider::compose() is the single prompt builder.
// The byte-identity of the refactor was checked once by diffing the old and
// new builders' output; these cases pin the properties that keep it honest.

#include "agtest.hpp"

#include "agentty/domain/prefill_config.hpp"
#include "agentty/provider/prompt.hpp"
#include "agentty/provider/prompt_policy.hpp"
#include "agentty/provider/selection.hpp"

#include <string>
#include <string_view>

namespace pf = agentty::prefill;
namespace pv = agentty::provider;

namespace {

auto io() { return ::agentty::IoAccess::grant(); }

pv::Composition of(pf::Profile p) {
    const auto c = pf::apply_profile({}, p);
    return {c.identity, c.sections, {}};
}

bool has(const std::string& s, std::string_view needle) {
    return s.find(needle) != std::string::npos;
}

} // namespace

TEST_CASE("default_system_prompt is compose() over the agentty and lean sets") {
    check(pv::default_system_prompt(io(), false) == pv::compose(io(), of(pf::Profile::Agentty)),
          "full prompt == agentty preset");
    check(pv::default_system_prompt(io(), true)
              == pv::compose(io(), {pf::Identity::Agentty, pv::kLeanSections, {}}),
          "lean prompt == kLeanSections");
}

// Every agentty-owned section is emitted exactly when its flag is on.
TEST_CASE("each tagged section follows its flag") {
    using S = pf::Section;
    for (S s : {S::FileEditing, S::Shell, S::ToolBatching, S::OutputFormatting,
                S::ContextEconomy, S::BigCodebases, S::SearchStrategy,
                S::InHouseLanguages, S::ConversationMemory, S::ToolRules,
                S::DoingWork, S::OutputRules, S::Environment, S::ShellNotes,
                S::MemoryTools}) {
        const std::string open = "<" + std::string{pf::tag_name(s)} + ">\n";
        pv::Composition with{pf::Identity::None, pf::SectionSet{s}, {}};
        pv::Composition without = of(pf::Profile::Agentty);
        without.sections = without.sections | of(pf::Profile::Local).sections;
        without.sections.set(s, false);
        check(has(pv::compose(io(), with), open), std::string{pf::tag_name(s)} + " on");
        check(!has(pv::compose(io(), without), open), std::string{pf::tag_name(s)} + " off");
    }
}

TEST_CASE("identity variants") {
    const pf::SectionSet none{};
    check(pv::compose(io(), {pf::Identity::None, none, {}}).empty(), "none profile is empty");
    check(pv::compose(io(), of(pf::Profile::None)).empty(), "none preset is empty");
    const auto agentty = pv::compose(io(), {pf::Identity::Agentty, none, {}});
    const auto compact = pv::compose(io(), {pf::Identity::Compact, none, {}});
    check(agentty.starts_with("You are agentty") && has(agentty, "Act, don't ask"), "agentty line");
    check(compact.starts_with("You are agentty") && has(compact, "Keep replies concise"), "compact line");
    check(compact.size() < agentty.size(), "compact is shorter");
    check(pv::compose(io(), {pf::Identity::Custom, none, "I am a test persona."})
              == "I am a test persona.\n\n",
          "custom identity is emitted verbatim");
}

// Profiles further up the ladder never emit less text.
TEST_CASE("prompt size follows the ladder") {
    std::size_t prev = 0;
    for (pf::Profile p : {pf::Profile::None, pf::Profile::Chat, pf::Profile::Draft,
                          pf::Profile::Refine, pf::Profile::Build, pf::Profile::Agentty}) {
        const auto n = pv::compose(io(), of(p)).size();
        check(n >= prev, std::string{pf::to_string(p)} + " >= previous rung");
        prev = n;
    }
}

// The TUI turn's overload: the stored config decides the text on every model,
// so the default config reproduces today's hosted prompt and `local` today's
// local one, whichever endpoint is selected.
TEST_CASE("TUI prompt follows the prefill config on every provider") {
    namespace pr = agentty::provider;
    const auto anthropic = pr::parse_selection("anthropic");
    const auto ollama = pr::parse_selection("ollama");
    const auto agentty_cfg = pf::default_config();
    const auto local_cfg = pf::apply_profile({}, pf::Profile::Local);
    check(pr::system_prompt_for(io(), anthropic, agentty_cfg) == pr::system_prompt_for(io(), anthropic),
          "default config == today's hosted prompt");
    check(pr::system_prompt_for(io(), ollama, local_cfg) == pr::system_prompt_for(io(), ollama),
          "local config == today's local prompt");
    check(pr::system_prompt_for(io(), ollama, agentty_cfg) == pr::default_system_prompt(io(), false),
          "a local endpoint can take the full prompt");
    check(pr::system_prompt_for(io(), anthropic, pf::apply_profile({}, pf::Profile::None)).empty(),
          "none sends no text");
}

// A profile with no tool says so, so a request for one gets an answer, not an
// empty turn; any advertised tool drops the line.
TEST_CASE("TUI prompt says when no tool is available") {
    namespace pr = agentty::provider;
    const auto anthropic = pr::parse_selection("anthropic");
    constexpr std::string_view note = "No tools are available";
    auto chat = pf::apply_profile({}, pf::Profile::Chat);
    check(!pf::advertises_tools(chat), "chat advertises nothing");
    check(has(pr::system_prompt_for(io(), anthropic, chat), note), "chat carries the line");
    check(!has(pr::system_prompt_for(io(), anthropic, pf::apply_profile({}, pf::Profile::Draft)), note),
          "draft does not");
    chat.mcp = true;
    check(!has(pr::system_prompt_for(io(), anthropic, chat), note), "MCP alone drops it");
    // The line lives in the formatting text; without one nothing is added.
    auto bare = pf::apply_profile({}, pf::Profile::Chat);
    bare.sections.set(pf::Section::OutputFormatting, false);
    check(!has(pr::system_prompt_for(io(), anthropic, bare), note), "no section, no line");
    // Compact formatting carries it inside <output-rules>.
    bare.sections.set(pf::Section::OutputRules, true);
    const auto compact = pr::system_prompt_for(io(), anthropic, bare);
    check(has(compact, note) && compact.find(note) < compact.find("</output-rules>"),
          "compact formatting carries the line");
    check(!has(pr::default_system_prompt(io(), false), note), "never in the default prompt");
}

// <smart-mode> is sent only when the row is on, Smart Mode orchestrates and
// `task` is on the wire; its last sentence follows the turn's complexity.
TEST_CASE("smart-mode block and when it is sent") {
    namespace pr = agentty::provider;
    namespace sm = agentty::smart;
    auto cfg = pf::default_config();
    check(pr::sends_smart_mode(cfg, true), "agentty + orchestrating sends it");
    check(!pr::sends_smart_mode(cfg, false), "not without orchestration");
    cfg.tools.set_tool("task", false);
    check(!pr::sends_smart_mode(cfg, true), "not without `task`");
    cfg = pf::default_config();
    cfg.sections.set(pf::Section::SmartMode, false);
    check(!pr::sends_smart_mode(cfg, true), "not with the row off");
    check(!pr::sends_smart_mode(pf::apply_profile({}, pf::Profile::Build), true),
          "build has no smart-mode row on");

    const auto trivial = pr::smart_mode_block(sm::Complexity::Trivial);
    const auto complex = pr::smart_mode_block(sm::Complexity::Complex);
    check(has(trivial, "<smart-mode>") && has(trivial, "</smart-mode>"), "tagged");
    check(has(trivial, "This turn is trivial") && has(complex, "This turn is complex"),
          "the last sentence follows complexity");
}

TEST_CASE("AGENTTY_PREFILL_PROFILE parsing") {
    namespace pr = agentty::provider;
    check(!pr::parse_prefill_pin(nullptr).pinned && pr::parse_prefill_pin(nullptr).invalid.empty(),
          "unset pins nothing");
    check(!pr::parse_prefill_pin("").pinned && pr::parse_prefill_pin("").invalid.empty(),
          "empty pins nothing");
    check(pr::parse_prefill_pin("draft").pinned == pf::Profile::Draft, "draft pins draft");
    const auto bad = pr::parse_prefill_pin("custom");
    check(!bad.pinned && bad.invalid == "custom", "custom is not a preset");
    const auto typo = pr::parse_prefill_pin("Draft");
    check(!typo.pinned && typo.invalid == "Draft", "names are case-sensitive");
}

// D15: Ollama cloud models go through the local daemon but are not local.
// D9: the notice only speaks, and only when the profile is not `local`.
TEST_CASE("local prefill notice") {
    namespace pr = agentty::provider;
    const auto ollama = pr::parse_selection("ollama");
    const auto anthropic = pr::parse_selection("anthropic");
    check(pr::is_local_model(ollama, "gemma3:4b"), "an Ollama model is local");
    check(!pr::is_local_model(ollama, "gpt-oss:120b-cloud"), "-cloud is not local");
    check(!pr::is_local_model(ollama, "qwen3-coder:480b:cloud"), ":cloud is not local");
    check(!pr::is_local_model(anthropic, "claude-sonnet-4-5"), "hosted is not local");

    const auto agentty_cfg = pf::default_config();
    const auto local_cfg = pf::apply_profile({}, pf::Profile::Local);
    const auto n = pr::local_prefill_notice(ollama, "gemma3:4b", agentty_cfg, false);
    check(n.find("gemma3:4b") != std::string::npos && n.find("Settings") != std::string::npos,
          "names the model and where to change it");
    check(pr::local_prefill_notice(ollama, "gemma3:4b", agentty_cfg, true).find("AGENTTY_PREFILL_PROFILE")
              != std::string::npos, "under a pin, names the pin");
    check(pr::local_prefill_notice(ollama, "gemma3:4b", local_cfg, false).empty(), "silent on local");
    check(pr::local_prefill_notice(ollama, "gpt-oss:120b-cloud", agentty_cfg, false).empty(),
          "silent on a cloud model");
    check(pr::local_prefill_notice(anthropic, "claude-sonnet-4-5", agentty_cfg, false).empty(),
          "silent on hosted");
}
