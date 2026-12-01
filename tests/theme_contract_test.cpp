// theme_contract_test — every built-in scheme, completed, keeps the promises
// the theming system makes: ink reads on every surface it is drawn on, diff
// ink reads on its band, syntax roles read on code backgrounds, muted is
// quieter than text, diffs stay green-ish / red-ish in the scheme's own hues,
// and completing is idempotent (so per-frame publishing stays a no-op).

#include "agtest.hpp"

#include <cmath>
#include <cstring>
#include <string>

#include <maya/style/oklab.hpp>
#include <maya/style/schemes.hpp>
#include <maya/style/theme.hpp>

using namespace maya;
namespace ok = maya::oklab;

TEST_CASE("theme contract: every scheme's completed colours read where they are drawn") {
    int schemes = 0;
    for (const auto& s : theme::schemes) {
        const Theme t = theme::complete_theme(*s.theme);
        if (!t.background.has_channels()) continue;
        ++schemes;
        struct Pair { const char* role; LitColor fg, bg; double min; };
        const Pair pairs[] = {
            {"text on background", t.text, t.background, 4.5},
            {"text on raised", t.text, t.raised, 4.5},
            {"link on background", t.link, t.background, 4.5},
            {"error on background", t.error, t.background, 4.5},
            {"success on background", t.success, t.background, 4.5},
            {"muted on background", t.muted, t.background, 3.0},
            {"added ink on its band", t.diff_added_text, t.diff_added, 4.5},
            {"removed ink on its band", t.diff_removed_text, t.diff_removed, 4.5},
            {"changed ink on its band", t.diff_changed_text, t.diff_changed, 4.5},
            {"added accent on background", t.diff_added_strong, t.background, 3.0},
            {"removed accent on background", t.diff_removed_strong, t.background, 3.0},
            {"keyword", t.syn_keyword, t.background, 4.5},
            {"function on raised", t.syn_function, t.raised, 4.5},
            {"type", t.syn_type, t.background, 4.5},
            {"string", t.syn_string, t.background, 4.5},
            {"number", t.syn_number, t.background, 4.5},
            {"operator", t.syn_operator, t.background, 4.5},
            {"comment", t.syn_comment, t.background, 3.0},
        };
        for (const auto& p : pairs) {
            const double cr = ok::contrast(p.fg, p.bg);
            CHECK_MESSAGE(cr + 1e-6 >= p.min,
                          (std::string{s.name} + ": " + p.role + " is " + std::to_string(cr)));
        }
        // Muted is quieter than text: it sits between text and canvas.
        CHECK_MESSAGE(ok::contrast(t.muted, t.background) < ok::contrast(t.text, t.background),
                      (std::string{s.name} + ": muted is louder than text"));
        // Idempotent, so publishing the same scheme every frame is a no-op.
        const Theme again = theme::complete_theme(t);
        CHECK_MESSAGE(std::memcmp(&again, &t, sizeof(Theme)) == 0,
                      (std::string{s.name} + ": completing twice changed it"));
    }
    CHECK(schemes > 600);
}

TEST_CASE("theme contract: diff bands keep the scheme's own green and red") {
    for (const char* name : {"Dracula", "Gruvbox Dark", "Catppuccin Mocha", "Atom One Light"}) {
        const Theme* src = nullptr;
        for (const auto& s : theme::schemes)
            if (std::string_view{s.name} == name) src = s.theme;
        REQUIRE(src != nullptr);
        const Theme t = theme::complete_theme(*src);
        // The band is a wash of the scheme's success / error over its canvas:
        // closer in hue to that colour than to the other one.
        auto hue = [](LitColor c) { return ok::to_lch(ok::to_lab(c)).h; };
        auto dist = [](double a, double b) {
            double d = std::fabs(a - b);
            return d > 3.14159265 ? 2 * 3.14159265 - d : d;
        };
        CHECK_MESSAGE(dist(hue(t.diff_added), hue(t.success)) < dist(hue(t.diff_added), hue(t.error)), name);
        CHECK_MESSAGE(dist(hue(t.diff_removed), hue(t.error)) < dist(hue(t.diff_removed), hue(t.success)), name);
    }
}

TEST_CASE("theme contract: hue-tinted surfaces keep the theme's text readable") {
    // Tool panels, header bands, wells, card fills, search hits and the
    // selection wash are tinted toward a hue AT PAINT (theme::tinted). The
    // tint must back off rather than cost legibility: on every scheme, for
    // every hue a card can take and every strength we use, text keeps the
    // contrast it had on the untinted surface (or 4.5:1, whichever is lower).
    const ThemeSlot hues[] = {ThemeSlot::Accent, ThemeSlot::Primary, ThemeSlot::Info,
                              ThemeSlot::Link, ThemeSlot::Warning, ThemeSlot::Error,
                              ThemeSlot::Success, ThemeSlot::Text};
    const double strengths[] = {0.04, 0.06, 0.11, 0.16, 0.22, 0.30};
    int checked = 0;
    for (const auto& s : theme::schemes) {
        const Theme t = theme::complete_theme(*s.theme);
        if (!t.background.has_channels()) continue;
        theme::set_live(t);
        for (ThemeSlot h : hues)
            for (double k : strengths) {
                const auto c = theme::tinted(Color::slot(ThemeSlot::Background), Color::slot(h), k);
                REQUIRE(c.has_value());
                const LitColor surf = t.resolve(*c);
                const double need = std::min(4.5, ok::contrast(t.text, t.background));
                CHECK_MESSAGE(ok::contrast(t.text, surf) + 1e-6 >= need,
                              (std::string{s.name} + " tint toward " +
                               std::string{slot_field_name(h)} + " at " + std::to_string(k)));
                ++checked;
            }
    }
    theme::set_live(theme::native);
    CHECK(checked > 25000);
}

TEST_CASE("theme contract: native keeps the terminal's own palette") {
    const Theme t = theme::complete_theme(theme::native);
    for (std::size_t i = 0; i < kThemeSlotCount; ++i) {
        const LitColor c = t.resolve(Color::slot(static_cast<ThemeSlot>(i)));
        CHECK_MESSAGE(c.kind() != ColorKind::Rgb, std::string{slot_field_name(static_cast<ThemeSlot>(i))});
    }
}

TEST_CASE("oklab: a mix keeps hue, contrast lifting reaches its target") {
    const LitColor blue = LitColor::rgb(0x20, 0x40, 0xff), dark = LitColor::rgb(0x10, 0x10, 0x14);
    const LitColor m = ok::mix(dark, blue, 0.5);
    const double h_blue = ok::to_lch(ok::to_lab(blue)).h, h_mid = ok::to_lch(ok::to_lab(m)).h;
    CHECK(std::fabs(h_blue - h_mid) < 0.12);   // sRGB drifts toward purple; OKLab doesn't
    const LitColor lifted = ok::ensure_contrast(LitColor::rgb(0x30, 0x30, 0x80), {dark}, 4.5);
    CHECK(ok::contrast(lifted, dark) >= 4.5);
    const LitColor light_bg = LitColor::rgb(0xfa, 0xfa, 0xfa);
    const LitColor darkened = ok::ensure_contrast(LitColor::rgb(0xff, 0xd0, 0x40), {light_bg}, 4.5);
    CHECK(ok::contrast(darkened, light_bg) >= 4.5);
}

namespace {
// The startup probe's answers, set for one test and always cleared after.
struct TerminalAnswer {
    TerminalAnswer(LitColor fg, LitColor bg, std::initializer_list<std::pair<int, LitColor>> pal) {
        theme::clear_terminal_colors();
        theme::set_terminal_colors(fg, bg);
        for (auto [k, c] : pal) theme::set_terminal_palette(k, c);
    }
    ~TerminalAnswer() { theme::clear_terminal_colors(); }
};
LitColor hexc(unsigned v) { return LitColor::rgb((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff); }
}  // namespace

TEST_CASE("theme contract: native lifts palette inks that vanish on the terminal's background") {
    // Kitty's "Neon Dusk": bright-black #383150 on #141221 is 1.5:1.
    const LitColor bg = hexc(0x141221), fg = hexc(0xe6e1f7);
    const TerminalAnswer ans{fg, bg, {{1, hexc(0xff5c7a)}, {2, hexc(0x6ef2a8)}, {3, hexc(0xffd36e)},
                                      {4, hexc(0x4fd6ff)}, {5, hexc(0xa77bff)}, {6, hexc(0x3ff0d4)},
                                      {8, hexc(0x383150)}, {12, hexc(0x4fd6ff)}, {13, hexc(0xa77bff)}, {14, hexc(0x3ff0d4)}}};
    const Theme t = theme::completed(theme::native);

    // Muted and placeholder become real RGB that reads on the canvas and on
    // a card a step toward the ink, and stays quieter than the text.
    for (LitColor c : {t.muted, t.placeholder}) {
        REQUIRE(c.has_channels());
        CHECK(ok::contrast(c, bg) >= theme::kQuietContrast - 0.01);
        CHECK(ok::contrast(c, ok::mix(bg, fg, 0.12)) >= theme::kQuietContrast - 0.01);
        CHECK(ok::contrast(c, bg) < ok::contrast(fg, bg));
    }
    // ...which is what lets a card tint at all: before, tinted() returned
    // the bare background and every filled panel disappeared.
    theme::set_live(t);
    const auto card = theme::tinted(Color::slot(ThemeSlot::Background), Color::slot(ThemeSlot::Accent), 0.11);
    REQUIRE(card.has_value());
    const auto card_lit = LitColor::try_literal(*card);
    REQUIRE(card_lit.has_value());
    CHECK(ok::contrast(*card_lit, bg) > 1.05);
    theme::set_live(theme::native);

    // The border reaches its (gentler) structural floor.
    REQUIRE(t.border.has_channels());
    CHECK(ok::contrast(t.border, bg) >= 1.99);
    // Entries that already read keep their palette NAME, and text and
    // background stay the terminal's own default pair.
    CHECK(t.error.kind() == ColorKind::Named);
    CHECK(t.success.kind() == ColorKind::Named);
    CHECK(t.info.kind() == ColorKind::Named);
    CHECK(t.text.kind() == ColorKind::Default);
    CHECK(t.background.kind() == ColorKind::Default);
    // Idempotent, so per-frame publishing stays a no-op.
    CHECK(theme::complete_theme(t) == t);
}

TEST_CASE("theme contract: native keeps a palette that already reads, and an unmeasured one") {
    {   // A sane dark palette: nothing to fix, nothing replaced.
        const TerminalAnswer ans{hexc(0xd0d0d0), hexc(0x1c1c1c),
                                 {{1, hexc(0xff6060)}, {4, hexc(0x6fa8ff)}, {8, hexc(0x8a8a8a)}}};
        const Theme t = theme::completed(theme::native);
        CHECK(t.muted == theme::native.muted);
        CHECK(t.border == theme::native.border);
        CHECK(t.error == theme::native.error);
    }
    {   // Background known but bright-black never answered: stay named.
        const TerminalAnswer ans{hexc(0xe6e1f7), hexc(0x141221), {}};
        const Theme t = theme::completed(theme::native);
        CHECK(t.muted == theme::native.muted);
    }
    {   // A hue the palette made too dark to read on black is lifted --
        // same hue, enough lightness -- while its neighbours stay named.
        const TerminalAnswer dark{hexc(0xffffff), hexc(0x000000),
                                  {{1, hexc(0x5a0000)}, {2, hexc(0x00cd00)}}};
        const Theme d = theme::completed(theme::native);
        if (theme::native.error == Color::red()) {
            REQUIRE(d.error.has_channels());
            CHECK(ok::contrast(d.error, hexc(0x000000)) >= 2.99);
            CHECK(d.error.r() > d.error.g());   // still red
        }
        if (theme::native.success == Color::green()) CHECK(d.success == theme::native.success);
    }
    {   // Bright-black as loud as the text on a light canvas: pulled back to quiet.
        const TerminalAnswer light{hexc(0x2a2c33), hexc(0xfafafa), {{8, hexc(0x000000)}}};
        const Theme t = theme::completed(theme::native);
        REQUIRE(t.muted.has_channels());
        CHECK(ok::contrast(t.muted, hexc(0xfafafa)) < ok::contrast(hexc(0x2a2c33), hexc(0xfafafa)));
        CHECK(ok::contrast(t.muted, hexc(0xfafafa)) >= theme::kQuietContrast - 0.01);
    }
    // No answer at all: native exactly as authored (plus the derived block).
    theme::clear_terminal_colors();
    const Theme t = theme::completed(theme::native);
    CHECK(t.muted == theme::native.muted);
    CHECK(t.border == theme::native.border);
}
