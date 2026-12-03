// thinking_styles_test - the thinking-row styles (maya look::kThinkings) as
// the activity row uses them: what `random` may pick, and that every style
// stays one row within its width at any moment.

#include "agtest.hpp"

#include <maya/core/anim_clock.hpp>
#include <maya/element/text.hpp>
#include <maya/widget/agentty/thinking.hpp>

#include <cstdint>
#include <set>
#include <string>
#include <string_view>

namespace look = maya::look;

namespace {

// Restores the user's choice, so a failing check can't leak a style into
// the next test case.
struct ThinkingGuard {
    ~ThinkingGuard() { look::set_thinking(""); }
};

// The plain styles: there to be picked on purpose, never by random.
constexpr std::string_view kSimple[] = {
    "spinner", "dots", "shimmer", "scanner", "flow", "typewriter", "quiet",
};

[[nodiscard]] bool is_simple_name(std::string_view n) {
    for (auto s : kSimple)
        if (s == n) return true;
    return false;
}

} // namespace

TEST_CASE("the simple styles are flagged simple, and only they are") {
    for (const auto& t : look::kThinkings) {
        if (t.pick_random) continue;
        check(t.simple == is_simple_name(t.name),
              std::string{t.name} + (t.simple ? " is flagged simple" : " is not flagged simple"));
    }
}

TEST_CASE("random never lands on a simple style, and reaches every other one") {
    ThinkingGuard guard;
    look::set_thinking("random");
    std::set<std::string_view> seen;
    for (std::uint64_t seed = 0; seed < 20'000; ++seed) {
        const auto& t = look::thinking_for(seed);
        check(!t.pick_random, "random resolved to itself");
        check(!t.simple, "random picked simple style " + std::string{t.name});
        seen.insert(t.name);
    }
    for (const auto& t : look::kThinkings)
        if (!t.pick_random && !t.simple)
            check(seen.contains(t.name), "random never picked " + std::string{t.name});
}

TEST_CASE("a chosen style is used as chosen, simple ones included") {
    ThinkingGuard guard;
    for (const auto& t : look::kThinkings) {
        if (t.pick_random) continue;
        look::set_thinking(t.name);
        check(look::thinking_for(7).name == t.name, "choosing " + std::string{t.name});
    }
}

// Every drawn style, at widths from cramped to wide and over half a minute
// of clock: one row, never wider than given, never empty. Catches an art
// loop that writes past its strip or a frame that draws nothing.
TEST_CASE("every style draws one row within its width at every moment") {
    for (const auto& t : look::kThinkings) {
        if (t.draw == nullptr) continue;   // random and the tape are ActivityIndicator's
        for (const int width : {0, 4, 12, 24, 40, 60, 120}) {
            for (std::int64_t ms = 0; ms < 30'000; ms += 173) {
                const look::ThinkingFrame f{.now_ms = ms, .width = width,
                                            .accent = maya::Color::slot(maya::ThemeSlot::Accent),
                                            .word = "pondering", .detail = "3.4s"};
                const maya::Element e = t.draw(f);
                const auto* text = std::get_if<maya::TextElement>(&e.inner);
                if (!text) { check(false, std::string{t.name} + " drew something other than one text row"); return; }
                const int w = maya::string_width(text->content);
                if (text->content.find('\n') != std::string::npos
                    || (width > 0 && (w > width || w == 0))) {
                    check(false, std::string{t.name} + " at width " + std::to_string(width) + ", "
                                     + std::to_string(ms) + "ms drew " + std::to_string(w) + " cols: "
                                     + text->content);
                    return;
                }
            }
        }
    }
}
