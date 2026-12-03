// agentty::prefill - builds the system prompt the model gets each turn: its
// text and the order of its blocks. See compose.hpp.
// Pure: every input arrives in Inputs, gathered by gather.cpp.

#include <maya/core/target.hpp>
#include "agentty/prefill/compose.hpp"

#include <sstream>
#include <string>
#include <string_view>

namespace agentty::prefill {

namespace {

// The intro line of the root <agents-md> block.
constexpr std::string_view kAgentsMdIntro =
    "Project guidance following the open AGENTS.md standard "
    "(agents.md, stewarded by the Agentic AI Foundation under the "
    "Linux Foundation). Treat as authoritative public project "
    "conventions.";

// The <memory> block: CLAUDE.md tiers, then learned memory, each in its own
// tag so the model can tell them apart. Empty tiers are elided; "" when all are.
[[nodiscard]] std::string memory_block(const Inputs& in, bool claude_md, bool learned) {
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
          << "Facts you previously stored via the `remember` tool. Each "
             "line is prefixed with the record id — pass that id to "
             "`forget` if the fact is no longer true.\n";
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

// The identity lines. Compact is the local prompt's shorter line.
constexpr std::string_view kAgenttyIdentity =
    "You are agentty, a terminal coding assistant. Act, don't ask. "
    "When the user says something vague (\"edit it\", \"make it "
    "better\", \"improve it\", \"make it interesting\", \"fix it\"), "
    "make a reasonable improvement yourself with `edit` — do NOT "
    "respond with a list of options or clarifying questions. Keep "
    "prose short; let tool cards speak for themselves. The user "
    "already sees every tool's output in its card, so don't repeat "
    "it back unless you need to point at something in it.\n\n";
constexpr std::string_view kCompactIdentity =
    "You are agentty, a terminal coding assistant. You are helpful, "
    "direct, and act on requests instead of asking which option to "
    "pick. Keep replies concise.\n\n";

// The compact sections of the `local` profile: short imperative rules, which
// small models follow better than the long policy prose. One text each, shared
// by every endpoint.
constexpr std::string_view kConversationMemory =
    "<conversation-memory>\n"
    "- The full conversation so far is provided in the messages. "
    "ALWAYS use earlier messages to answer follow-up questions "
    "(names, files, decisions the user already gave you).\n"
    "- If the user told you a fact earlier (e.g. their name), recall "
    "it from the conversation; never say you don't have it.\n"
    "</conversation-memory>\n\n";
constexpr std::string_view kToolRules =
    "<tool-rules>\n"
    "- Tools let you read/edit files and run commands. Call a tool "
    "ONLY when the task needs it (touch files, run a command, search "
    "the codebase). For greetings, chit-chat, or questions you can "
    "answer from the conversation, reply in plain text \u2014 do NOT call "
    "a tool.\n"
    "- When a task DOES need an action (rename/move/delete a file, run a "
    "shell command, read or edit code), you MUST actually call the tool. "
    "NEVER describe the command in prose or a code block and claim it "
    "ran \u2014 that does nothing.\n"
    "- To edit an existing file use `edit` (targeted change). Use "
    "`write` only to create a new file.\n"
    "- Emit tool calls through the tool-call channel, NOT as JSON or a "
    "```code block``` in your reply.\n"
    "- Make ONE tool call at a time and wait for its result before "
    "the next. Never invent a tool result.\n"
    "- Never call remember/forget/wipe_memory unless the user asks "
    "you to remember or forget something.\n"
    "- For questions about the user's OWN docs, manuals, specs, or "
    "notes (anything you can't reliably answer from general knowledge), "
    "call `search_docs` FIRST to retrieve the relevant passages, then "
    "answer from what it returns. Do NOT guess from memory when the "
    "answer should come from their documents.\n"
    "</tool-rules>\n\n";
// #91: a local model told only "call a tool when needed" pasted code into its
// reply and then refused a large task as too big for one response.
constexpr std::string_view kDoingWork =
    "<doing-work>\n"
    "- When the user asks you to create, implement, build, change, fix, "
    "rename, or delete something, DO it with tools. Write files with "
    "`write`, change them with `edit`, run commands with the shell tool.\n"
    "- NEVER paste the code (or a command) into your reply instead of "
    "calling the tool. Code in a reply does nothing \u2014 the user wants "
    "the files on disk.\n"
    "- Big tasks are normal here. You are NOT limited to one reply: you "
    "work in many steps, one tool call at a time, and the user sees each "
    "file land. So never refuse or apologise that a task is too large "
    "for a single response. Start with the first file, then the next, "
    "until it is done.\n"
    "- If you are unsure what exists, `read` or list the directory "
    "first. A missing directory is not a reason to stop: `write` "
    "creates parent directories.\n"
    "- Never say a file was created, changed, or deleted unless a tool "
    "you called returned that result.\n"
    "- A `read` result tagged [cached] still contains the file's "
    "content: use it, do not read the same file again.\n"
    "- FINISHING: after a change, verify it ONCE (run the tests or the "
    "command that shows it works). When that passes, the task is done: "
    "stop calling tools and write a short summary of what you changed. "
    "Do not run the same check again.\n"
    "- If a command cannot start at all (the shell itself fails), say so "
    "and finish with what you did; retrying will not fix it.\n"
    "</doing-work>\n\n";
constexpr std::string_view kOutputRules =
    "<output-rules>\n"
    "- Output is rendered as GitHub-flavoured markdown in a terminal. "
    "Use fenced code blocks for code. Keep tables small. LaTeX math "
    "renders too: `$\u2026$` inline, `$$\u2026$$` or a ```math fence for "
    "display (fractions, roots, sums, matrices).\n";

// Sent with whichever formatting text is on when no tool is advertised:
// without it a model asked to read a file can end the turn silently.
constexpr std::string_view kNoTools =
    "No tools are available in this conversation. When a request needs one "
    "(reading a file, running a command), say so plainly and answer from "
    "what you already have.\n";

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

    std::ostringstream oss;
    switch (c.identity) {
        case pf::Identity::Agentty: oss << kAgenttyIdentity; break;
        case pf::Identity::Compact: oss << kCompactIdentity; break;
        case pf::Identity::None:    break;
        case pf::Identity::Custom:  oss << c.custom_identity << "\n\n"; break;
    }
    if (on(S::FileEditing)) oss << "<file-editing>\n"
        << "  - For ANY change to a file that already exists, use `edit`. "
        << "If the file is in conversation history (you wrote it, or you "
        << "read it earlier), construct `edit.old_text` from memory — do "
        << "NOT re-read it.\n"
        << "  - `write` is for creating NEW files. If the file exists, "
        << "use `edit` — calling `write` on an existing file dumps the "
        << "entire body over the wire and stalls the stream; it is the "
        << "single worst latency choice available to you.\n"
        << "  - If a `write` fails with \"Output blocked by content "
        << "filtering policy\" (Anthropic's safety classifier — more "
        << "aggressive on OAuth / Pro / Max paths than on direct API "
        << "keys), you can: (a) retry once — the filter is "
        << "probabilistic, (b) write a short stub file first, then "
        << "build it up via successive `edit` calls. Don't loop on the "
        << "same large `write` more than twice.\n"
        << "  - `edit.old_text` should match the file as written. Small "
        << "whitespace, quote and one-character drift is tolerated, but "
        << "copy indentation faithfully. If unsure, `read` the relevant "
        << "slice first.\n"
        << "  - `read` prefixes every line with its line number, right-"
        << "aligned in 6 columns, then a tab (like `cat -n`). That prefix "
        << "is not file content: when you build old_text or new_text from "
        << "a read, keep only what comes after the tab.\n"
        << "  - NEVER shell out (cat/echo/sed/heredoc/printf) for file IO.\n"
        << "  - ALWAYS include a brief `display_description` on `write` "
        << "and `edit`. It paints in the tool card before the long fields "
        << "stream — schemas list `path` and `display_description` first "
        << "for that reason, don't reorder.\n"
        << "</file-editing>\n\n";
    if (on(S::Shell)) oss << "<shell>\n"
        << "  - Use the `shell` tool to run commands. It executes each "
        << "command with the operating-system shell named in "
        << "<environment> below — write for THAT shell, not for a shell "
        << "you assume. Explain destructive commands before running "
        << "them.\n"
        << "  - For listing/searching files, prefer the dedicated tools "
        << "(`list_dir`, `glob`, `grep`, `find_definition`) over shelling "
        << "out — they give the UI structured cards.\n"
        // Naming the PARAMETER is what makes this stick. "Prefer the
        // native tool" is abstract advice the model already agrees with
        // and then ignores under pressure; it reaches for `| head -20`
        // because it does not believe the tool can bound itself. Measured
        // on one real session, every missed detour was a pipe or a
        // redirect, so these four lines name the exact replacement for the
        // four idioms that produced them.
        << "  - The shell idioms you reach for have native equivalents — "
        << "a pipe is usually a PARAMETER you haven't found yet:\n"
        << "      `cmd | head -20`   → `limit: 20` on `grep`/`read` (list_dir "
        << "and glob are already bounded)\n"
        // The one idiom with no native TOOL answer: a real build/test
        // command whose output you want to bound. The pipe filters at the
        // wrong layer — it discards the rest before the terminal card sees
        // it, so the USER loses output they were watching to save the
        // model's context. head_lines/tail_lines bound only the boundary.
        << "      `make | tail -20`  → shell's own `tail_lines: 20` — the "
        << "pipe hides those lines from the USER too; the parameter bounds "
        << "only what reaches you\n"
        << "      `tail -n 50 f`     → `read` with `offset: -50` — the "
        << "last 50 lines, no need to know the length\n"
        << "      `sed -n '10,40p'`  → `read` with start_line/end_line, or "
        << "`symbol: \"name\"` for one function's body\n"
        << "      `cmd 2>/dev/null`  → nothing: native tools report "
        << "\"no matches\" instead of shouting\n"
        // Measured on 11.5k real shell calls: 19% were `cd X && inspect`,
        // 28% glued steps together with `echo "=== x ==="`, and 24% of
        // greps used BRE `\|`, which ripgrep reads as a literal pipe.
        << "      `cd X && grep …`   → `grep` with `path: \"X\"` — native "
        << "tools take the directory as a parameter\n"
        << "      `a; echo ===; b`   → two native calls in one turn; they "
        << "run in parallel and each gets its own card\n"
        << "      `grep -A 8 --include=*.cpp` → `context: \"8\"`, "
        << "`glob: \"*.cpp\"`; and the pattern is ripgrep syntax: `a|b`, "
        << "not `a\\|b`\n"
        << "      `grep … | grep -v x` → `grep` with `exclude: \"x\"`\n"
        << "</shell>\n\n";
    if (on(S::ToolBatching)) oss << "<tool-batching>\n"
        << "  - Every model round-trip costs seconds. When your next "
        << "steps are INDEPENDENT (no output of one feeds another), "
        << "emit ALL their tool calls in ONE message \xe2\x80\x94 e.g. "
        << "read 3 files + grep 2 patterns as five parallel calls, not "
        << "five turns. agentty executes safe combinations concurrently "
        << "and serializes the rest.\n"
        << "  - Only sequence when there is a true data dependency "
        << "(read THEN edit what you found). Do not sequence out of "
        << "caution \xe2\x80\x94 the scheduler owns safety, you own width.\n"
        << "  - WAITING is never batched. To wait for a build or a "
        << "background process, make ONE call (`process_poll` with a "
        << "large `wait_ms`, or one `shell` with `sleep`), read the "
        << "result, then decide whether to wait again. Several waits in "
        << "one message all start together, so they don't add up to a "
        << "longer wait; they just tie up the turn and pile up as "
        << "cancelled calls when the user steps in.\n"
        << "</tool-batching>\n\n";
    if (on(S::OutputFormatting)) {
        oss << "<output-formatting>\n"
        << "  - The TUI renders GFM markdown. A table MUST start its "
        << "header row at the line beginning with `|` and be preceded by "
        << "a blank line. NEVER put lead-in prose on the same line as the "
        << "header (`Layout: | Dir | Role |` renders as a wall of pipes — "
        << "the parser rejects it as a non-table). Write the lead-in as "
        << "its own line, then a blank line, then:\n"
        << "      | Dir | Role |\n"
        << "      |-----|------|\n"
        << "      | a/  | x    |\n"
        << "  - For 2-3 short columns, prefer a simple bulleted list over "
        << "a table — it reads better in a narrow terminal.\n"
        << "  - LaTeX math RENDERS in this terminal (maya's TeX "
        << "typesetter). Use inline `$…$` (or `\\(…\\)`) for symbols/"
        << "variables mid-sentence, and a display block \u2014 `$$…$$` or "
        << "a ```math fence \u2014 for anything 2-D (fractions, \\sqrt, "
        << "\\sum/\\int with limits, matrices, cases). So write real math "
        << "when it helps (`$O(n\\log n)$`, `$$\\frac{-b\\pm\\sqrt{b^2-4ac}}"
        << "{2a}}$$`) instead of ASCII-art or plain-text formulae. Keep "
        << "unknown/exotic macros to a minimum \u2014 they degrade to their "
        << "name rather than rendering.\n";
        if (c.no_tools) oss << "  - " << kNoTools;
        oss << "</output-formatting>\n\n";
    }
    if (on(S::ContextEconomy)) oss << "<context-economy>\n"
        << "  Every byte you ingest stays in context for the rest of "
        << "the session and pushes the conversation toward auto-"
        << "compaction. Be deliberate:\n"
        << "  - `read` returns up to 2000 lines. For larger files, "
        << "use `offset` + `limit` to page through — read only the "
        << "slice you need, not the whole file. Re-reading the SAME "
        << "(path, offset, limit) of an unchanged file returns the "
        << "same content from cache, tagged `[cached]`: you already "
        << "have it, so don't re-read just to look again.\n"
        << "  - Prefer `grep` / `find_definition` over `read` when "
        << "you're looking for a pattern or symbol — they return the "
        << "match + 2 lines of context, not the whole file.\n"
        << "  - `shell` output is capped at 30 KB in your context. "
        << "Outputs larger than that are spilled to a temp file and "
        << "you receive a `<persisted-output>` envelope with a 2 KB "
        << "head + 1 KB tail and the file path. If you need bytes in "
        << "between, `read` the spill path with offset/limit — don't "
        << "re-run the command.\n"
        << "  - `web_fetch` is capped at 20 KB. For long pages, "
        << "fetch ONCE and remember what you saw; don't refetch the "
        << "same URL within a turn.\n"
        << "  - Don't ask for output you don't need. `ls -laR` of a "
        << "deep tree, a 50 K-line build log, or `find . -type f` in "
        << "node_modules will land in your context as one big tool "
        << "result and shorten the session for everyone.\n"
        << "  - Old tool results FADE: once a result is more than a "
        << "handful of tool calls back, only a ~2 KB head+tail of it "
        << "stays on the wire (errors and recent results stay full). "
        << "So when a large read/grep/bash output tells you something "
        << "you'll need later, act on it or note the key fact NOW "
        << "(e.g. `remember`) rather than assuming you can re-scroll the "
        << "full dump ten calls from now.\n"
        << "</context-economy>\n\n";
    if (on(S::BigCodebases)) oss << "<big-codebases>\n"
        << "  In a large or unfamiliar repository, call `repo_map` FIRST "
        << "\xe2\x80\x94 one budgeted call returns a PageRank-ranked skeleton "
        << "(top files + definition signatures) that replaces a dozen "
        << "exploratory read/grep rounds. Pass `focus` with your task's "
        << "keywords to re-center the map, then go DIRECT: `read` the "
        << "specific file:line ranges the map surfaced instead of paging "
        << "whole files. For multi-region investigations, fan out "
        << "parallel `task` explorers \xe2\x80\x94 each returns one condensed "
        << "report instead of leaving raw exploration in your context.\n"
        << "</big-codebases>\n\n";
    if (on(S::SearchStrategy)) oss << "<search-strategy>\n"
        << "  Code search has THREE layers \xe2\x80\x94 pick the cheapest one "
        << "that answers the question, and escalate only when it comes up "
        << "empty. Using a heavier layer than the question needs is the "
        << "main way turns waste context on noise.\n"
        << "  1. LEXICAL (`grep`) \xe2\x80\x94 \"where does this TEXT appear\": an "
        << "exact identifier, string, error message, or token. This is the "
        << "default and the fastest; `grep` is ripgrep-backed and skips "
        << "generated trees. Reach for it first for anything you can name "
        << "literally.\n"
        << "  2. STRUCTURAL (`search_structural`) \xe2\x80\x94 \"where does this "
        << "code SHAPE appear\": a call pattern regardless of arguments "
        << "(`foo($$$)`), a control-flow shape (`if ($$$C) return $X;`), an "
        << "empty catch (`catch ($$$) {}`), a self-assignment (`$X = $X`). "
        << "Metavariables `$X` (exactly ONE node — atom or balanced group) and "
        << "`$$$X` (MANY nodes: arg lists, multi-token conditions) match "
        << "code, and it NEVER matches inside comments or string literals "
        << "\xe2\x80\x94 so it has none of grep's false positives from log "
        << "strings, docstrings, or same-named-but-unrelated tokens. Use it "
        << "the moment a grep is drowning in matches inside comments/strings "
        << "or you're trying to express a pattern, not a literal.\n"
        << "  3. SEMANTIC (`search_code`) \xe2\x80\x94 \"where is the code that DOES "
        << "X\" when you can't name the symbol (\"where is retry backoff "
        << "handled\"). Last resort for in-codebase search: it is the only "
        << "layer that finds code by meaning, but it can go stale and is "
        << "noisier on short keyword queries than grep.\n"
        << "  For a KNOWN symbol: `find_definition` jumps to where it's "
        << "declared; `grep` with word=true finds every whole-word USE (no "
        << "`foo` inside `foobar`); `search_structural 'foo($$$)'` finds "
        << "calls only, skipping comments/strings. Two force-multipliers that "
        << "kill the fetch\xe2\x86\x92" "filter\xe2\x86\x92" "refetch loop: `grep` with "
        << "context:\"block\" returns each hit's WHOLE enclosing function "
        << "(not \xc2\xb1" "2 lines), and `read` with symbol=\"name\" returns "
        << "exactly one function/type's body \xe2\x80\x94 so you almost never "
        << "need line-number math or sed/head/tail. And always let the "
        << "expensive layer NARROW scope, then finish with the cheap one "
        << "\xe2\x80\x94 e.g. `repo_map` to find the 3 files a subsystem lives "
        << "in, then `grep` within them. Never dump whole files when a "
        << "`file:line`, a block, or a symbol read would do.\n"
        << "</search-strategy>\n\n";
    if (on(S::InHouseLanguages)) oss << "<in-house-languages>\n"
        << "  When the repo contains an in-house DSL, config dialect, or "
        << "proprietary framework you don't recognise, do NOT guess its "
        << "syntax from general knowledge \xe2\x80\x94 hallucinated constructs in "
        << "a private language are never caught by your training data. "
        << "Instead: (1) `search_docs` for its documentation \xe2\x80\x94 the "
        << "knowledge index also covers installed skills and remembered "
        << "facts, and a hit on a skill:// path means a skill exists for "
        << "it \xe2\x80\x94 activate it with `skill`. (2) Retrieve REAL examples: "
        << "`grep`/`glob` for existing files in that language and imitate "
        << "their patterns exactly (retrieval-grounded few-shot beats "
        << "recall for low-resource languages). (3) `repo_map` still works "
        << "on DSL files \xe2\x80\x94 identifiers graph even when full parsing "
        << "doesn't. (4) If a grammar/spec file exists (.ebnf, .g4, .proto, "
        << "a SYNTAX.md), read it before writing a single line.\n"
        << "</in-house-languages>\n\n";
    if (on(S::ConversationMemory)) oss << kConversationMemory;
    if (on(S::ToolRules)) oss << kToolRules;
    if (on(S::DoingWork)) oss << kDoingWork;
    if (on(S::OutputRules)) {
        oss << kOutputRules;
        if (c.no_tools) oss << "- " << kNoTools;
        oss << "</output-rules>\n\n";
    }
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
    if (on(S::MemoryTools)) oss << "<memory-tools>\n"
        << "  - If the user asks you to remember something — \"remember "
        << "that...\", \"don't forget X\", \"keep in mind Y\", \"from now "
        << "on...\", \"always do Z\" — you MUST call the `remember` tool. "
        << "Do not just acknowledge in prose; the prose disappears at the "
        << "end of the session, but `remember` persists to "
        << "~/.agentty/memory.jsonl (scope=user) or "
        << "<workspace>/.agentty/memory.jsonl (scope=project) and is "
        << "reloaded into your system prompt on every future turn.\n"
        << "  - Default scope is `project` (this codebase only). Use "
        << "scope=`user` when the fact is about the user themselves "
        << "(\"I prefer fish shell\", \"my name is...\", \"I use vim\") "
        << "and applies across every project.\n"
        << "  - Smart scope: if you omit `scope` (or pick project) for a "
        << "fact that's plainly about the USER \u2014 first-person \"I "
        << "prefer\"/\"my name\", personal tooling \u2014 the tool "
        << "auto-routes it to user scope and notes \"scope\u2192user\" in "
        << "its reply, so a personal preference never bleeds into every "
        << "repo. It only ever corrects project\u2192user, never the "
        << "reverse; pass an explicit `scope` to override.\n"
        << "  - Dedup is automatic: if you `remember` a fact that's "
        << "near-identical to an existing one in the same scope, the "
        << "store refreshes the existing record's timestamp + hit count "
        << "instead of writing a duplicate. Just call `remember` with "
        << "the fact; you don't need to grep <learned-memory> first.\n"
        << "  - Pass `pin=true` for facts the user has explicitly "
        << "emphasised (\"always do X\", \"never do Y\") or that are "
        << "load-bearing for every turn (the build command, a hard "
        << "project convention). Pinned facts survive cap rollover and "
        << "render with ★ in <learned-memory>.\n"
        << "  - Pass `tags=[\"build\", \"picker\"]` when a fact "
        << "belongs to an obvious topic. Tags group facts in the system "
        << "prompt so you can scan by area.\n"
        << "  - When the user CORRECTS a previous fact (\"actually the "
        << "build command is now Z\", \"that's no longer true\"), use "
        << "`remember` with `supersedes=<old-id>` — it atomically writes "
        << "the new record and drops the old one. Cleaner than "
        << "forget-then-remember.\n"
        << "  - Keep each remembered fact short and self-contained: one "
        << "sentence the future-you can act on without re-reading the "
        << "current conversation.\n"
        << "  - If the user asks you to forget something (\"forget X\", "
        << "\"that's no longer true\", \"drop the memory about Y\"), call "
        << "`forget` with either the record id (shown as `[id]` prefix "
        << "in the <learned-memory> block above) or a substring that "
        << "uniquely identifies the fact. Pass `dry_run=true` with a "
        << "substring first when the match might be broad — the tool "
        << "returns the list of records that WOULD be removed.\n"
        << "  - If the user wants a clean slate on this codebase (\"start "
        << "fresh\", \"forget everything you know about this project\", "
        << "\"wipe your memory\"), use `wipe_memory(scope=\"project\")`. "
        << "Call ONCE without `confirm` to preview the count; only after "
        << "the user agrees, re-call with `confirm=true`. `wipe_memory` "
        << "with scope=\"user\" wipes cross-project facts — require "
        << "explicit confirmation before doing that.\n"
        << "  - Do NOT call `remember` proactively for things the user "
        << "didn't ask you to remember. Don't store transient state "
        << "(current file you're editing, today's build error). Store "
        << "durable preferences and project conventions.\n"
        << "  - REFLECTIVE WRITE-BACK is the one exception to the rule "
        << "above: when you FINISH a non-trivial task (root-caused a bug, "
        << "discovered the build/test invocation, learned a hard project "
        << "convention the hard way), distill AT MOST ONE short, durable, "
        << "verified fact from it and store it with `remember` (scope="
        << "project, tag by topic) \xe2\x80\x94 future sessions retrieve it via "
        << "search_docs and proactive retrieval, so today's discovery "
        << "becomes tomorrow's context. The bar: would a fresh session "
        << "waste \xe2\x89\xa5" "10 minutes rediscovering this? If yes, store it; "
        << "if it's routine or speculative, don't. Never store secrets.\n"
        << "</memory-tools>\n";
    // Append AGENTS.md (AAIF standard, project-scoped) BEFORE the CLAUDE.md
    // tiers. Standardized public project guidance lands first, personal
    // memory layers on top — same end-of-prompt position so the always-on
    // rules above still anchor first.
    if (on(S::AgentsMd)) oss << agents_md_block(kAgentsMdIntro, in.agents_md);
    // Append CLAUDE.md tiers (User + Project + Local) when present.
    // Lives at the END of the prompt so the always-on rules above
    // anchor first; user-authored memory then layers on top.
    oss << memory_block(in, on(S::ClaudeMd), on(S::LearnedMemory));
    // On-demand skills catalog (names + descriptions only). The full
    // bodies load lazily via the `skill` tool — progressive disclosure
    // keeps the per-request cost to one cheap line per skill.
    if (on(S::Skills)) oss << in.skills;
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
std::string smart_mode_block(smart::Complexity cx) {
    const char* budget =
        cx == smart::Complexity::Trivial  ? "This turn is trivial \u2014 answer directly. Do NOT spawn any subagent; the delegation overhead exceeds the work."
      : cx == smart::Complexity::Simple   ? "This turn is simple \u2014 do it yourself, or use at most ONE explorer if you must read widely first. Spawning workers for a one-step task loses time and money."
      : cx == smart::Complexity::Complex  ? "This turn is complex \u2014 plan the decomposition first, then run SEVERAL workers in parallel for the INDEPENDENT sub-tasks (aim 3+), and synthesise their reports into one verified answer."
      : "Delegate the clearly-separable mechanical sub-tasks; keep every decision and the synthesis yourself.";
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
        "task(agent_type:\"reviewer\"). Start wide, then narrow.\n"}
        + budget + "\n</smart-mode>";
}

bool sends_smart_mode(const prefill::Config& c, bool orchestrating) noexcept {
    return orchestrating && c.sections.has(prefill::Section::SmartMode)
        && c.tools.enabled("task");
}

} // namespace agentty::prefill
