// The git review card. Built from the same maya pieces as the Permission
// widget (rows in a bordered, titled frame), because that widget's hints are
// fixed to allow/deny and this card's answers are allow/undo.

#include "agentty/runtime/view/thread/turn/git_review.hpp"

#include <utility>

#include <maya/dsl.hpp>
#include <maya/style/border.hpp>
#include <maya/style/style.hpp>
#include <maya/style/theme.hpp>
#include <maya/widget/agentty/look.hpp>

namespace agentty::ui {

namespace {

[[nodiscard]] maya::Element line(std::string s, maya::Style st = {}) {
    return maya::Element{maya::TextElement{.content = std::move(s), .style = st}};
}

} // namespace

maya::Element git_review_card(const std::string& command,
                              const std::vector<std::string>& paths) {
    using namespace maya;
    const Color accent = Color::slot(ThemeSlot::Error);
    const Style muted = Style{}.with_fg(Color::slot(ThemeSlot::Muted));
    std::vector<Element> rows;

    rows.push_back(line("A shell command created files inside a git directory. Git runs "
                        "what is there outside the sandbox, so the result is held from "
                        "the agent until you answer.",
                        Style{}.with_fg(Color::slot(ThemeSlot::Text))));
    if (!command.empty()) {
        rows.push_back(line(""));
        rows.push_back(line("$ " + command, muted));
    }
    rows.push_back(line(""));
    for (const auto& p : paths) rows.push_back(line("  + " + p));
    rows.push_back(line(""));

    {
        // Same hint shape as the permission card: key in its colour, label after.
        std::string content;
        std::vector<StyledRun> runs;
        const auto hint = [&](std::string_view key, std::string_view label, Color c) {
            if (!content.empty()) content += "   ";
            const std::size_t k0 = content.size();
            content += "[" + std::string{key} + "]";
            runs.push_back(StyledRun{k0, content.size() - k0, Style{}.with_fg(c).with_bold()});
            const std::size_t l0 = content.size();
            content += " " + std::string{label};
            runs.push_back(StyledRun{l0, content.size() - l0, muted});
        };
        hint("u", "undo: delete these files, tell the agent", Color::slot(ThemeSlot::Success));
        hint("a", "allow: keep them", Color::slot(ThemeSlot::Warning));
        rows.push_back(Element{TextElement{.content = std::move(content), .style = {},
                                           .wrap = TextWrap::NoWrap, .runs = std::move(runs)}});
    }

    return (dsl::v(std::move(rows))
        | dsl::border(look::shape().frame)
        | dsl::bcolor(accent)
        | dsl::btext(" git outside the wire tools ", BorderTextPos::Top, BorderTextAlign::Start)
        | dsl::padding(0, 1, 0, 1)).build();
}

} // namespace agentty::ui
