// prefill_compose_test - provider::compose() is the single prompt builder.
// The byte-identity of the refactor was checked once by diffing the old and
// new builders' output; these cases pin the properties that keep it honest.

#include "agtest.hpp"

#include "agentty/domain/prefill_config.hpp"
#include "agentty/provider/prompt.hpp"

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
