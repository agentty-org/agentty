#pragma once
// agentty::prefill::mentions - the tools a prefill block names, checked at
// build time and rendered per turn.
//
// A block that names a tool the turn does not send primes the model to call a
// tool it does not have (ToolBeHonest, EMNLP 2024). So block prose marks every
// tool it names, and the marks decide the text:
//
//   @name                      a tool; renders as `name` (the prose keeps its backticks)
//   {?a,b}text{:}fallback{/}   `text` when tools a and b are all on, else `fallback`
//   {?a}text{/}                `text` when a is on, else nothing
//   @@                         a literal '@'
//
// Guards nest. A tool is covered where a guard on its path tests it; a tool
// named where it is not covered is one the block needs, and the block is not
// sent while a need is off. A fallback never names a tool its own guard tests.
//
// The text depends on which tools are enabled, never on which are loaded or
// on demand this turn, so it stays byte-stable across a thread.
//
// fault() is the build-time check (blocks.cpp): an unknown name, a broken
// guard, or a tool named without its mark is a compile error. Pure; parsing
// and rendering allocate.

#include <cstddef>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "agentty/domain/prefill_config.hpp"
#include "agentty/prefill/blocks/compact/conversation_memory.hpp"
#include "agentty/prefill/blocks/compact/doing_work.hpp"
#include "agentty/prefill/blocks/compact/output_rules.hpp"
#include "agentty/prefill/blocks/compact/tool_rules.hpp"
#include "agentty/prefill/blocks/context/memory_tools.hpp"
#include "agentty/prefill/blocks/instructions/big_codebases.hpp"
#include "agentty/prefill/blocks/instructions/context_economy.hpp"
#include "agentty/prefill/blocks/instructions/file_editing.hpp"
#include "agentty/prefill/blocks/instructions/in_house_languages.hpp"
#include "agentty/prefill/blocks/instructions/output_formatting.hpp"
#include "agentty/prefill/blocks/instructions/search_strategy.hpp"
#include "agentty/prefill/blocks/instructions/shell.hpp"
#include "agentty/prefill/blocks/instructions/tool_batching.hpp"

namespace agentty::prefill::mentions {

// Tools the request planner adds itself, so no selection turns them off. Prose
// may name them anywhere; the wire test checks they ride when named.
inline constexpr std::string_view kPlannerTools[] = {"tool_search"};

[[nodiscard]] constexpr bool is_planner_tool(std::string_view name) noexcept {
    for (auto p : kPlannerTools) if (p == name) return true;
    return false;
}

[[nodiscard]] constexpr bool known(std::string_view name) noexcept {
    return tool_index(name) < kToolTable.size() || is_planner_tool(name);
}

// Whether prose may name `name` when the tools in `on` are enabled.
[[nodiscard]] constexpr bool sent(const ToolSelection& on, std::string_view name) noexcept {
    return is_planner_tool(name) || on.enabled(name);
}

struct Guard {
    std::vector<std::string_view> tools;
    int parent = -1;              // enclosing guard, -1 at top level
    bool parent_fallback = false; // which branch of the parent holds this guard
};

struct Part {
    std::string_view text;        // literal text, or the tool's name
    bool ref = false;
    int guard = -1;               // innermost guard, -1 at top level
    bool fallback = false;        // in that guard's {:} branch
};

// A marked text, parsed once. Parse with parse(); fault is empty when the text
// is well formed, and every other function requires that.
struct Marked {
    std::vector<Guard> guards;
    std::vector<Part> parts;
    std::string fault;
};

namespace detail {

[[nodiscard]] constexpr bool ident(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

[[nodiscard]] constexpr std::string_view run_at(std::string_view t, std::size_t i) noexcept {
    std::size_t j = i;
    while (j < t.size() && ident(t[j])) ++j;
    return t.substr(i, j - i);
}

// A tool name the way prose names one: in a code span (`grep`, `edit.x`,
// `search(`) or, being unmistakable, any name with an underscore.
[[nodiscard]] constexpr bool reads_as_tool(std::string_view t, std::size_t i,
                                           std::string_view name) noexcept {
    if (!known(name)) return false;
    const std::size_t end = i + name.size();
    const bool spanned = i > 0 && t[i - 1] == '`' && end < t.size()
        && (t[end] == '`' || t[end] == '.' || t[end] == '(');
    return spanned || name.find('_') != std::string_view::npos;
}

[[nodiscard]] constexpr std::string near(std::string_view t, std::size_t i) {
    const std::size_t from = i > 30 ? i - 30 : 0;
    return " near \"" + std::string{t.substr(from, 60)} + "\"";
}

[[nodiscard]] constexpr const Guard& at(const Marked& m, int g) noexcept {
    return m.guards[static_cast<std::size_t>(g)];
}

[[nodiscard]] constexpr bool held(const Guard& g, const ToolSelection& on) noexcept {
    for (auto n : g.tools) if (!sent(on, n)) return false;
    return true;
}

[[nodiscard]] constexpr bool emitted(const Marked& m, int g, bool fallback,
                                     const ToolSelection& on) noexcept {
    for (; g >= 0; fallback = at(m, g).parent_fallback, g = at(m, g).parent)
        if (held(at(m, g), on) == fallback) return false;
    return true;
}

[[nodiscard]] constexpr bool covered(const Marked& m, int g, bool fallback,
                                     std::string_view name) noexcept {
    for (; g >= 0; fallback = at(m, g).parent_fallback, g = at(m, g).parent) {
        if (fallback) continue;
        for (auto n : at(m, g).tools) if (n == name) return true;
    }
    return false;
}

constexpr void add_once(std::vector<std::string_view>& v, std::string_view n) {
    for (auto o : v) if (o == n) return;
    v.push_back(n);
}

} // namespace detail

[[nodiscard]] constexpr Marked parse(std::string_view t) {
    Marked m;
    int g = -1;
    bool fb = false;
    std::size_t lit = 0;
    const auto flush = [&](std::size_t end) {
        if (end > lit) m.parts.push_back(Part{t.substr(lit, end - lit), false, g, fb});
    };
    const auto fail = [&](std::string why, std::size_t i) {
        m.fault = "prefill block: " + why + detail::near(t, i);
        return m;
    };
    std::size_t i = 0;
    while (i < t.size()) {
        if (t.substr(i, 2) == "{?") {
            const auto close = t.find('}', i + 2);
            if (close == std::string_view::npos) return fail("unclosed {? condition", i);
            Guard guard{{}, g, fb};
            std::string_view cond = t.substr(i + 2, close - i - 2);
            while (true) {
                const auto comma = cond.find(',');
                const auto name = cond.substr(0, comma);
                if (!known(name) || is_planner_tool(name))
                    return fail("guard on `" + std::string{name}
                                + "`, which is not a tool a selection turns on or off", i);
                guard.tools.push_back(name);
                if (comma == std::string_view::npos) break;
                cond.remove_prefix(comma + 1);
            }
            flush(i);
            m.guards.push_back(std::move(guard));
            g = static_cast<int>(m.guards.size()) - 1;
            fb = false;
            i = lit = close + 1;
            continue;
        }
        if (t.substr(i, 3) == "{:}") {
            if (g < 0 || fb) return fail("{:} outside a guard's text", i);
            flush(i);
            fb = true;
            i = lit = i + 3;
            continue;
        }
        if (t.substr(i, 3) == "{/}") {
            if (g < 0) return fail("{/} closes no guard", i);
            flush(i);
            fb = detail::at(m, g).parent_fallback;
            g = detail::at(m, g).parent;
            i = lit = i + 3;
            continue;
        }
        if (t[i] == '@') {
            if (i + 1 < t.size() && t[i + 1] == '@') {
                flush(i + 1);
                i = lit = i + 2;
                continue;
            }
            const auto name = detail::run_at(t, i + 1);
            if (!known(name))
                return fail("`@" + std::string{name} + "` names no tool (write @@ for a literal @)", i);
            if (g >= 0 && fb)
                for (auto n : detail::at(m, g).tools)
                    if (n == name)
                        return fail("`@" + std::string{name} + "` in the fallback of its own guard", i);
            flush(i);
            m.parts.push_back(Part{name, true, g, fb});
            i = lit = i + 1 + name.size();
            continue;
        }
        if (detail::ident(t[i]) && (i == 0 || !detail::ident(t[i - 1]))) {
            const auto name = detail::run_at(t, i);
            if (detail::reads_as_tool(t, i, name))
                return fail("tool `" + std::string{name} + "` named without its mark: write @"
                            + std::string{name}, i);
            i += name.size();
            continue;
        }
        ++i;
    }
    if (g >= 0) return fail("guard not closed with {/}", t.size());
    flush(t.size());
    return m;
}

// The first markup fault in `text`, or "" when it is well formed.
[[nodiscard]] constexpr std::string fault(std::string_view text) { return parse(text).fault; }

// The marked text as sent with the tools in `on`.
[[nodiscard]] constexpr std::string render(const Marked& m, const ToolSelection& on) {
    std::string out;
    for (const auto& p : m.parts)
        if (detail::emitted(m, p.guard, p.fallback, on)) out += p.text;
    return out;
}

// Every tool the text names in any branch, once each.
[[nodiscard]] constexpr std::vector<std::string_view> mentioned(const Marked& m) {
    std::vector<std::string_view> out;
    for (const auto& p : m.parts) if (p.ref) detail::add_once(out, p.text);
    return out;
}

// The tools the text needs: named where no guard covers them.
[[nodiscard]] constexpr std::vector<std::string_view> needs(const Marked& m) {
    std::vector<std::string_view> out;
    for (const auto& p : m.parts)
        if (p.ref && !is_planner_tool(p.text) && !detail::covered(m, p.guard, p.fallback, p.text))
            detail::add_once(out, p.text);
    return out;
}

// True when every tool the text needs is sent.
[[nodiscard]] constexpr bool sendable(const Marked& m, const ToolSelection& on) {
    for (auto n : needs(m)) if (!sent(on, n)) return false;
    return true;
}

// The off tools that made a reached guard fall back, once each: what the pane
// shows next to a section.
[[nodiscard]] constexpr std::vector<std::string_view> fell_back(const Marked& m,
                                                                const ToolSelection& on) {
    std::vector<std::string_view> out;
    for (const auto& g : m.guards) {
        if (!detail::emitted(m, g.parent, g.parent_fallback, on) || detail::held(g, on)) continue;
        for (auto n : g.tools) if (!sent(on, n)) detail::add_once(out, n);
    }
    return out;
}

// Parses text every caller has proven well formed (blocks.cpp static_asserts
// each marked text): a fault here is a broken invariant.
[[nodiscard]] constexpr Marked parse_checked(std::string_view text) {
    auto m = parse(text);
    if (!m.fault.empty()) std::terminate();
    return m;
}

[[nodiscard]] constexpr std::string render(std::string_view text, const ToolSelection& on) {
    return render(parse_checked(text), on);
}

} // namespace agentty::prefill::mentions

namespace agentty::prefill {

// The marked text of each fixed section, or nothing for a section built from
// Inputs or per turn. A switch without default: -Wswitch names a section left out.
[[nodiscard]] constexpr std::optional<std::string_view> marked_block(Section s) {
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

// A fixed section's text for the tools in `on`, or nothing when it is not
// sent: the section is not fixed, or it needs a tool that is off.
[[nodiscard]] constexpr std::optional<std::string> fixed_text(Section s, const ToolSelection& on) {
    const auto marked = marked_block(s);
    if (!marked) return std::nullopt;
    const auto m = mentions::parse_checked(*marked);
    if (!mentions::sendable(m, on)) return std::nullopt;
    return mentions::render(m, on);
}

// Whether a section built per turn is sent with the tools in `on`. The skills
// catalog tells the model to load a skill with `skill` and `read` its files.
[[nodiscard]] constexpr bool sends_dynamic(Section s, const ToolSelection& on) noexcept {
    return s != Section::Skills || (on.enabled("skill") && on.enabled("read"));
}

// What the pane says about a section under the tools in `on`: "" when it is
// sent as written, else why it is shorter or not sent ("`task` off: shorter").
[[nodiscard]] constexpr std::string section_note(Section s, const ToolSelection& on) {
    const auto join = [](const std::vector<std::string_view>& names) {
        std::string out;
        for (auto n : names) out += (out.empty() ? "`" : ", `") + std::string{n} + "`";
        return out;
    };
    if (!sends_dynamic(s, on)) return "`skill` or `read` off: not sent";
    const auto marked = marked_block(s);
    if (!marked) return {};
    const auto m = mentions::parse_checked(*marked);
    std::vector<std::string_view> missing;
    for (auto n : mentions::needs(m)) if (!mentions::sent(on, n)) missing.push_back(n);
    if (!missing.empty()) return join(missing) + " off: not sent";
    const auto fell = mentions::fell_back(m, on);
    if (!fell.empty()) return join(fell) + " off: shorter";
    return {};
}

} // namespace agentty::prefill
