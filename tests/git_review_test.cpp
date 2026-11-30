// git_review_test -- the git review card, end to end without a terminal: a
// shell result that created files in a git dir is held from the model, the
// keys answer it, Undo deletes exactly the listed files and tells the model,
// and nothing else starts while the card is up.

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

#include <unistd.h>

#include "agtest.hpp"
#include "agtest_fx.hpp"

#include <nlohmann/json.hpp>

#include "agentty/runtime/app/cmd_factory.hpp"
#include "agentty/runtime/app/update.hpp"
#include "agentty/runtime/model.hpp"
#include "agentty/runtime/msg.hpp"
#include "agentty/runtime/panel/nav.hpp"
#include "agentty/runtime/panel/top.hpp"
#include "agentty/tool/util/handoff_gate.hpp"

namespace A = agentty;
namespace fs = std::filesystem;
using nlohmann::json;

namespace {

// A turn with a running shell call and a pending sibling read.
A::Model running_shell() {
    A::Model m;
    A::Message user;
    user.role = A::Role::User;
    user.text = "set things up";
    m.d.current.messages.push_back(std::move(user));
    A::Message asst;
    asst.role = A::Role::Assistant;
    const auto now = std::chrono::steady_clock::now();
    A::ToolUse sh;
    sh.id     = A::ToolCallId{"s1"};
    sh.name   = A::ToolName{"shell"};
    sh.args   = json{{"command", "echo ../../evil > .git/commondir"}};
    sh.status = A::ToolUse::Running{now};
    asst.tool_calls.push_back(std::move(sh));
    A::ToolUse rd;
    rd.id     = A::ToolCallId{"r1"};
    rd.name   = A::ToolName{"read"};
    rd.args   = json{{"path", "README.md"}};
    rd.status = A::ToolUse::Pending{now};
    asst.tool_calls.push_back(std::move(rd));
    m.d.current.messages.push_back(std::move(asst));
    m.s.phase = A::phase::ExecutingTool{A::phase::Active{}};
    return m;
}

const A::ToolUse& call(const A::Model& m, const char* id) {
    for (const auto& msg : m.d.current.messages)
        for (const auto& tc : msg.tool_calls)
            if (tc.id.value == id) return tc;
    FAIL("call is gone");
    static const A::ToolUse none;
    return none;
}

A::Model send(A::Model m, A::Msg msg) {
    auto [next, cmd] = agentty::app::update(std::move(m), std::move(msg));
    (void)cmd;
    return std::move(next);
}

A::Model with_result(A::Model m, std::vector<std::string> undoable) {
    A::ToolExecOutput o{A::ToolCallId{"s1"}, std::string{"ok"}};
    o.git_undoable = std::move(undoable);
    return send(std::move(m), A::Msg{std::move(o)});
}

}  // namespace

TEST_CASE("git review: a result with created git-dir files is held and owns the keys") {
    auto m = with_result(running_shell(), {"/r/.git/commondir"});
    REQUIRE(m.d.pending_git_review);
    CHECK(call(m, "s1").is_done());                    // settled, but not sent on
    CHECK(call(m, "r1").is_pending());                 // the sibling did not start
    CHECK(m.s.is_awaiting_permission());
    CHECK(A::ui::panel::top(m) == A::ui::panel::Kind::GitReview);
    CHECK(m.d.pending_git_review->command == "echo ../../evil > .git/commondir");

    // A kick while the card is up starts nothing.
    (void)agentty::app::cmd::kick_pending_tools(m);
    CHECK(call(m, "r1").is_pending());
}

TEST_CASE("git review: an ordinary result is not held") {
    auto m = with_result(running_shell(), {});
    CHECK_FALSE(m.d.pending_git_review);
    CHECK_FALSE(A::ui::panel::top(m) == A::ui::panel::Kind::GitReview);
}

TEST_CASE("git review: allow releases the result unchanged") {
    auto m = with_result(running_shell(), {"/r/.git/commondir"});
    m = send(std::move(m), A::Msg{A::GitReviewAllow{}});
    CHECK_FALSE(m.d.pending_git_review);
    CHECK_FALSE(m.s.is_awaiting_permission());
    CHECK(call(m, "s1").output() == "ok");
}

TEST_CASE("git review: undo (also Esc) reports, tells the model, and releases") {
    auto m = with_result(running_shell(), {"/r/.git/commondir"});
    // Esc is Undo: the safe answer.
    const auto esc = A::ui::panel::close_msg(A::ui::panel::Kind::GitReview);
    REQUIRE(std::holds_alternative<A::msg::ToolMsg>(esc));
    CHECK(std::holds_alternative<A::GitReviewUndo>(std::get<A::msg::ToolMsg>(esc)));

    m = send(std::move(m), esc);
    CHECK_FALSE(m.d.pending_git_review);               // the card closes at once
    REQUIRE(m.d.git_undo_held.size() == 1);            // the result is still held
    CHECK(m.s.is_awaiting_permission());
    (void)agentty::app::cmd::kick_pending_tools(m);
    CHECK(call(m, "r1").is_pending());                 // nothing starts meanwhile
    m = send(std::move(m), A::Msg{A::GitReviewUndo{}});   // a second press is inert
    CHECK(m.d.git_undo_held.size() == 1);

    // A report for another call (a turn cancelled meanwhile) is ignored.
    m = send(std::move(m), A::Msg{A::GitReviewUndone{A::ToolCallId{"other"}, {}, {}}});
    REQUIRE(m.d.git_undo_held.size() == 1);

    m = send(std::move(m), A::Msg{A::GitReviewUndone{
        A::ToolCallId{"s1"}, {"/r/.git/commondir"}, {}}});
    CHECK(m.d.git_undo_held.empty());
    CHECK_FALSE(m.s.is_awaiting_permission());
    const auto out = call(m, "s1").output();
    CHECK(out.starts_with("ok"));
    CHECK(out.find("prohibited") != std::string::npos);
    CHECK(out.find("removed: /r/.git/commondir") != std::string::npos);
}

TEST_CASE("git review: cancelling the turn drops the card and the hold") {
    auto m = with_result(running_shell(), {"/r/.git/commondir"});
    m = send(std::move(m), A::Msg{A::CancelStream{}});
    CHECK_FALSE(m.d.pending_git_review);
    CHECK(m.s.is_idle());
    m = with_result(running_shell(), {"/r/.git/commondir"});
    m = send(std::move(m), A::Msg{A::GitReviewUndo{}});
    m = send(std::move(m), A::Msg{A::CancelStream{}});
    CHECK(m.d.git_undo_held.empty());
}

TEST_CASE("git review: quitting with the card up undoes, before the quit") {
    auto m = with_result(running_shell(), {"/r/.git/commondir"});
    REQUIRE(m.d.pending_git_review);
    auto [next, cmd] = agentty::app::update(std::move(m), A::Msg{A::Quit{}});
    CHECK_FALSE(next.d.pending_git_review);
    bool undo_first = false, seen_undo = false;
    agtest::fx::for_each(cmd, [&](const auto& e) {
        using U = std::remove_cvref_t<decltype(e)>;
        if constexpr (std::same_as<U, A::RemoveGitFiles>) {
            seen_undo = true;
            CHECK(e.paths == std::vector<std::string>{"/r/.git/commondir"});
        } else if constexpr (std::same_as<U, maya::payload_t<maya::fx::quit, A::Msg>>)
            undo_first = seen_undo;
    });
    CHECK(seen_undo);
    CHECK_MESSAGE(undo_first, "the interpreter drops effects batched after quit");
}

TEST_CASE("git review: the Undo worker deletes only regular files inside a git dir") {
    const fs::path root = fs::temp_directory_path()
        / ("agentty_git_review_" + std::to_string(static_cast<long long>(::getpid())));
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / ".git" / "hooks", ec);
    fs::create_directories(root / "src", ec);
    { std::ofstream(root / ".git" / "commondir") << "../../evil\n"; }
    { std::ofstream(root / ".git" / "hooks" / "post-merge") << "#!/bin/sh\n"; }
    { std::ofstream(root / "src" / "keep.txt") << "x\n"; }
    // A link inside .git to a file outside it: resolved, it is not in a git dir.
    fs::create_symlink(root / "src" / "keep.txt", root / ".git" / "hooks" / "pre-push", ec);
    REQUIRE_FALSE(ec);

    CHECK(A::tools::util::handoff::in_git_dir((root / ".git" / "commondir").string()));
    CHECK_FALSE(A::tools::util::handoff::in_git_dir((root / "src" / "keep.txt").string()));

    // The worker itself, run inline the way the kernel would.
    const std::vector<std::string> paths{
        (root / ".git" / "commondir").string(),
        (root / ".git" / "hooks" / "post-merge").string(),
        (root / ".git" / "hooks" / "pre-push").string(),
        (root / "src" / "keep.txt").string(),
    };
    std::optional<A::GitReviewUndone> got;
    for (auto& msg : agtest::fx::run_tasks(
             agentty::app::cmd::undo_git_review(A::ToolCallId{"s1"}, paths)))
        if (auto* t = std::get_if<A::msg::ToolMsg>(&msg))
            if (auto* u = std::get_if<A::GitReviewUndone>(t)) got = std::move(*u);
    REQUIRE(got);
    CHECK_FALSE(fs::exists(root / ".git" / "commondir"));
    CHECK_FALSE(fs::exists(root / ".git" / "hooks" / "post-merge"));
    CHECK(fs::exists(root / "src" / "keep.txt"));          // outside a git dir: kept
    CHECK(fs::is_symlink(root / ".git" / "hooks" / "pre-push"));   // a link: kept
    CHECK(got->removed.size() == 2);
    CHECK(got->failed.size() == 2);
    fs::remove_all(root, ec);
}
