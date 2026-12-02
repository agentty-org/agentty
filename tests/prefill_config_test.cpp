// prefill_config_test - the runtime facts the static_asserts in
// src/domain/prefill_config.cpp cannot see: the live native registry.

#include "agtest.hpp"

#include "agentty/domain/prefill_config.hpp"
#include "agentty/tool/registry.hpp"
#include "agentty/tool/tool_plan.hpp"

#include <optional>
#include <string>

namespace pf = agentty::prefill;
namespace tools = agentty::tools;

// A native tool missing from kToolTable falls into Other, which only `local`
// and `agentty` carry. That is safe, but it means the table is stale.
TEST_CASE("every native tool has a prefill group") {
    std::string missing;
    for (const auto& t : tools::native_registry())
        if (t.origin == tools::ToolOrigin::Native && pf::group_of(t.name.value) == pf::ToolGroup::Other)
            missing += t.name.value + " ";
    check(missing.empty(), "add to prefill::kToolTable: " + missing);
}

// The reverse: a table entry for a removed or renamed tool would be counted
// in "n / 46 on" and get a pane row that switches nothing.
TEST_CASE("every prefill tool-table entry is a native tool") {
    std::string stale;
    for (const auto& e : pf::kToolTable) {
        bool found = false;
        for (const auto& t : tools::native_registry())
            if (t.origin == tools::ToolOrigin::Native && t.name.value == e.name) found = true;
        if (!found) stale += std::string{e.name} + " ";
    }
    check(stale.empty(), "remove from prefill::kToolTable: " + stale);
}

// `draft` is built around the lean tool set; the two lists must not drift.
TEST_CASE("the core group is exactly the lean core") {
    for (auto n : tools::plan::kLeanCore)
        check(pf::group_of(n) == pf::ToolGroup::Core, std::string{n} + " is core");
    std::size_t core = 0;
    for (const auto& e : pf::kToolTable)
        if (e.group == pf::ToolGroup::Core) ++core;
    check(core == std::size(tools::plan::kLeanCore), "no extra core tools");
}

// The 64 KiB boundaries of verify_identity. Runtime, not static_assert: a
// 64 KiB string walked at compile time exceeds clang's and MSVC's step limit.
TEST_CASE("identity size cap boundaries") {
    using E = pf::IdentityError;
    const std::string at_cap(pf::kIdentityMaxBytes, 'x');
    const std::string over_cap(pf::kIdentityMaxBytes + 1, 'x');
    auto err = [](std::string_view b, bool ok) {
        const auto r = pf::verify_identity(b, ok);
        return r ? std::optional<E>{} : std::optional<E>{r.error()};
    };
    check(err(over_cap, true) == E::TooLarge, "one byte over the cap is refused");
    // Size and encoding are reported before approval, so the pane says what
    // to fix before asking for approval.
    check(err(over_cap, false) == E::TooLarge, "size is checked before approval");
    check(err(at_cap, false) == E::NotApproved, "at the cap, approval decides");
    const auto ok = pf::verify_identity(at_cap, true);
    check(ok.has_value() && ok->size() == pf::kIdentityMaxBytes, "exactly the cap is accepted");
}
