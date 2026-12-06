// tool_gallery — every tool card, rendered through the REAL view, from REAL
// recorded tool calls.
//
// WHAT THIS IS
// ============
// A fixture, not a test. It replays a corpus of actual tool calls lifted from
// recorded threads, builds a real Model per case, and renders each through
// conversation_config -> maya::Conversation. What it prints is what a user
// sees, in colour, at a real width.
//
// WHY A CORPUS AND NOT HAND-WRITTEN CASES
// =======================================
// The first version of this file invented its fixtures, and invented
// fixtures are POLITE: a 6-line read, a 2-hit grep, a tidy diff. Real tool
// output is not. In 60 recorded threads the actual shape is:
//
//     bash      20077 calls   191 failed   up to  30 KB of output
//     edit      10045 calls   408 failed   up to  23 KB
//     read       7775 calls   144 failed   up to  80 KB
//     grep       3035 calls    40 failed   up to  29 KB
//
// A card design that looks good on a 6-line read and falls apart on an 80 KB
// one is not a design. So the corpus keeps, per tool, the TYPICAL call (the
// median by output size -- what a user stares at all day), a LARGE one (93rd
// percentile), and a FAILURE where the tool has any.
//
// The corpus is scrubbed: home paths, emails and unrelated project names are
// rewritten, because it came from real sessions.
//
// Run:  ./build/tool_gallery                 # every case
//       ./build/tool_gallery read grep       # tools matching these
//       ./build/tool_gallery --kind failed   # only the failures
//       ./build/tool_gallery --running bash  # as in-flight cards
//       ./build/tool_gallery --ask bash      # with the permission prompt
//       ./build/tool_gallery --chrome        # status bar + composer
//       ./build/tool_gallery --list          # what is in the corpus
//       COLS=120 ./build/tool_gallery        # at another width

#include "agentty/runtime/model.hpp"
#include "agentty/runtime/view/thread/conversation.hpp"
#include "agentty/runtime/view/status_bar/status_bar.hpp"
#include "agentty/runtime/view/composer.hpp"
#include "agentty/runtime/view/thread/welcome_screen.hpp"
#include "agentty/runtime/view/panels.hpp"
#include "agentty/runtime/view/view.hpp"
#include "agentty/runtime/login.hpp"
#include "agentty/runtime/panel/settings/categories.hpp"
#include "agentty/runtime/app/update.hpp"
#include "agentty/runtime/app/update/internal.hpp"   // collect_viewer_entries
#include "agentty/runtime/panel/tool_output.hpp"
#include "agentty/runtime/view/diff_review.hpp"
#include "agentty/diff/diff.hpp"
#include "agentty/runtime/fused_models.hpp"
#include "agentty/domain/ui_theme.hpp"
#include "agentty/domain/question.hpp"   // --question
#include "agentty/runtime/view/thread/turn/question.hpp"

#include <maya/widget/agentty/look.hpp>
#include <maya/widget/agentty/activity_indicator.hpp>
#include <format>
#include <maya/runtime.hpp>
#include <maya/core/target.hpp>
#if MAYA_OS_LINUX
#include "agentty/tool/util/sandbox_claybin.hpp"   // pin_host_for_preview
#endif
#include <maya/core/anim_clock.hpp>
#include <maya/render/canvas.hpp>
#include <maya/render/renderer.hpp>
#include <maya/style/theme.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

using namespace agentty;
using json = nlohmann::json;

// --running: render every card as an in-flight tool (shimmer, spinner).
static bool g_running = false;
// --ask: render each case waiting on a permission prompt.
static bool g_ask = false;

namespace {

struct Case {
    std::string tool;     // "read", "bash", …
    std::string kind;     // "typical" | "large" | "failed"
    json        args;
    std::string output;
    bool        failed = false;
};

std::vector<Case> load_corpus(const std::string& path) {
    std::ifstream f(path);
    if (!f) {
        std::fprintf(stderr,
            "tool_gallery: cannot open %s\n"
            "  The corpus ships at tests/fixtures/tool_corpus.json; pass a\n"
            "  different one as $TOOL_CORPUS.\n", path.c_str());
        return {};
    }
    json j;
    try { f >> j; } catch (const std::exception& e) {
        std::fprintf(stderr, "tool_gallery: %s is not valid JSON: %s\n",
                     path.c_str(), e.what());
        return {};
    }
    std::vector<Case> out;
    for (const auto& r : j) {
        Case c;
        c.tool   = r.value("tool", "?");
        c.kind   = r.value("kind", "typical");
        c.args   = r.contains("args") ? r["args"] : json::object();
        c.output = r.value("output", "");
        c.failed = r.value("status", "") == "failed";
        out.push_back(std::move(c));
    }
    return out;
}

std::chrono::steady_clock::time_point now_tp() {
    return std::chrono::steady_clock::now();
}

ToolUse make_tool(const Case& c) {
    ToolUse t;
    t.id   = ToolCallId{"call_" + c.tool + "_" + c.kind};
    t.name = ToolName{c.tool};
    t.args = c.args;
    const auto started  = now_tp();
    const auto finished = started + std::chrono::milliseconds{
        // Plausible durations: a read is fast, a task is not. Only affects
        // the footer's timing chip, but a 2 ms `task` would read as fake.
        c.tool == "task" ? 42000 : c.tool == "test" ? 9100 :
        c.tool == "bash" ? 1400  : 180};
    if (g_running) {
        ToolUse::Running r;
        r.started_at = started;
        // The recorded output stands in for live progress, so a running card
        // has a body to show (as bash and task do mid-run).
        r.progress_text = c.output;
        t.status = std::move(r);
    }
    else if (c.failed) t.status = ToolUse::Failed{started, finished, c.output};
    else               t.status = ToolUse::Done{started, finished, c.output};
    return t;
}

// Serialize a rendered Canvas to real ANSI.
//
// A tool card's information lives in its COLOUR -- the status glyph's hue,
// the dim chrome, the red of a failure, syntax spans. An earlier version of
// this fixture folded every cell to a bare char and printed a monochrome
// wall while believing it had colour, which hid the exact thing being
// judged.
//
// Each cell carries a style id into the pool; Style::to_sgr() resolves it
// against the live theme. A new SGR is emitted only when the id CHANGES, so
// the output has the same shape maya's own writer produces.
void emit_canvas(const maya::Canvas& canvas, const maya::StylePool& pool,
                 int cols) {
    std::string out;
    for (int y = 0; y <= canvas.max_content_row(); ++y) {
        int last = -1;
        for (int x = 0; x < cols; ++x) {
            const auto c = canvas.get(x, y);
            if (c.character != 0 && c.character != U' ') last = x;
        }
        std::uint16_t cur = 0xFFFF;
        for (int x = 0; x <= last; ++x) {
            const auto cell = canvas.get(x, y);
            if (cell.width == 2) continue;          // wide char's second half
            if (cell.style_id != cur) {
                cur = cell.style_id;
                out += "\x1b[0m";
                const auto sgr = pool.get(cur).to_sgr();
                if (!sgr.empty()) out += sgr;
            }
            const char32_t ch = cell.character ? cell.character : U' ';
            if (ch < 0x80) out += static_cast<char>(ch);
            else if (ch < 0x800) {
                out += static_cast<char>(0xC0 | (ch >> 6));
                out += static_cast<char>(0x80 | (ch & 0x3F));
            } else if (ch < 0x10000) {
                out += static_cast<char>(0xE0 | (ch >> 12));
                out += static_cast<char>(0x80 | ((ch >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (ch & 0x3F));
            } else {
                out += static_cast<char>(0xF0 | (ch >> 18));
                out += static_cast<char>(0x80 | ((ch >> 12) & 0x3F));
                out += static_cast<char>(0x80 | ((ch >> 6) & 0x3F));
                out += static_cast<char>(0x80 | (ch & 0x3F));
            }
        }
        out += "\x1b[0m\n";
    }
    std::fputs(out.c_str(), stdout);
}

// One short line naming what the agent was doing, so a card has the context
// a real turn gives it. Derived from the args rather than invented.
std::string prompt_for(const Case& c) {
    const auto s = [&](const char* k) -> std::string {
        if (c.args.is_object()) {
            auto it = c.args.find(k);
            if (it != c.args.end() && it->is_string()) return it->get<std::string>();
        }
        return {};
    };
    if (auto d = s("display_description"); !d.empty()) return d;
    if (auto p = s("command"); !p.empty())             return "run: " + p;
    if (auto p = s("pattern"); !p.empty())             return "find " + p;
    if (auto p = s("path"); !p.empty())                return "look at " + p;
    if (auto p = s("file_path"); !p.empty())           return "look at " + p;
    return c.tool + " (" + c.kind + ")";
}

void render_case(const Case& c, int cols) {
    Model m;
    Message user;
    user.role = Role::User;
    user.text = prompt_for(c);
    m.d.current.messages.push_back(std::move(user));

    Message asst;
    asst.role = Role::Assistant;
    ToolUse tool = make_tool(c);
    if (g_ask) {
        tool.status = ToolUse::Pending{std::chrono::steady_clock::now()};
        m.d.pending_permission = PendingPermission{tool.id, tool.name,
                                                   "needs permission", 0};
    }
    asst.tool_calls.push_back(std::move(tool));
    m.d.current.messages.push_back(std::move(asst));

    auto root = maya::Conversation{ui::conversation_config(m)}.build();
    maya::StylePool pool;
    // Tall enough that a large body is never clipped by the fixture itself;
    // the card's own budget is what should bound it, and if it does not,
    // that is the finding.
    maya::Canvas canvas(cols, 400, &pool);
    canvas.clear();
    maya::render_tree(root, canvas, pool, maya::theme::live(), true);

    const std::string tag = c.tool + " \xc2\xb7 " + c.kind
                          + " \xc2\xb7 " + std::to_string(c.output.size()) + "b";
    std::printf("\n\x1b[2m\xe2\x94\x80\xe2\x94\x80 %s ", tag.c_str());
    for (int i = 0; i < cols - 6 - static_cast<int>(tag.size()); ++i)
        std::printf("\xe2\x94\x80");
    std::printf("\x1b[0m\n");

    emit_canvas(canvas, pool, cols);
}

void emit_element(const std::string& tag, const maya::Element& root, int cols) {
    maya::StylePool pool;
    maya::Canvas canvas(cols, 120, &pool);
    canvas.clear();
    maya::render_tree(root, canvas, pool, maya::theme::live(), true);
    std::printf("\n\x1b[2m\xe2\x94\x80\xe2\x94\x80 %s ", tag.c_str());
    for (int i = 0; i < cols - 6 - static_cast<int>(tag.size()); ++i)
        std::printf("\xe2\x94\x80");
    std::printf("\x1b[0m\n");
    emit_canvas(canvas, pool, cols);
}

// --question: the question tool's card, through conversation_config like the
// app draws it, in the states a user sees.
void render_question(int cols) {
    const nlohmann::json args = {{"questions", nlohmann::json::array({
        {{"question", "Which database should the cache use?"}, {"header", "Database"},
         {"options", nlohmann::json::array({
             {{"label", "SQLite"}, {"description", "one file, nothing to run"}},
             {{"label", "Postgres"}, {"description", "the server the app already uses"},
              {"recommended", true}},
             {{"label", "Redis"}}})}},
        {{"question", "Which endpoints should be cached?"}, {"header", "Scope"},
         {"multiple", true},
         {"options", nlohmann::json::array({"/search", "/users/:id", "/feed"})}},
    })}};
    auto show = [&](const std::string& tag, auto&& step) {
        Model m;
        Message user;
        user.role = Role::User;
        user.text = "add a cache in front of the slow endpoints";
        m.d.current.messages.push_back(std::move(user));
        Message asst;
        asst.role = Role::Assistant;
        asst.text = "Before I add it, two things are yours to decide.";
        ToolUse tc;
        tc.id = ToolCallId{"q"};
        tc.name = ToolName{"question"};
        tc.args = args;
        tc.status = ToolUse::Pending{std::chrono::steady_clock::now()};
        asst.tool_calls.push_back(std::move(tc));
        m.d.current.messages.push_back(std::move(asst));
        auto st = question::start(question::parse(args).questions);
        step(st);
        m.d.pending_question = Model::Domain::PendingQuestion{ToolCallId{"q"}, std::move(st)};
        emit_element(tag, maya::Conversation{ui::conversation_config(m)}.build(), cols);
    };
    // The whole frame, the way the app draws it: card, composer, status bar.
    {
        Model m;
        m.ui.term_cols = cols;
        m.ui.term_rows = std::getenv("ROWS") ? std::atoi(std::getenv("ROWS")) : 40;
        Message user;
        user.role = Role::User;
        user.text = "add a cache";
        m.d.current.messages.push_back(std::move(user));
        Message asst;
        asst.role = Role::Assistant;
        ToolUse tc;
        tc.id = ToolCallId{"q"};
        tc.name = ToolName{"question"};
        tc.args = args;
        tc.status = ToolUse::Pending{std::chrono::steady_clock::now()};
        asst.tool_calls.push_back(std::move(tc));
        m.d.current.messages.push_back(std::move(asst));
        m.d.pending_question = Model::Domain::PendingQuestion{
            ToolCallId{"q"}, question::start(question::parse(args).questions)};
        m.s.phase = phase::AwaitingPermission{};
        emit_element("question \xc2\xb7 whole frame", ui::view(m), cols);
    }
    show("question \xc2\xb7 first", [](question::State&) {});
    show("question \xc2\xb7 cursor moved", [](question::State& s) { question::move(s, -1); });
    show("question \xc2\xb7 2 of 2, two ticked", [](question::State& s) {
        (void)question::choose(s);
        question::toggle(s);
        question::move(s, 2);
        question::toggle(s);
    });
    show("question \xc2\xb7 review", [](question::State& s) {
        (void)question::choose(s);
        question::toggle(s);
        question::move(s, 2);
        question::toggle(s);
        (void)question::choose(s);
    });
    {
        Model m;
        m.d.pending_question = Model::Domain::PendingQuestion{ToolCallId{"q1"},
            question::start(question::parse(nlohmann::json{
                {"question", "Delete the 3 migrations that are already applied?"},
                {"header", "Migrations"},
                {"options", nlohmann::json::array({
                    {{"label", "Keep them"}, {"description", "safer; they cost nothing"},
                     {"recommended", true}},
                    {{"label", "Delete them"}, {"description", "the schema dump covers them"}}})}}).questions)};
        emit_element("question \xc2\xb7 just one", ui::question_card(m.d.pending_question->state), cols);
        emit_element("question \xc2\xb7 drafting an answer in the composer",
                     ui::question_card(m.d.pending_question->state, /*drafting=*/true), cols);
    }

    // Settled: the tool card keeps question → answer once the picker is gone.
    {
        Model m;
        Message user;
        user.role = Role::User;
        user.text = "add a cache in front of the slow endpoints";
        m.d.current.messages.push_back(std::move(user));
        Message asst;
        asst.role = Role::Assistant;
        ToolUse tc;
        tc.id = ToolCallId{"q"};
        tc.name = ToolName{"question"};
        tc.args = args;
        auto st = question::start(question::parse(args).questions);
        (void)question::choose(st);
        question::toggle(st);
        question::move(st, 2);
        question::toggle(st);
        (void)question::choose(st);
        const auto now = std::chrono::steady_clock::now();
        tc.status = ToolUse::Pending{now};
        tc.settle_done(now, question::answered(st));
        asst.tool_calls.push_back(std::move(tc));
        asst.text = "Postgres it is, for /search and /feed.";
        m.d.current.messages.push_back(std::move(asst));
        emit_element("question \xc2\xb7 answered", maya::Conversation{ui::conversation_config(m)}.build(), cols);
    }
}

// --run: one turn the way a model actually works -- several assistant
// messages, each a line of prose and a call or two, then the answer. Every
// sub-turn's calls are their own batch, so this is the shape the transcript
// takes most of the time.
void render_run(int cols) {
    const auto now = now_tp();
    auto call = [&](std::string id, std::string name, json args, std::string out) {
        ToolUse t;
        t.id = ToolCallId{std::move(id)};
        t.name = ToolName{std::move(name)};
        t.args = std::move(args);
        ToolUse::Running r; r.started_at = now - std::chrono::milliseconds{420};
        t.status = std::move(r);
        t.settle_done(now, std::move(out));
        return t;
    };
    Model m;
    Message u; u.role = Role::User; u.text = "why does the status bar flicker on resize?";
    m.d.current.messages.push_back(std::move(u));
    auto say = [&](std::string text, std::vector<ToolUse> calls) {
        Message a; a.role = Role::Assistant; a.text = std::move(text);
        for (auto& c : calls) a.tool_calls.push_back(std::move(c));
        m.d.current.messages.push_back(std::move(a));
    };
    say("Let me find where the status bar is laid out.",
        {call("r1", "grep", json{{"pattern", "StatusBar\\{"}, {"path", "src"}},
              "src/runtime/view/status_bar.cpp:41:    return maya::StatusBar{cfg};\n"
              "src/runtime/view/frame.cpp:88:    auto bar = maya::StatusBar{status_bar_config(m)};\n")});
    say("",
        {call("r2", "read", json{{"path", "src/runtime/view/frame.cpp"}, {"offset", 80}, {"limit", 4}},
              "80\tElement frame(const Model& m) {\n81\t    const int w = m.ui.cols;\n"
              "82\t    // width read before resize settles\n83\t    auto bar = status(m, w);\n"),
         call("r3", "bash", json{{"command", "git log --oneline -2 -- src/runtime/view/frame.cpp"}},
              "a1b2c3d view: cache the frame width\n9f8e7d6 view: one frame builder\n")});
    say("The width is cached before the resize settles. Fixing that.",
        {call("r4", "edit", json{{"path", "src/runtime/view/frame.cpp"},
                                  {"old_text", "    const int w = m.ui.cols;"},
                                  {"new_text", "    const int w = m.ui.settled_cols();"}}, "ok")});
    say("The bar read the terminal width mid-resize; it now waits for the settled width.", {});
    // A second prompt right after a run that ends on a tool call: the
    // seam where a tool panel meets a prompt panel.
    Message u2; u2.role = Role::User; u2.text = "run the tests";
    m.d.current.messages.push_back(std::move(u2));
    say("", {call("r5", "bash", json{{"command", "ctest -R status_bar"}},
                   "100% tests passed, 0 tests failed out of 4\n")});
    Message u3; u3.role = Role::User; u3.text = "thanks";
    m.d.current.messages.push_back(std::move(u3));
    emit_element("run \xc2\xb7 several sub-turns", maya::Conversation{ui::conversation_config(m)}.build(), cols);
}

// --agents: the subagent (`task`) card in the states a user actually sees,
// with progress text in the exact shape the runner emits. The corpus has
// only settled task calls, and feeding a settled report in as "progress"
// shows nothing like a real in-flight run.
void render_agents(int cols) {
    const auto now = now_tp();
    using std::chrono::seconds;
    auto task = [&](std::string id, std::string type, std::string desc) {
        ToolUse t;
        t.id = ToolCallId{std::move(id)};
        t.name = ToolName{"task"};
        t.args = json{{"agent_type", type}, {"display_description", desc},
                      {"prompt", desc + " (full prompt elided)"}};
        return t;
    };
    auto running = [&](ToolUse t, int ago_s, std::string progress) {
        ToolUse::Running r;
        r.started_at = now - seconds{ago_s};
        r.progress_text = std::move(progress);
        r.last_progress_at = now;
        t.status = std::move(r);
        return t;
    };
    auto scene = [&](const std::string& tag, const std::string& user,
                     std::vector<ToolUse> calls) {
        Model m;
        Message u; u.role = Role::User; u.text = user;
        m.d.current.messages.push_back(std::move(u));
        Message a; a.role = Role::Assistant;
        for (auto& c : calls) a.tool_calls.push_back(std::move(c));
        m.d.current.messages.push_back(std::move(a));
        emit_element(tag, maya::Conversation{ui::conversation_config(m)}.build(), cols);
    };

    const std::string coder_feed =
        "\xe2\x97\x86 coder \xc2\xb7 turn 7/80 \xc2\xb7 9 tools \xc2\xb7 1m 12s\n"
        "  \xe2\x9c\x93 grep  minimal_splice\n"
        "  \xe2\x9c\x93 read  third_party/mcp-cpp/src/tools/fs_edit.cpp\n"
        "  \xe2\x9c\x93 edit  third_party/mcp-cpp/src/tools/fs_edit.cpp\n"
        "  \xe2\x9c\x97 shell  cmake --build /tmp/mcp-build  \xe2\x80\x94 exit 1: fs_edit.cpp:88 'repl' undeclared\n"
        "  \xe2\x9c\x93 edit  third_party/mcp-cpp/src/tools/fs_edit.cpp\n"
        "  \xe2\x9c\x93 shell  cmake --build /tmp/mcp-build  14.2s\n"
        "  \xe2\x97\x8b shell  ctest --test-dir /tmp/mcp-build -R edit\n"
        "  \xe2\x96\xb8 Build is green; running the edit tests next.";
    scene("agent \xc2\xb7 running (coder, mid-run)", "make edit splice in place",
          {running(task("t1", "coder", "Make edit splice in place"), 72, coder_feed)});

    scene("agent \xc2\xb7 running (explorer, first seconds)", "map the sandbox",
          {running(task("t2", "explorer", "Map the sandbox spawn path"), 3,
                   "\xe2\x97\x86 explorer \xc2\xb7 turn 1/32 \xc2\xb7 0 tools \xc2\xb7 3s\n")});

    scene("agent \xc2\xb7 running (retrying)", "review the PR",
          {running(task("t3", "reviewer", "Review PR #132 gate changes"), 95,
                   "\xe2\x97\x86 reviewer \xc2\xb7 turn 4/32 \xc2\xb7 6 tools \xc2\xb7 1m 35s\n"
                   "  \xe2\x9c\x93 git_diff  master...pr-132\n"
                   "  \xe2\x9c\x93 read  src/tool/util/handoff_gate.cpp\n"
                   "  \xe2\x86\xbb retry 1/3 in 2000ms (HTTP 529: overloaded)")});

    // Parallel fan-out: three agents in one turn, at different stages.
    {
        ToolUse done = task("f1", "explorer", "Map the gate");
        done.status = ToolUse::Done{now - seconds{80}, now - seconds{17},
            "Subagent report (explorer, 14 turns):\n\n**Outcome:** the gate checks shapes first, then resolved paths.\n- `handoff_gate.cpp:127` resolves symlinks\n- `handoff_gate.cpp:741` git-config targets"};
        scene("agent \xc2\xb7 fan-out (3 parallel)", "review PR #132",
              {std::move(done),
               running(task("f2", "reviewer", "Review env scope + spawn"), 80,
                       "\xe2\x97\x86 reviewer \xc2\xb7 turn 9/32 \xc2\xb7 14 tools \xc2\xb7 1m 20s\n"
                       "  \xe2\x9c\x93 read  src/domain/sandbox_provenance.cpp\n"
                       "  \xe2\x97\x8b grep  env_allowed"),
               running(task("f3", "reviewer", "Review pane + docs"), 80,
                       "\xe2\x97\x86 reviewer \xc2\xb7 turn 12/32 \xc2\xb7 19 tools \xc2\xb7 1m 20s\n"
                       "  \xe2\x96\xb8 Writing the findings now.")});
    }

    // Settled: clean success, budget-exhausted partial, provider failure.
    // ── Nested: the subagent's own calls as real tool cards ────────────
    {
        using C = ToolUse::Child;
        auto kid = [](std::string id, std::string name, json args, C::State st,
                      std::string out, std::int64_t ms) {
            return C{std::move(id), std::move(name), std::move(args), st, std::move(out), ms};
        };
        const std::string grep_out =
            "src/tools/fs_edit.cpp:48:void minimal_splice(std::string& buf,\n"
            "src/tools/fs_edit.cpp:661:            minimal_splice(buf, fm.pos, fm.len, repl);\n";
        const std::string edit_out =
            "Edited src/tools/fs_edit.cpp (3+ 2- at line 88):\n\n```diff\n--- a/src/tools/fs_edit.cpp\n+++ b/src/tools/fs_edit.cpp\n"
            "@@ -86,4 +86,5 @@\n     std::string_view matched{buf.data() + region_pos, region_len};\n"
            "-    std::size_t pre = 0;\n+    std::size_t pre = 0;   // common prefix\n+    const auto cap = repl.size();\n     const std::size_t maxpre = std::min(matched.size(), repl.size());\n```";
        ToolUse t = running(task("n1", "coder", "Make edit splice in place"), 72,
            "\xe2\x97\x86 coder \xc2\xb7 turn 7/80 \xc2\xb7 5 tools \xc2\xb7 1m 12s\n"
            "  \xe2\x9c\x93 grep  minimal_splice\n  \xe2\x96\xb8 Build is green; running the edit tests next.");
        t.children = {
            kid("c1", "grep", json{{"pattern", "minimal_splice"}}, C::State::Done, grep_out, 140),
            kid("c2", "read", json{{"path", "src/tools/fs_edit.cpp"}, {"offset", 40}, {"limit", 30}}, C::State::Done,
                "    48\tvoid minimal_splice(std::string& buf,\n    49\t                    std::size_t region_pos,\n    50\t                    std::size_t region_len,\n", 2),
            kid("c3", "edit", json{{"path", "src/tools/fs_edit.cpp"},
                                   {"edits", json::array({{{"old_text", "std::size_t pre = 0;"},
                                                           {"new_text", "std::size_t pre = 0;   // common prefix\n    const auto cap = repl.size();"}}})}},
                C::State::Done, edit_out, 4),
            kid("c4", "shell", json{{"command", "cmake --build /tmp/mcp-build"}}, C::State::Failed,
                "[subprocess failed] fs_edit.cpp:88:16: error: 'repl' was not declared in this scope\n[exit code 1]", 9100),
            kid("c5", "shell", json{{"command", "ctest --test-dir /tmp/mcp-build -R edit"}}, C::State::Running, "", 0),
        };
        scene("agent \xc2\xb7 nested (running)", "make edit splice in place", {std::move(t)});

        ToolUse d = task("n2", "explorer", "Map the gate");
        d.status = ToolUse::Done{now - seconds{40}, now,
            "Subagent report (explorer, 4 turns):\n\n**Outcome:** the gate checks shapes first, then resolved paths.\n"
            "- `handoff_gate.cpp:127` resolves symlinks\n- `handoff_gate.cpp:741` git-config targets"};
        d.children = {
            kid("d1", "grep", json{{"pattern", "is_git_config_target"}}, C::State::Done,
                "src/tool/util/handoff_gate.cpp:741:bool is_git_config_target(const fs::path& path) {\n", 90),
            kid("d2", "read", json{{"path", "src/tool/util/handoff_gate.cpp"}, {"symbol", "check_with"}}, C::State::Done,
                "   101\tVerdict check_with(std::string_view path, std::string_view tool,\n   102\t                   sandbox_cfg::HandoffPolicy policy) {\n", 3),
        };
        scene("agent \xc2\xb7 nested (done)", "map the gate", {std::move(d)});

        // Esc mid-run: the in-flight call settles with the agent, neutral.
        ToolUse x = running(task("n3", "explorer", "List runtime headers"), 6,
            "\xe2\x97\x86 explorer \xc2\xb7 turn 2/32 \xc2\xb7 2 tools \xc2\xb7 6s\n");
        x.children = {
            kid("x1", "glob", json{{"pattern", "include/agentty/runtime/**/*.hpp"}}, C::State::Done, "a\nb\n", 40),
            kid("x2", "read", json{{"path", "include/agentty/runtime/cmd.hpp"}}, C::State::Running, "", 0),
        };
        x.settle_cancelled(now);
        scene("agent \xc2\xb7 cancelled", "list the runtime headers", {std::move(x)});
    }

    {
        ToolUse ok = task("s1", "coder", "Add a glob test");
        ok.status = ToolUse::Done{now - seconds{8}, now,
            "Subagent report (coder, 3 turns):\n\nI added `check(m(\"docs/**\", \"docs/a/b.md\"))` at "
            "`tests/glob_path_test.cpp:35`.\n- Built `mcp_glob_path_test`: passed.\n- No other files changed."};
        scene("agent \xc2\xb7 done", "add a glob test", {std::move(ok)});

        ToolUse partial = task("s2", "explorer", "Map src/tool/util");
        partial.status = ToolUse::Failed{now - seconds{6}, now,
            "Subagent report (explorer, 2 turns):\n\n[subagent hit its turn budget without producing a final report \xe2\x80\x94 the summary below is incomplete]\n\n"
            "OUTCOME: partial. I listed 12 files but read none, so purposes are inferred from names.\n"
            "| File | Purpose |\n|---|---|\n| exec.cpp | command execution |\n| sandbox.cpp | sandbox setup |"};
        scene("agent \xc2\xb7 partial (out of turns)", "map the util dir", {std::move(partial)});

        ToolUse bad = task("s3", "reviewer", "Review the neowall diff");
        bad.status = ToolUse::Failed{now - seconds{187}, now,
            "Subagent report (reviewer, 9 turns):\n\n[subagent failed: HTTP 529: overloaded]\n\n"
            "Last steps:\n  \xe2\x9c\x93 git_diff  v0.9.0..HEAD\n  \xe2\x9c\x93 read  src/render.c\n"
            "  \xe2\x9a\xa0 stream failed 4\xc3\x97 \xe2\x80\x94 giving up: HTTP 529: overloaded"};
        scene("agent \xc2\xb7 failed (provider)", "review neowall", {std::move(bad)});
    }
}
// the states a user actually sees.
// A real reasoning block (taken from a recorded thread), settled and live,
// with the answer that followed it.
void render_reasoning(int cols) {
    static const char* kThought =
        "Since `truncate_middle` already exists, I'm planning extension-preserving "
        "truncation for FileTree filenames \xe2\x80\x94 keeping the stem shortened while "
        "preserving the extension by default, falling back to middle truncation "
        "when there's no extension or it's too long, and letting the active row "
        "reveal the full filename.\n\n"
        "I'm sketching out the config: a `FileTreeTrunc` enum (KeepExtension, "
        "Middle, End), plus fluent setters `truncate(mode)` and `reveal_active(bool)` "
        "on the FileTree class. Writing truncation dispatch logic...\n\n"
        "For the KeepExtension case, I need to preserve the extension while "
        "shortening the stem with an ellipsis, falling back to middle-truncation if "
        "the extension itself is too wide.";
    for (int live = 0; live < 2; ++live) {
        Model m;
        Message user;
        user.role = Role::User;
        user.text = "make long filenames in the file tree readable";
        m.d.current.messages.push_back(std::move(user));
        Message asst;
        asst.role = Role::Assistant;
        asst.thinking = kThought;
        asst.reasoning_ms = 6400;
        if (live) {
            // Thinking started 6.4 s ago on the same clock the view reads.
            const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                maya::anim_now().time_since_epoch()).count();
            asst.reasoning_ms = 0;
            asst.reasoning_started_ms = now_ms - 6400;
            m.s.phase = phase::Streaming{};
        } else {
            asst.text = "Added `FileTreeTrunc` with three modes. KeepExtension is the "
                        "default, so `really_long_component_name.cpp` shows as "
                        "`really_lo\xe2\x80\xa6name.cpp`, and the selected row shows the whole name.";
        }
        m.d.current.messages.push_back(std::move(asst));
        auto root = maya::Conversation{ui::conversation_config(m)}.build();
        emit_element(live ? "reasoning \xc2\xb7 live" : "reasoning \xc2\xb7 settled",
                     root, cols);
    }
}

void render_chrome(int cols) {
    struct State { const char* tag; int tokens; bool streaming; const char* text; };
    const State states[] = {
        {"idle, empty composer",           12000,  false, ""},
        {"streaming, 42% context",         84000,  true,  ""},
        {"typing, mentions and a command", 150000, false,
         "/review @src/runtime/view/composer.cpp check the footer"},
        {"near the limit",                 188000, false, "summarise and compact"},
    };
    for (const auto& s : states) {
        Model m;
        m.s.tokens_in   = s.tokens;
        m.s.context_max = 200000;
        if (s.streaming) m.s.phase = phase::Streaming{};
        m.ui.composer.text   = s.text;
        m.ui.composer.cursor = static_cast<int>(std::string_view{s.text}.size());
        auto bar  = maya::StatusBar{ui::status_bar_config(m)}.build();
        auto comp = maya::Composer{ui::composer_config(m)}.build();
        emit_element(std::string{s.tag} + " \xc2\xb7 status", bar, cols);
        emit_element(std::string{s.tag} + " \xc2\xb7 composer", comp, cols);
    }
}

// A markdown-heavy assistant answer (lifted from a recorded thread) with
// every element the prose renderer handles.
void render_prose(int cols) {
    static const char* kAnswer =
        "## Emphasis mix\n\n"
        "You can combine `code` with **bold**, or put a [link with **bold** text](https://example.com) inline.\n\n"
        "### Ordered + nested\n\n"
        "1. Setup\n   1. Install deps\n   2. Configure env\n2. Build\n3. Ship\n\n"
        "| Command | Description                        | Shorthand |\n"
        "|---------|------------------------------------|:---------:|\n"
        "| `status`| Show working tree state            | `st`      |\n"
        "| `commit`| Record changes to the repository   | `ci`      |\n\n"
        "```bash\nset -euo pipefail\nfor f in *.txt; do\n  echo \"processing $f\"\ndone\n```\n\n"
        "> Level 1\n> > Level 2\n\n"
        "- [x] Write parser\n- [ ] Ship release\n\n"
        "---\n\nWant me to focus on any one element?";
    Model m;
    Message user;
    user.role = Role::User;
    user.text = "show me every markdown element";
    m.d.current.messages.push_back(std::move(user));
    Message asst;
    asst.role = Role::Assistant;
    asst.text = kAnswer;
    m.d.current.messages.push_back(std::move(asst));
    auto root = maya::Conversation{ui::conversation_config(m)}.build();
    emit_element("prose", root, cols);
}

// The first screen: a fresh Model with no conversation.
void render_welcome(int cols) {
    Model m;
    auto root = maya::WelcomeScreen{ui::welcome_screen_config(m)}.build();
    emit_element("welcome", root, cols);
}

// The overlays a user opens most: ^K palette, the model picker, ^J threads.
void render_panels(int cols) {
    namespace pn = agentty::ui::panel;
    {
        Model m;
        m.ui.panel.descend(pn::Palette{{}});
        emit_element("palette", ui::palette_panel(m), cols);
    }
    {
        auto mk = [](std::string id, std::string name, std::string prov) {
            ModelInfo mi;
            mi.id = ModelId{std::move(id)};
            mi.display_name = std::move(name);
            mi.provider = std::move(prov);
            mi.context_window = 200000;
            return mi;
        };
        auto cat = [](std::string id, std::string label, std::vector<ModelInfo> ms) {
            ProviderCatalog c;
            c.provider_id = std::move(id);
            c.label = std::move(label);
            c.state = ProviderCatalog::State::Ready;
            c.models = std::move(ms);
            return c;
        };
        const std::vector<ProviderCatalog> cats{
            cat("anthropic", "Anthropic",
                {mk("claude-opus-4-5", "Claude Opus 4.5", "anthropic"),
                 mk("claude-sonnet-4-5", "Claude Sonnet 4.5", "anthropic"),
                 mk("claude-haiku-4-5", "Claude Haiku 4.5", "anthropic")}),
            cat("openai", "OpenAI",
                {mk("gpt-5", "GPT-5", "openai"), mk("gpt-5-mini", "GPT-5 mini", "openai")}),
        };
        const std::vector<ModelRef> recents{{"anthropic", "claude-opus-4-5"},
                                            {"openai", "gpt-5"}};
        Model m;
        ui::FusedInputs in;
        in.catalogs = &cats;
        in.recents  = &recents;
        in.active   = ModelRef{"anthropic", "claude-opus-4-5"};
        m.d.fused_rows = ui::build_fused_rows(in);
        m.ui.panel.descend(pn::Models{});
        emit_element("model picker", ui::models_panel(m), cols);
    }
    {
        Model m;
        const char* titles[] = {"tool cards: chips and syntax colour",
                                "fix MSYS2 launch under mintty",
                                "provider switching ux overhaul",
                                "reasoning: neutral ink and beats"};
        int i = 0;
        for (const char* t : titles) {
            Thread th;
            th.id = ThreadId{"t-" + std::to_string(i)};
            th.title = t;
            th.message_count = 12 + 7 * i++;
            m.d.threads.push_back(std::move(th));
        }
        m.ui.panel.descend(pn::ThreadList{});
        emit_element("thread list", ui::thread_list_panel(m), cols);
    }
    {
        Model m;
        // two separate changes in one file, the first already kept
        std::string before, after;
        for (int i = 1; i <= 30; ++i) {
            before += std::format("int f{}() {{ return {}; }}\n", i, i);
            after  += i == 4  ? std::string{"int f4() { return -1; }\nvoid log();\n"}
                    : i == 22 ? std::string{""}
                              : std::format("int f{}() {{ return {}; }}\n", i, i);
        }
        auto a = diff::compute("src/auth/login.cpp", before, after);
        if (!a.hunks.empty()) a.hunks[0].status = Hunk::Status::Accepted;
        m.d.pending_changes.push_back(a);
        // A real edit: lines changed in place, inside a function.
        m.d.pending_changes.push_back(diff::compute("src/net/http_client.cpp",
            "#include <string>\n\nint connect(const std::string& host, int port) {\n"
            "    auto timeout = 30;\n    if (port == 0) port = 80;\n    return open_socket(host, port, timeout);\n}\n",
            "#include <string>\n\nint connect(const std::string& host, int port) {\n"
            "    auto timeout = config().connect_timeout_s;\n    if (port <= 0) port = 443;\n    return open_socket(host, port, timeout);\n}\n"));
        m.d.pending_changes.push_back(diff::compute("README.md", "", "# notes\nnew file\n"));
        m.ui.panel.descend(pn::DiffReview{{1, 0}});
        emit_element("diff review", ui::diff_review(m), cols);
    }
    {
        Model m;
        m.ui.panel.descend(pn::Providers{});
        emit_element("providers", ui::providers_panel(m), cols);
    }
    {
        Model m;
        m.ui.panel.descend(pn::SettingsList{});
        emit_element("settings", ui::settings_list_panel(m), cols);
    }
}

}  // namespace

// --all-panels: EVERY overlay agentty can open, through ui::view's own
// pick, from fixed state, in colour. The visual baseline for moving all UI
// into maya widgets: each screen must render byte-identically before and
// after (tests/ui_snapshots.sh, case "all-panels").
static void render_all_panels(int cols) {
    namespace pn = agentty::ui::panel;
    namespace lg = agentty::ui::login;
    auto step = [](Model m, Msg msg) { return app::update(std::move(m), std::move(msg)).first; };
    auto show = [&](const char* tag, const Model& m) {
        maya::RenderContext ctx{cols, 40, maya::render_generation(), true};
        maya::RenderContextGuard g(ctx);
        emit_element(tag, ui::pick_panel(m).value_or(maya::Element{}), cols);
    };
    auto with_edits = [] {
        Model m;
        std::string before, after;
        for (int i = 1; i <= 30; ++i) {
            before += std::format("int f{}() {{ return {}; }}\n", i, i);
            after  += i == 4 ? std::string{"int f4() { return -1; }\nvoid log();\n"}
                    : i == 22 ? std::string{}
                              : std::format("int f{}() {{ return {}; }}\n", i, i);
        }
        m.d.pending_changes.push_back(diff::compute("src/auth/login.cpp", before, after));
        m.d.pending_changes.push_back(diff::compute("README.md", "", "# notes\nnew file\n"));
        return m;
    };
    auto with_thread = [] {
        Model m;
        m.d.current.id = ThreadId{"gallery"};
        for (int i = 0; i < 3; ++i) {
            Message u; u.role = Role::User; u.text = "show me the build";
            u.checkpoint_id = CheckpointId{"cp-" + std::to_string(i)};
            m.d.current.messages.push_back(std::move(u));
            Message a; a.role = Role::Assistant;
            a.text = "Here it is:\n\n```sh\nscripts/build.sh -- --target agentty\n```\n";
            a.served_model = ModelId{"claude-opus-4-5"};
            Message::Telemetry t;
            t.input_tokens = 900 + 100 * static_cast<std::uint32_t>(i);
            t.output_tokens = 300; t.cache_read = 12000; t.ttft_ms = 400; t.stream_ms = 2100;
            a.telemetry = t;
            m.d.current.messages.push_back(std::move(a));
        }
        return m;
    };

    // ── Login: every state ──
    {
        Model m; m.ui.login = lg::Picking{.provider = "anthropic"};
        show("login \xc2\xb7 method", m);
    }
    {
        Model m; lg::ApiKeyInput s; s.provider = "anthropic"; s.provider_label = "Anthropic";
        s.key_input = "sk-ant-api03-abcdefghij"; s.cursor = static_cast<int>(s.key_input.size());
        m.ui.login = std::move(s);
        show("login \xc2\xb7 api key", m);
    }
    {
        Model m; lg::CustomHostInput s; s.host_input = "http://localhost:11434";
        s.cursor = static_cast<int>(s.host_input.size());
        m.ui.login = std::move(s);
        show("login \xc2\xb7 custom host", m);
    }
    {
        Model m; lg::OAuthCode s; s.code_input = "abc123"; s.cursor = 6;
        s.authorize_url = "https://claude.ai/oauth/authorize?code=true";
        m.ui.login = std::move(s);
        show("login \xc2\xb7 oauth code", m);
    }
    { Model m; m.ui.login = lg::OAuthExchanging{}; show("login \xc2\xb7 exchanging", m); }
    {
        Model m; lg::ChatGptWaiting s; s.device_auth = true;
        s.authorize_url = "https://auth.openai.com/codex/device"; s.user_code = "ABCD-1234";
        m.ui.login = std::move(s);
        show("login \xc2\xb7 chatgpt device", m);
    }
    {
        Model m; lg::DeviceWaiting s; s.provider = "copilot"; s.provider_label = "GitHub Copilot";
        s.authorize_url = "https://github.com/login/device"; s.user_code = "WXYZ-9876";
        m.ui.login = std::move(s);
        show("login \xc2\xb7 device code", m);
    }
    {
        Model m; lg::HostProbing s; s.spec = "http://localhost:11434";
        m.ui.login = std::move(s);
        show("login \xc2\xb7 probing host", m);
    }
    {
        Model m; lg::Failed f; f.message = "HTTP 401: invalid x-api-key";
        m.ui.login = std::move(f);
        show("login \xc2\xb7 failed", m);
    }
    {
        Model m; lg::AccountList s; s.provider = "anthropic"; s.provider_label = "Anthropic";
        s.rows = {{"anthropic", "work", true}, {"anthropic", "personal", false}};
        s.cursor = 1; s.confirm_remove = "personal";
        m.ui.login = std::move(s);
        show("login \xc2\xb7 accounts, delete armed", m);
    }

    // ── Review pane: focused change, a second file, the end ──
    { auto m = with_edits(); m.ui.panel.descend(pn::DiffReview{{0, 0}}); show("review \xc2\xb7 first", m); }
    { auto m = with_edits(); m.ui.panel.descend(pn::DiffReview{{1, 0}}); show("review \xc2\xb7 new file", m); }

    // ── Every other overlay, opened the way a key opens it ──
    struct Open { const char* tag; Msg msg; };
    const Open opens[] = {
        {"palette",        Msg{OpenPalette{}}},
        {"thread list",    Msg{OpenThreadList{}}},
        {"providers",      Msg{OpenProviders{}}},
        {"models",         Msg{OpenModels{}}},
        {"settings",       Msg{OpenSettingsList{settings::Category::General}}},
        {"appearance",     Msg{OpenAppearance{}}},
        {"smart mode",     Msg{OpenSmartMode{}}},
        {"web search",     Msg{OpenWebSearch{}}},
        {"paste settings", Msg{OpenPasteSettings{}}},
        {"sandbox",        Msg{OpenSandbox{}}},
        {"rag",            Msg{OpenRag{}}},
        {"stats",          Msg{OpenStats{}}},
        {"skills",         Msg{OpenSkills{}}},
        {"todo",           Msg{OpenTodoModal{}}},
        {"code blocks",    Msg{OpenCodeBlocks{}}},
        {"checkpoints",    Msg{OpenCheckpoints{}}},
        {"fork",           Msg{OpenFork{}}},
        {"tool output",    Msg{OpenToolOutput{}}},
    };
    for (const auto& o : opens) {
        Model m = with_thread();
        // Panels gated on state the fixture otherwise lacks: a git repo for
        // checkpoints, finished tool calls for the tool viewer.
        m.ui.git_repo = true;
        {
            const auto cases = load_corpus(std::getenv("TOOL_CORPUS") ? std::getenv("TOOL_CORPUS")
                                                                     : "tests/fixtures/tool_corpus.json");
            auto& last = m.d.current.messages.back();
            for (const auto& c : cases)
                if (c.kind == "typical" && (c.tool == "bash" || c.tool == "edit" || c.tool == "grep"))
                    last.tool_calls.push_back(make_tool(c));
        }
        m = step(std::move(m), o.msg);
        show(o.tag, m);
    }
    // A Choice row's option list, open: Appearance's Shape dropdown.
    {
        Model m = step(with_thread(), Msg{OpenAppearance{}});
        if (auto* o = m.ui.panel.get<pn::Appearance>()) {
            auto& f = o->pane.form;
            for (std::size_t k = 0; k < f.fields.size(); ++k)
                if (f.fields[k].id == "shape") f.cursor = static_cast<int>(k);
            f.focus = agentty::form::focus::Choosing{.highlighted = 1};   // fill
        }
        show("appearance \xc2\xb7 dropdown", m);
    }
}

// VIEWER_ROWS sets the terminal height the pane lays out for (default 40).
static void render_viewer(int cols, const std::vector<std::string>& want,
                          const std::string& kind_filter) {
    namespace pn = agentty::ui::panel;
    const auto cases = load_corpus("tests/fixtures/tool_corpus.json");
    Model m;
    Message user;
    user.role = Role::User;
    user.text = "look around";
    m.d.current.messages.push_back(std::move(user));
    Message asst;
    asst.role = Role::Assistant;
    for (const auto& c : cases) {
        if (!kind_filter.empty() && c.kind != kind_filter) continue;
        bool hit = want.empty();
        for (const auto& w : want) if (c.tool.find(w) != std::string::npos) hit = true;
        if (hit) asst.tool_calls.push_back(make_tool(c));
    }
    m.d.current.messages.push_back(std::move(asst));
    const int rows = [] {
        const char* r = std::getenv("VIEWER_ROWS");
        return r ? std::max(10, std::atoi(r)) : 40;
    }();
    setenv("LINES", std::to_string(rows).c_str(), 1);
    setenv("COLUMNS", std::to_string(cols).c_str(), 1);
    auto entries = app::detail::collect_viewer_entries(m);
    if (entries.empty()) { std::puts("no entries"); return; }
    const int n = static_cast<int>(entries.size());
    m.ui.panel.descend(pn::ToolOutput{{std::move(entries), 0, false}});
    emit_element("tool output \xc2\xb7 list", ui::tool_output_panel(m), cols);
    auto* o = m.ui.panel.get<pn::ToolOutput>();
    o->viewing = true;
    if (const char* q = std::getenv("VIEWER_FIND")) { o->query = q; ++o->hit_seq; }
    if (std::getenv("VIEWER_FULL")) {
        // The real screen: base + overlay, laid out for a cols x rows terminal.
        // The corpus turn is cleared so the base is just the chrome.
        m.d.current.messages.clear();
        m.ui.term_cols = cols;
        m.ui.term_rows = rows;
        {
            Model bare;
            bare.ui.term_cols = cols;
            bare.ui.term_rows = rows;
            std::printf("== base alone %dx%d: %d rows\n", cols, rows,
                        maya::measure_element(ui::view(bare), cols).height.value);
            bare.ui.panel.descend(pn::Palette{});
            std::printf("== palette open %dx%d: %d rows\n", cols, rows,
                        maya::measure_element(ui::view(bare), cols).height.value);
        }
        for (int i = 0; i < std::min(n, 3); ++i) {
            o->index = i;
            m.ui.tool_viewer_scroll.y = 0;
            auto root = ui::view(m);
            const auto sz = maya::measure_element(root, cols);
            std::printf("\n== full screen %dx%d, entry %d: frame is %d rows%s\n", cols, rows, i + 1,
                        sz.height.value, sz.height.value > rows ? "  OVERFLOW" : "");
            emit_element("screen", root, cols);
        }
        return;
    }
    const int bodies = std::getenv("VIEWER_ALL") ? n : std::min(n, 4);
    for (int i = 0; i < bodies; ++i) {
        o->index = i;
        m.ui.tool_viewer_scroll.y = 0;
        emit_element("tool output \xc2\xb7 body " + std::to_string(i + 1),
                     ui::tool_output_panel(m), cols);
    }
}

// ^O on a subagent: the calls it made, then its report as prose.
static void render_viewer_agent(int cols) {
    namespace pn = agentty::ui::panel;
    using namespace std::chrono;
    using C = ToolUse::Child;
    const auto now = steady_clock::now();
    ToolUse t;
    t.id   = ToolCallId{"va1"};
    t.name = ToolName{"task"};
    t.args = json{{"agent_type", "explorer"},
                  {"display_description", "Demo: how the agent card stays a fixed height"},
                  {"prompt", "x"}};
    t.status = ToolUse::Done{now - seconds{17}, now,
        "Subagent report (explorer, 4 turns):\n\n"
        "**Outcome:** a subagent's Agent card shows at most the last 5 nested calls, one row each.\n\n"
        "## Details\n"
        "- **Calls shown:** the cap is 5 (`agent_timeline.cpp:501`). A dim `⋯ N earlier` row sits above them, and this "
        "line is long enough that it has to wrap onto a second row in the reader.\n"
        "- **Persistence:** `children` is saved and restored in `persistence.cpp:398-415`.\n"
        "  - nested bullet keeps its indent\n"
        "1. First numbered step\n2. Second numbered step\n\n"
        "| File | Purpose |\n|---|---|\n| exec.cpp | command execution |\n\n"
        "```\nconstexpr std::size_t cap = 5;\n```\n"};
    t.children = {
        C{"k1", "grep", json{{"pattern", "children_hidden"}}, C::State::Done, "a.hpp:1: x\n", 80},
        C{"k2", "glob", json{{"pattern", "*agent_timeline*"}}, C::State::Done, "a\nb\n", 12},
        C{"k3", "read", json{{"path", "src/io/persistence.cpp"}, {"start_line", 390}, {"end_line", 420}},
          C::State::Done, "x", 3},
        C{"k4", "shell", json{{"command", "git log --oneline -3"}}, C::State::Failed,
          "tool 'shell' is not available in this run", 0},
    };
    Model m;
    Message a; a.role = Role::Assistant;
    a.tool_calls.push_back(std::move(t));
    m.d.current.messages.push_back(std::move(a));
    setenv("LINES", "40", 1);
    setenv("COLUMNS", std::to_string(cols).c_str(), 1);
    auto entries = app::detail::collect_viewer_entries(m);
    if (entries.empty()) { std::puts("no entries"); return; }
    m.ui.panel.descend(pn::ToolOutput{{std::move(entries), 0, false}});
    auto* o = m.ui.panel.get<pn::ToolOutput>();
    o->viewing = true;
    m.ui.tool_viewer_scroll.y = 0;
    emit_element("tool output \xc2\xb7 agent", ui::tool_output_panel(m), cols);
    // Tab to the failed call, Enter: its output opens in place.
    o->child_cursor = 3;
    o->child_open = {"k4"};
    emit_element("tool output \xc2\xb7 agent \xc2\xb7 call opened", ui::tool_output_panel(m), cols);
}

// --bench-thinking: open ^U on a big reasoning block and time what one
// scroll frame costs (panel build + render), at several offsets.
static void bench_thinking(int cols) {
    namespace pn = agentty::ui::panel;
    using clk = std::chrono::steady_clock;
    Model m;
    Message u; u.role = Role::User; u.text = "think";
    m.d.current.messages.push_back(std::move(u));
    Message a; a.role = Role::Assistant;
    std::string th;
    for (int i = 0; th.size() < 200'000; ++i)
        th += "Paragraph " + std::to_string(i) + ": **I should** check `the thing` and then consider "
              "whether the approach generalises, because a long reasoning block wraps across many "
              "rows in the reader and every one of them costs something to build.\n\n";
    a.thinking = th;
    a.text = "done";
    m.d.current.messages.push_back(std::move(a));
    setenv("LINES", "50", 1);
    setenv("COLUMNS", std::to_string(cols).c_str(), 1);
    auto entries = app::detail::collect_thinking_entries(m);
    if (entries.empty()) { std::puts("no thinking entries"); return; }
    {
        tool_output::Open open{std::move(entries), 0, true};
        open.thinking_only = true;
        m.ui.panel.descend(pn::ToolOutput{std::move(open)});
    }
    auto frame = [&](int y) {
        m.ui.tool_viewer_scroll.y = y;
        const auto t0 = clk::now();
        maya::Element el = ui::tool_output_panel(m);
        const auto t1 = clk::now();
        maya::StylePool pool;
        maya::Canvas canvas(cols, 50, &pool);
        canvas.clear();
        maya::render_tree(el, canvas, pool, maya::theme::live(), true);
        const auto t2 = clk::now();
        return std::pair{std::chrono::duration<double, std::milli>(t1 - t0).count(),
                         std::chrono::duration<double, std::milli>(t2 - t1).count()};
    };
    auto [b0, r0] = frame(0);
    std::printf("first frame: build %.1f ms  render %.1f ms  (thinking %zu KB)\n", b0, r0, th.size() / 1024);
    double bmax = 0, rmax = 0, bsum = 0, rsum = 0; int n = 0;
    for (int y = 0; y < 3000; y += 37) {
        auto [b, rr] = frame(y);
        bmax = std::max(bmax, b); rmax = std::max(rmax, rr); bsum += b; rsum += rr; ++n;
    }
    std::printf("scroll frames: n=%d  build avg %.2f max %.2f ms   render avg %.2f max %.2f ms\n",
                n, bsum / n, bmax, rsum / n, rmax);
    // Still streaming: each delta grows the block. Every one used to
    // invalidate the cache and rebuild every row.
    {
        auto* o = m.ui.panel.get<pn::ToolOutput>();
        double gsum = 0, gmax = 0; int gn = 0;
        for (int k = 0; k < 40; ++k) {
            o->entries[0].output += "more streamed thinking words ";
            o->entries[0].streaming = true;
            auto [b, rr] = frame(500);
            gsum += b; gmax = std::max(gmax, b); ++gn;
        }
        std::printf("streaming frames: n=%d  build avg %.2f max %.2f ms\n", gn, gsum / gn, gmax);
        // Same picture either way: render the grown block incrementally,
        // then force a full rebuild (new entry vector) and compare cells.
        auto snap = [&]() {
            m.ui.tool_viewer_scroll.y = 1000000;   // bottom: the rebuilt tail
            maya::Element el = ui::tool_output_panel(m);
            maya::StylePool pool;
            maya::Canvas canvas(cols, 50, &pool);
            canvas.clear();
            maya::render_tree(el, canvas, pool, maya::theme::live(), true);
            std::string out;
            for (int yy = 0; yy < 50; ++yy) {
                for (int xx = 0; xx < cols; ++xx) {
                    const char32_t ch = canvas.get(xx, yy).character;
                    out += ch < 128 ? static_cast<char>(ch) : '#';
                }
                out += '\n';
            }
            return out;
        };
        o->entries[0].output += "\n\nA brand new paragraph that arrived last.\n**Bold beat**\n";
        o->entries[0].streaming = false;
        m.env.reveal = false;   // compare the rows, not where the typewriter is
        const std::string inc = snap();
        o->entries = std::vector<tool_output::Entry>(o->entries);   // new data(): full rebuild
        const std::string full = snap();
        std::printf("incremental == full rebuild: %s\n", inc == full ? "yes" : "NO");
        if (inc != full) {
            std::size_t a = 0, b = 0;
            for (int line = 0; a < inc.size() && b < full.size(); ++line) {
                auto ea = inc.find('\n', a), eb = full.find('\n', b);
                if (inc.substr(a, ea - a) != full.substr(b, eb - b)) {
                    std::printf("  row %d\n  inc : %s\n  full: %s\n", line,
                                inc.substr(a, ea - a).c_str(), full.substr(b, eb - b).c_str());
                    break;
                }
                a = ea + 1; b = eb + 1;
            }
        }
    }
}

int main(int argc, char** argv) {
    // The view reads loop_bound<T> caches (the tool-body and settled-panel
    // memos in agent_timeline.cpp), which only the kernel's loop thread may
    // touch. A fixture has no kernel, so borrow the identity jaal exposes
    // for exactly this: it arms THIS thread for the scope below.
    const auto loop = maya::arm_loop_for_tests();
    // FREEZE_CLOCK=1: pin the animation clock so spinners and shimmer render
    // the same frame every run (the UI snapshot test sets it).
    if (const char* f = std::getenv("FREEZE_CLOCK"); f && *f == '1')
        maya::testing::freeze_anim_clock(1000);

    // Install the theme as the LIVE one, not just pass it to render_tree.
    // Style::to_sgr() resolves a slot through theme::live(); with none set
    // every cell comes out with an empty SGR -- correct behaviour, and a
    // monochrome wall here.
    // THEME=<scheme name> (or "native"); defaults to Srcery, what Ayush runs.
    const char* theme_name = std::getenv("THEME");
    if (!theme_name) theme_name = "Srcery";
    // SHAPE=<name> picks a maya::look shape (frames, rails, prompt); unset
    // is classic, so every existing fixture is unchanged.
    if (const char* sh = std::getenv("SHAPE")) maya::look::set_shape(sh);
    // ACTIVITY=<name> picks the thinking animation. Unset pins the tape:
    // the default is random, and fixtures must not depend on a pick.
    maya::look::set_thinking(std::getenv("ACTIVITY") ? std::getenv("ACTIVITY") : "tape");
#if MAYA_OS_LINUX
    // The Sandbox pane previews the posture against the host's probed
    // capabilities, so the same fixture read "strong via netns" on a
    // workstation and "partial via policy-only" on a CI runner without user
    // namespaces. Pin a fixed host so the snapshot is the same everywhere:
    // every namespace, seccomp and landlock, but cgroups NOT usable. With
    // cgroups usable, claybin's compile() creates a real cgroup and reports
    // on whether that worked on this machine, which no pin can fix.
    {
        ::clay::HostCapabilities h;
        h.user_namespaces = h.mount_namespaces = h.pid_namespaces = true;
        h.net_namespaces = h.uts_namespaces = h.ipc_namespaces = true;
        h.cgroup_namespaces = h.seccomp = h.seccomp_user_notif = true;
        h.cgroups = ::clay::cgroup::Availability::unusable;
        h.landlock_abi = 6;
        h.no_new_privs = h.kvm = true;
        agentty::tools::util::sandbox::claybin_backend::pin_host_for_preview(h);
    }
#endif
    // TERM_BG / TERM_FG=RRGGBB stand in for what a real terminal answers to
    // the startup colour probe, so native can be checked without one.
    auto hex = [](const char* s, maya::LitColor& out) {
        if (!s || std::strlen(s) != 6) return false;
        const unsigned v = static_cast<unsigned>(std::strtoul(s, nullptr, 16));
        out = maya::LitColor::rgb(static_cast<uint8_t>(v >> 16),
                                  static_cast<uint8_t>(v >> 8),
                                  static_cast<uint8_t>(v));
        return true;
    };
    if (maya::LitColor fg = maya::LitColor::rgb(0, 0, 0), bg = fg;
        hex(std::getenv("TERM_FG"), fg) && hex(std::getenv("TERM_BG"), bg))
        maya::theme::set_terminal_colors(fg, bg);
    // TERM_PALETTE="RRGGBB,RRGGBB,..." (16 entries): the OSC 4 answers.
    if (const char* pal = std::getenv("TERM_PALETTE")) {
        std::string s{pal};
        int k = 0;
        for (std::size_t p = 0; p <= s.size() && k < 16;) {
            const auto e = s.find(',', p);
            const std::string one = s.substr(p, e == std::string::npos ? std::string::npos : e - p);
            if (maya::LitColor c = maya::LitColor::rgb(0, 0, 0); hex(one.c_str(), c))
                maya::theme::set_terminal_palette(k, c);
            ++k;
            if (e == std::string::npos) break;
            p = e + 1;
        }
    }
    const maya::Theme* th = ui_prefs::find_scheme(theme_name);
    ui_prefs::publish_theme(th ? *th : maya::theme::native);

    int cols = 92;
    if (const char* c = std::getenv("COLS")) {
        const int v = std::atoi(c);
        if (v >= 40 && v <= 400) cols = v;
    }
    std::string corpus = "tests/fixtures/tool_corpus.json";
    if (const char* p = std::getenv("TOOL_CORPUS")) corpus = p;

    std::vector<std::string> want;
    std::string kind_filter;
    bool list_only = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--list") list_only = true;
        else if (a == "--running") g_running = true;
        else if (a == "--ask") g_ask = true;
        else if (a == "--chrome") { render_chrome(cols); return 0; }
        else if (a == "--reasoning") { render_reasoning(cols); return 0; }
        else if (a == "--prose") { render_prose(cols); return 0; }
        else if (a == "--welcome") { render_welcome(cols); return 0; }
        else if (a == "--question") { render_question(cols); return 0; }
        else if (a == "--panels") { render_panels(cols); return 0; }
        else if (a == "--all-panels") { render_all_panels(cols); return 0; }
        else if (a == "--agents") { render_agents(cols); return 0; }
        else if (a == "--run") { render_run(cols); return 0; }
        else if (a == "--viewer-agent") { render_viewer_agent(cols); return 0; }
        else if (a == "--bench-thinking") { bench_thinking(cols); return 0; }
        else if (a == "--activity") {
            // Every thinking-row style, each at three moments of a frozen
            // clock, so the snapshot pins motion as well as the look.
            static constexpr std::string_view kWords[] = {"pondering", "weighing", "tracing"};
            for (const auto& t : maya::look::kThinkings) {
                maya::look::set_thinking(t.name);
                // Random: three episodes, each its own pick, at one moment.
                if (t.pick_random) {
                    for (const std::uint64_t seed : {1ULL, 2ULL, 3ULL}) {
                        maya::testing::freeze_anim_clock(2950);
                        maya::ActivityIndicator::Config ind;
                        ind.edge_color = maya::Color::slot(maya::ThemeSlot::Accent);
                        ind.words.assign(std::begin(kWords), std::end(kWords));
                        ind.detail = "3.4s";
                        ind.seed = seed;
                        emit_element("random \xc2\xb7 episode " + std::to_string(seed) + " \xe2\x86\x92 "
                                         + std::string{maya::look::thinking_for(seed).name},
                                     maya::ActivityIndicator{ind}.build(), cols);
                    }
                    continue;
                }
                for (const std::int64_t at : {1200LL, 2950LL, 4400LL}) {
                    maya::testing::freeze_anim_clock(at);
                    maya::ActivityIndicator::Config ind;
                    ind.edge_color = maya::Color::slot(maya::ThemeSlot::Accent);
                    ind.words.assign(std::begin(kWords), std::end(kWords));
                    ind.detail = "3.4s";
                    emit_element(std::string{t.name} + " @" + std::to_string(at) + "ms",
                                 maya::ActivityIndicator{ind}.build(), cols);
                }
            }
            return 0;
        }
        else if (a == "--viewer") {
            std::vector<std::string> w; std::string k;
            for (int j = i + 1; j < argc; ++j) {
                const std::string b = argv[j];
                if (b == "--kind" && j + 1 < argc) k = argv[++j]; else w.push_back(b);
            }
            render_viewer(cols, w, k);
            return 0;
        }
        else if (a == "--kind" && i + 1 < argc) kind_filter = argv[++i];
        else want.push_back(a);
    }

    const auto cases = load_corpus(corpus);
    if (cases.empty()) return 1;

    if (list_only) {
        std::printf("%-18s %-8s %9s\n", "tool", "kind", "bytes");
        for (const auto& c : cases)
            std::printf("%-18s %-8s %9zu\n", c.tool.c_str(), c.kind.c_str(),
                        c.output.size());
        std::printf("\n%zu cases\n", cases.size());
        return 0;
    }

    int shown = 0;
    for (const auto& c : cases) {
        if (!kind_filter.empty() && c.kind != kind_filter) continue;
        if (!want.empty()) {
            bool hit = false;
            for (const auto& w : want)
                if (c.tool.find(w) != std::string::npos) hit = true;
            if (!hit) continue;
        }
        render_case(c, cols);
        ++shown;
    }
    std::printf("\n\x1b[2m%d case%s\x1b[0m\n", shown, shown == 1 ? "" : "s");
    return 0;
}
