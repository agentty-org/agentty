// The git review card, handed to maya's Permission widget: its [y] allow and
// [n] deny are this card's allow and undo. All drawing is in maya
// (widget/agentty/permission.hpp).

#include "agentty/runtime/view/thread/turn/git_review.hpp"

#include <utility>

#include <maya/widget/agentty/permission.hpp>

namespace agentty::ui {

maya::Element git_review_card(const std::string& command,
                              const std::vector<std::string>& paths) {
    maya::Permission::Config cfg;
    cfg.tool_name = "shell";
    cfg.verb = "created files in a git directory";
    std::string desc = command.empty() ? std::string{} : "$ " + command + "\n";
    for (const auto& p : paths) desc += "+ " + p + "\n";
    if (!desc.empty()) desc.pop_back();
    cfg.description = std::move(desc);
    cfg.note = "git runs these outside the sandbox; the agent waits for your answer. "
               "n (or Esc) deletes them and tells the agent, y keeps them.";
    return maya::Permission{std::move(cfg)}.build();
}

} // namespace agentty::ui
