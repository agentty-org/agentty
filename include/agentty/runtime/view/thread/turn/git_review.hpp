#pragma once
// The git review card: a shell call created files inside a git dir (a hook, a
// commondir), and its result is held until the user allows or undoes them.
// Drawn inline below the live turn, where the permission prompt goes.
#include <maya/element/element.hpp>

#include <string>
#include <vector>

namespace agentty::ui {

[[nodiscard]] maya::Element git_review_card(const std::string& command,
                                            const std::vector<std::string>& paths);

} // namespace agentty::ui
