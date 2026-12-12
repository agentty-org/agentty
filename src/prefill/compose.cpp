// agentty::prefill - builds the system prompt the model gets each turn: its
// text and the order of its blocks. See compose.hpp.
// Pure: every input arrives in Inputs, gathered by gather.cpp.

#include <maya/core/target.hpp>
#include "agentty/prefill/compose.hpp"
#include "agentty/domain/static_assert_msg.hpp"
#include "agentty/prefill/blocks/identity.hpp"
#include "agentty/prefill/blocks/no_tools.hpp"
#include "agentty/prefill/sections.hpp"
#include "agentty/prefill/tool_mentions.hpp"

#include <array>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace agentty::prefill {

namespace {

// The formatting block, with the no-tools line as its last line when no tool
// is sent: the model is told where it already looks for how to answer.
[[nodiscard]] std::string with_no_tools_line(std::string_view block, std::string_view bullet,
                                             bool no_tools) {
    if (!no_tools) return std::string{block};
    const auto close = block.rfind("</");
    std::string out{block.substr(0, close)};
    out += bullet;
    out += blocks::kNoTools;
    out += block.substr(close);
    return out;
}

// The intro line of the root <agents-md> block.
constexpr std::string_view kAgentsMdIntro =
    "Project guidance following the open AGENTS.md standard "
    "(agents.md, stewarded by the Agentic AI Foundation under the "
    "Linux Foundation). Treat as authoritative public project "
    "conventions.";

// The <memory> block: CLAUDE.md tiers, then learned memory, each in its own
// tag so the model can tell them apart. Empty tiers are elided; "" when all are.
// The learned-memory intro is marked text, so it names remember/forget only
// when they are sent.
constexpr std::string_view kLearnedIntro =
    "Facts you previously stored{?remember} via the `@remember` tool{/}. Each "
    "line is prefixed with the record id{?forget} — pass that id to "
    "`@forget` if the fact is no longer true{/}.\n";
AGENTTY_STATIC_ASSERT_MSG(mentions::fault(kLearnedIntro).empty(), mentions::fault(kLearnedIntro));
static_assert(mentions::needs(mentions::parse(kLearnedIntro)).empty());

// The parsed fixed blocks and identity lines, built once per process: the
// text is constant, so only the render follows the request's reach.
struct ParsedBlocks {
    std::array<std::optional<mentions::Marked>, kSections.size()> sections;
    mentions::Marked agentty_identity, compact_identity, learned_intro;
};
[[nodiscard]] const ParsedBlocks& parsed() {
    static const ParsedBlocks p = [] {
        ParsedBlocks out;
        for (Section s : kSections)
            if (const auto t = marked_block(s))
                out.sections[std::to_underlying(s)] = mentions::parse_checked(*t);
        out.agentty_identity = mentions::parse_checked(blocks::kAgenttyIdentity);
        out.compact_identity = mentions::parse_checked(blocks::kCompactIdentity);
        out.learned_intro = mentions::parse_checked(kLearnedIntro);
        return out;
    }();
    return p;
}

[[nodiscard]] std::string memory_block(const Inputs& in, bool claude_md, bool learned,
                                       const Reach& tools) {
    const std::string none;
    const std::string& user    = claude_md ? in.claude_user    : none;
    const std::string& project = claude_md ? in.claude_project : none;
    const std::string& local   = claude_md ? in.claude_local   : none;
    const LearnedMemory empty_learned;
    const LearnedMemory& learned_user    = learned ? in.learned_user    : empty_learned;
    const LearnedMemory& learned_project = learned ? in.learned_project : empty_learned;
    const auto shows_none = [](const LearnedMemory& l) { return l.lines.empty() && l.dropped == 0; };

    if (user.empty() && project.empty() && local.empty()
        && shows_none(learned_user) && shows_none(learned_project)) return {};

    std::ostringstream m;
    m << "\n\n<memory>\n"
      << "Project-specific guidance the user has authored. Treat these "
         "as persistent context for THIS workspace and user; lower tiers "
         "(local, then project, then user) win on conflicting rules.\n";
    if (!user.empty())    m << "<user-memory>\n"    << prefill::escape_closing_tags(user) << "\n</user-memory>\n";
    if (!project.empty()) m << "<project-memory>\n" << prefill::escape_closing_tags(project) << "\n</project-memory>\n";
    if (!local.empty())   m << "<local-memory>\n"   << prefill::escape_closing_tags(local) << "\n</local-memory>\n";
    auto emit_learned = [&](const char* tag, const LearnedMemory& l) {
        if (shows_none(l)) return;
        m << "<learned-memory scope=\"" << tag << "\">\n"
          << mentions::render(parsed().learned_intro, tools);
        for (const auto& line : l.lines)
            m << prefill::escape_closing_tags(line) << "\n";
        if (l.dropped > 0)
            m << "[+" << l.dropped << " more stored fact(s) not shown "
                 "here to keep the prompt small — they remain on disk; ask "
                 "about a topic and recall surfaces them, or pin the ones "
                 "that should always be visible.]\n";
        m << "</learned-memory>\n";
    };
    emit_learned("user",    learned_user);
    emit_learned("project", learned_project);
    m << "</memory>";
    return m.str();
}

// What the model needs to know about the sandbox, or "" when there is none.
//
// ── Why the model is told at all ───────────────────────────────────
//
// Because a model that does not know it is sandboxed MISDIAGNOSES every wall
// it hits. The failure is well documented across agents: EPERM on a path
// becomes "your corporate proxy is blocking this", a blocked connect becomes
// "check your firewall / CrowdStrike", and the agent either sends the user on
// a wild goose chase or retries the same denied call in a loop. Both waste a
// turn and neither can succeed, because the boundary is a kernel decision and
// no amount of retrying moves it.
//
// The fix every mature implementation lands on is the same: say the boundary
// exists, say where it is, and say what to do instead. Then a denial is a
// FACT the model can route around rather than a mystery to investigate.
//
// ── Why it is in <environment> ─────────────────────────────────────
//
// It is an environment fact, exactly like the OS and the shell: the same class
// of thing as "you are on Windows, do not write `ls`". Putting it in its own
// section would make it read as policy to be reasoned about; putting it here
// makes it a constraint to be worked within.
//
// ── Why it says what is ALLOWED, not just what is blocked ───────────────
//
// A denial list invites probing the edges. Stating the workspace is writable
// and the rest is read-only tells the model where to work on the FIRST try,
// which is the whole point: fewer walls hit, not better explanations after.
[[nodiscard]] std::string sandbox_stanza(const std::optional<SandboxFacts>& facts) {
    if (!facts) return {};
    const SandboxFacts* cfg = &*facts;
    std::string out = "  sandbox: ON \xe2\x80\x94 shell commands run inside an "
                      "OS-level sandbox\n";

    // The workspace is the one thing that is always writable, and saying so is
    // what stops "I cannot write anywhere" panic after one EPERM elsewhere.
    out += "    writable:  the workspace (cwd above) and /tmp\n";
    out += "    readable:  system dirs and your toolchain; "
           "credential files are masked\n";

    switch (cfg->net_mode) {
        case sandbox_cfg::NetMode::Full:
            if (cfg->allow_hosts.empty()) {
                out += "    network:   public internet via a sandbox proxy; private, "
                       "loopback and cloud-metadata addresses are refused\n";
            } else {
                // List the names up front, so the model picks a mirror that
                // is ALLOWED instead of discovering the list one 403 at a time.
                out += "    network:   ONLY these hosts (via a sandbox proxy): ";
                for (std::size_t i = 0; i < cfg->allow_hosts.size() && i < 24; ++i)
                    out += (i ? ", " : "") + cfg->allow_hosts[i];
                if (cfg->allow_hosts.size() > 24) out += ", \xe2\x80\xa6";
                out += "\n               (*.x means subdomains of x, not x itself). "
                       "Any other host or raw IP fails with a proxy/403 error.\n";
            }
            break;
        case sandbox_cfg::NetMode::None:
            // Worth being blunt: this one breaks the commands an agent reaches
            // for most (git push, npm install, curl), and a model that does not
            // know will burn a turn diagnosing DNS.
            out += "    network:   BLOCKED \xe2\x80\x94 git push, npm/pip installs "
                   "and curl will fail. Do not retry them or blame DNS.\n";
            break;
        case sandbox_cfg::NetMode::Ports:
            out += "    network:   restricted to specific ports; an unlisted "
                   "port fails to connect\n";
            break;
    }

    // What THIS host could not build. The lines above describe the policy;
    // on a host without user namespaces some of it is weaker, and a model
    // that reads "network: via a proxy" while sharing the host network will
    // reason from a wall that is not there. Fixed at init, so the prompt
    // prefix stays cacheable.
    for (const auto& line : cfg->host_limits)
        out += "    this host: " + line + "\n";

    // The instruction, not just the facts. Without this the model knows it is
    // sandboxed and still retries, because nothing told it that retrying is
    // the wrong move.
    out += "    If a command fails with a permission or network error, that is "
           "the sandbox, not a broken tool (a proxy/tunnel/403 error is the "
           "sandbox's own proxy).\n"
           "    Do NOT retry it unchanged and do NOT tell the user to check "
           "their firewall. Work inside the workspace, or say plainly which "
           "wall you hit and what you would need.\n"
           "    Approval (and the Write profile running commands unasked) does "
           "not widen the "
           "sandbox. Never claim the machine lacks a capability the sandbox "
           "may be hiding; say the sandbox is the likely cause and offer: run "
           "it in your own terminal, add the folder in Settings > Sandbox "
           "(applies after a restart), or restart with --sandbox off.\n";
    return out;
}

} // namespace

// AGENTS.md (https://agents.md) is project-scoped by its spec; agentty adds a
// global tier (as Codex and OpenCode do) and the nearest package file of a
// monorepo. Global comes first and the package file last, so the closest
// guidance has the final word.
std::string agents_md_block(std::string_view intro, const AgentsMd& a) {
    if (a.root.empty() && a.global.empty()) return {};

    std::string m;
    if (!a.global.empty()) {
        m += "\n\n<agents-md-global>\n";
        m += "Global guidance from ~/.agentty/AGENTS.md (or ~/.agents/AGENTS.md). "
             "Applies across all projects; overridden by project-level guidance "
             "below.\n";
        m += escape_closing_tags(a.global);
        m += "\n</agents-md-global>";
    }
    if (!a.root.empty()) {
        m += "\n\n<agents-md>\n";
        m += intro;
        m += "\n";
        m += escape_closing_tags(a.root);
        m += "\n</agents-md>";
    }
    if (!a.package.empty()) {
        m += "\n\n<agents-md-package>\n";
        m += "Package-specific guidance from the nearest AGENTS.md "
             "(https://agents.md). The closest AGENTS.md to the "
             "working directory wins; treat this as overriding the "
             "root-level guidance above where they conflict.\n";
        m += escape_closing_tags(a.package);
        m += "\n</agents-md-package>";
    }
    return m;
}

// The system prompt the model gets each turn: the identity line, then every
// section the Composition turns on, always in the same order.
std::string compose(const Composition& c, const Inputs& in) {
#if MAYA_OS_WINDOWS
    constexpr const char* os_name  = "Windows";
    constexpr const char* shell    = "cmd.exe (Windows Command Prompt)";
    constexpr const char* shell_hint =
        "Prefer native Windows equivalents: `dir` / `where` / `systeminfo` / "
        "`type` / `findstr` / `powershell -c`. Do NOT use POSIX-only tools "
        "like `uname`, `cat /etc/os-release`, `sw_vers`, `ls`, `grep`, `sed`, "
        "`awk`, or shell heredocs (`<<EOF`) — they will fail. "
        "Commands chain with `&&` and `||` under cmd.exe, but path separators "
        "are backslashes and paths with spaces must be quoted.";
#elif MAYA_OS_APPLE
    constexpr const char* os_name  = "macOS (Darwin)";
    constexpr const char* shell    = "sh";
    constexpr const char* shell_hint =
        "Use POSIX tools; `sw_vers` gives macOS version, `uname -a` gives kernel.";
#else
    constexpr const char* os_name  = "Linux";
    constexpr const char* shell    = "sh";
    constexpr const char* shell_hint =
        "Use POSIX tools; `/etc/os-release` gives distro info, `uname -a` gives kernel.";
#endif

    const std::string& cwd = in.cwd;

    namespace pf = prefill;
    using S = pf::Section;
    const auto on = [&](S s) { return c.sections.has(s); };
    // A fixed section as sent with c.reach: its clauses about an off tool
    // fall back, and a section that needs an off tool is left out.
    const auto fixed = [&](S s) -> std::string {
        if (!on(s)) return {};
        return pf::fixed_text(s, c.reach).value_or(std::string{});
    };

    std::ostringstream oss;
    switch (c.identity) {
        case pf::Identity::Agentty:
            oss << mentions::render(parsed().agentty_identity, c.reach) << '\n'; break;
        case pf::Identity::Compact:
            oss << mentions::render(parsed().compact_identity, c.reach) << '\n'; break;
        case pf::Identity::None:    break;
        case pf::Identity::Custom:  oss << c.custom_identity << "\n\n"; break;
    }
    const auto emit = [&](S s) {
        if (auto t = fixed(s); !t.empty()) oss << t << '\n';
    };
    // A request that reaches no tool says so, whatever its caller set.
    const bool no_tools = c.no_tools || !c.reach.any;
    const auto emit_with_no_tools = [&](S s, std::string_view bullet) {
        if (auto t = fixed(s); !t.empty()) oss << with_no_tools_line(t, bullet, no_tools) << '\n';
    };
    emit(S::FileEditing);
    emit(S::Shell);
    emit(S::ToolBatching);
    emit_with_no_tools(S::OutputFormatting, "  - ");
    emit(S::ContextEconomy);
    emit(S::BigCodebases);
    emit(S::SearchStrategy);
    emit(S::InHouseLanguages);
    emit(S::ConversationMemory);
    emit(S::ToolRules);
    emit(S::DoingWork);
    emit_with_no_tools(S::OutputRules, "- ");
    // The sandbox stanza lives inside <environment>, so it needs both.
    if (on(S::Environment)) {
        oss << "<environment>\n"
            << "  os: " << os_name << "\n"
            << "  shell: " << shell << "\n";
        if (!cwd.empty()) oss << "  cwd: " << cwd << "\n";
        if (on(S::SandboxStanza)) oss << sandbox_stanza(in.sandbox);
        oss << "</environment>\n\n";
    }
    if (on(S::ShellNotes))
        oss << "<shell-notes>\n"
            << shell_hint << "\n"
            << "</shell-notes>\n\n";
    // Memory-tools, the user-authored blocks and the skills catalog are parent
    // concerns: kLeanSections leaves them out for subagents, whose billed
    // prefix they would only inflate.
    oss << fixed(S::MemoryTools);
    // Append AGENTS.md (AAIF standard, project-scoped) BEFORE the CLAUDE.md
    // tiers. Standardized public project guidance lands first, personal
    // memory layers on top — same end-of-prompt position so the always-on
    // rules above still anchor first.
    if (on(S::AgentsMd)) oss << agents_md_block(kAgentsMdIntro, in.agents_md);
    // Append CLAUDE.md tiers (User + Project + Local) when present.
    // Lives at the END of the prompt so the always-on rules above
    // anchor first; user-authored memory then layers on top.
    oss << memory_block(in, on(S::ClaudeMd), on(S::LearnedMemory), c.reach);
    // On-demand skills catalog (names + descriptions only). The full
    // bodies load lazily via the `skill` tool — progressive disclosure
    // keeps the per-request cost to one cheap line per skill.
    if (on(S::Skills) && pf::sends_dynamic(S::Skills, c.reach)) oss << in.skills;
    return oss.str();
}

// ---------------------------------------------------------------------------
// Per-provider overlay seam.
//
// The base prompt above is the single source of truth for every provider. When
// a specific model needs a divergent nudge (a "pedantic" model that mishandles
// a construct, a provider whose tool-call dialect wants an extra reminder), add
// its delta here keyed by canonical provider id — do NOT fork the whole base.
// The delta is APPENDED after the base, so it always wins on any conflicting
// instruction (last-writer semantics in a system prompt). Everything stays
// baked into the binary: no file is read from disk, so there is no
// prompt-injection surface.
//
// To add one, return a non-empty block for the id, e.g.:
//
//   if (provider_id == "openai")
//       return "<provider-notes>\n  - Emit tool arguments as a single JSON "
//              "object; never wrap them in a markdown code fence.\n"
//              "</provider-notes>\n";
//
// Keep overlays SMALL and additive. If you find yourself rewriting whole
// sections per provider, that's the signal to promote this to a templated
// base rather than growing the deltas.
// ---------------------------------------------------------------------------
std::string prompt_overlay(std::string_view provider_id) {
    (void)provider_id;
    // No provider currently diverges from the shared base. New overlays plug
    // in here; the seam + composition are already wired so adding one is a
    // one-line change with no call-site churn.
    return {};
}

std::string with_overlay(std::string base, std::string_view provider_id) {
    const std::string overlay = prompt_overlay(provider_id);
    if (overlay.empty()) return base;
    if (!base.empty() && base.back() != '\n') base.push_back('\n');
    base.push_back('\n');
    return base + overlay;
}

// SOTA orchestrator-workers directive (Anthropic, "How we built our multi-agent
// research system"). Encodes the rules for the documented failure modes:
// over-delegation, blind synthesis, dependent work run in parallel, and losing
// the economic rationale (a cheap worker's context absorbs mechanical breadth).
//
// Byte-identical on every turn: it rides the system prompt, which is the head
// of the cached prefix, so anything per-turn here would miss the cache for the
// whole conversation each time the classified tier moved. The per-turn part
// is smart_mode_turn_note, carried on the turn's own user message.
std::string smart_mode_block() {
    return std::string{
        "\n\n<smart-mode>\n"
        "You are the STRATEGIC lead of a role-routed team. Your context "
        "is the expensive resource: spend it on the high-value thinking "
        "\u2014 architecture, decisions, decomposition, review, synthesis \u2014 and "
        "push bounded, well-specified MECHANICAL work (broad reading, "
        "repro runs, mechanical edits) to cheaper workers via the `task` "
        "tool so their context, not yours, absorbs the bulk.\n"
        "DELEGATE ONLY WHEN IT PAYS. A `task` costs a full worker "
        "round-trip; if you could finish the step yourself in one or two "
        "tool calls, just do it. Delegate breadth (many files, parallel "
        "threads) and depth you'd rather not spend your own context on \u2014 "
        "never a single quick lookup.\n"
        "BRIEF EACH WORKER COMPLETELY: the objective, the exact output "
        "format you need back, which tools/paths are in scope, and clear "
        "boundaries (what NOT to touch). Pass a crisp brief \u2014 objective + "
        "constraints + relevant file:line refs \u2014 NOT your reasoning "
        "transcript. A vague brief makes workers duplicate effort or miss "
        "the point; that wasted work is on you.\n"
        "SEQUENCE vs PARALLEL: run genuinely INDEPENDENT work in parallel "
        "(launch the tasks together). When one step needs another's "
        "output (explore \u2192 then edit what you found), sequence them \u2014 "
        "don't guess at inputs you haven't gathered.\n"
        "OWN THE ANSWER: a worker's report is evidence, not truth. Verify "
        "claims that matter (spot-check a cited file:line, re-run a test) "
        "before you build on them. The final answer is YOURS \u2014 never "
        "relay a worker report verbatim as your conclusion.\n"
        "Routing: reading / searching / mapping \u2192 "
        "task(agent_type:\"explorer\"); edits + build \u2192 "
        "task(agent_type:\"coder\"); repro / diagnose \u2192 "
        "task(agent_type:\"tester\"); critical review \u2192 "
        "task(agent_type:\"reviewer\"). Start wide, then narrow.\n"
        "By default, delegate the clearly-separable mechanical sub-tasks and "
        "keep every decision and the synthesis yourself. A <turn-size> note "
        "at the end of a user message sizes THAT turn and overrides this "
        "default for it.\n</smart-mode>"};
}

std::string smart_mode_turn_note(smart::Complexity cx) {
    const char* size =
        cx == smart::Complexity::Trivial ? "This turn is trivial \u2014 answer directly. Do NOT spawn any subagent; the delegation overhead exceeds the work."
      : cx == smart::Complexity::Simple  ? "This turn is simple \u2014 do it yourself, or use at most ONE explorer if you must read widely first. Spawning workers for a one-step task loses time and money."
      : cx == smart::Complexity::Complex ? "This turn is complex \u2014 plan the decomposition first, then run SEVERAL workers in parallel for the INDEPENDENT sub-tasks (aim 3+), and synthesise their reports into one verified answer."
      : nullptr;
    if (!size) return {};
    return std::string{"\n\n<turn-size>"} + size + "</turn-size>";
}

const mentions::Marked* parsed_block(Section s) {
    const auto& m = parsed().sections[std::to_underlying(s)];
    return m ? &*m : nullptr;
}

std::optional<std::string> fixed_text(Section s, const Reach& on) {
    const auto* m = parsed_block(s);
    if (!m) return std::nullopt;
    return fixed_text(s, *m, on);
}

std::string section_note(Section s, const Reach& on) {
    if (!sends_dynamic(s, on)) return "`skill` or `read` off: not sent";
    if (about_tools(s) && !on.any) return "no tools: not sent";
    const auto* m = parsed_block(s);
    return m ? fixed_note(*m, on) : std::string{};
}

bool sends_smart_mode(const prefill::Config& c, bool orchestrating) noexcept {
    return orchestrating && c.sections.has(prefill::Section::SmartMode)
        && c.tools.enabled("task");
}

bool sends_smart_mode(const prefill::Config& c, bool orchestrating,
                      const prefill::Reach& reach) noexcept {
    return sends_smart_mode(c, orchestrating) && reach.has("task");
}

} // namespace agentty::prefill
