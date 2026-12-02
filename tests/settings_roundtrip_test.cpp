// settings_roundtrip_test -- every user-visible setting survives a save and a
// reload, through the REAL settings.json path.
//
// The report was "settings don't seem to apply and persist, like scrollback".
// The appearance reducer, the form projection and the field mapping were all
// individually fine on inspection, which is exactly why this is a test and not
// a reading: a setting can be correct in memory and still fail to come back,
// and the only way to know is to write it to disk and read it back.
//
// Each case moves a field OFF its default (a default is not written at all, so
// round-tripping the default proves nothing), saves, wipes in-process state,
// reloads, and compares.

#include "agtest.hpp"

#include "agentty/domain/ui_prefs.hpp"
#include "agentty/io/persistence.hpp"
#include "agentty/store/store.hpp"
#include "agentty/util/io.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;
namespace up = agentty::ui_prefs;
namespace persistence = agentty::persistence;

namespace {

// A private AGENTTY_HOME per case, so a stale settings.json from another test
// or from the developer's own install can never satisfy an assertion.
struct TmpHome {
    fs::path dir;
    explicit TmpHome(const char* tag) {
        dir = fs::temp_directory_path()
            / (std::string{"agentty-settings-rt-"} + tag + "-"
               + std::to_string(::getpid()));
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        ::setenv("AGENTTY_HOME", dir.c_str(), 1);
    }
    ~TmpHome() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

agentty::store::Settings save_and_reload(const agentty::store::Settings& s) {
    const auto io = ::agentty::IoAccess::grant();
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, s);
    });
    return persistence::load_settings(io);
}

}  // namespace

TEST_CASE("settings round-trip: every appearance pref survives a reload") {
    TmpHome home{"ui"};

    agentty::store::Settings s;
    // Every field moved OFF its default. A default is deliberately omitted
    // from settings.json, so a value equal to it round-trips trivially and
    // would prove nothing about the field it is supposed to cover.
    s.ui.theme            = "nord";
    s.ui.lang             = "de";
    s.ui.tier             = up::ColorTier::Ansi256;
    s.ui.polarity         = up::Polarity::Light;
    s.ui.density          = up::Density::Roomy;
    s.ui.prose_width      = 88;
    s.ui.compact_turns    = true;
    s.ui.thread_preview   = false;
    s.ui.foreign_sessions = false;
    s.ui.motion           = up::Motion::Reduced;
    s.ui.scrollback       = up::Scrollback::Small;
    s.ui.syntax           = false;
    s.ui.tool_output      = up::ToolOutput::Full;
    s.ui.thinking         = up::Thinking::Shown;
    s.ui.timestamps       = up::Timestamps::Relative;
    REQUIRE(s.ui != up::Prefs{});

    const auto back = save_and_reload(s);

    // Field by field, so a failure names the setting rather than "ui differs".
    CHECK(back.ui.theme            == s.ui.theme);
    CHECK(back.ui.lang             == s.ui.lang);
    CHECK(back.ui.tier             == s.ui.tier);
    CHECK(back.ui.polarity         == s.ui.polarity);
    CHECK(back.ui.density          == s.ui.density);
    CHECK(back.ui.prose_width      == s.ui.prose_width);
    CHECK(back.ui.compact_turns    == s.ui.compact_turns);
    CHECK(back.ui.thread_preview   == s.ui.thread_preview);
    CHECK(back.ui.foreign_sessions == s.ui.foreign_sessions);
    CHECK(back.ui.motion           == s.ui.motion);
    CHECK(back.ui.scrollback       == s.ui.scrollback);
    CHECK(back.ui.syntax           == s.ui.syntax);
    CHECK(back.ui.tool_output      == s.ui.tool_output);
    CHECK(back.ui.thinking         == s.ui.thinking);
    CHECK(back.ui.timestamps       == s.ui.timestamps);
    // And the whole struct, which catches a field added to Prefs later and
    // never wired into save or load.
    CHECK(back.ui == s.ui);
}

TEST_CASE("settings round-trip: commit attribution survives a reload") {
    TmpHome home{"attrib"};
    agentty::store::Settings s;
    REQUIRE_FALSE(s.commit_attribution);   // off unless asked for
    s.commit_attribution = true;
    CHECK(save_and_reload(s).commit_attribution);
    s.commit_attribution = false;
    CHECK_FALSE(save_and_reload(s).commit_attribution);
    REQUIRE_FALSE(s.keep_retrying);   // off unless asked for
    s.keep_retrying = true;
    CHECK(save_and_reload(s).keep_retrying);
}

TEST_CASE("settings round-trip: each scrollback level survives a reload") {
    // The reported field, every value -- including Full (0 rows) and Tiny,
    // the two ends of the enum where an off-by-one or a clamp would bite.
    for (auto lvl : {up::Scrollback::Tiny, up::Scrollback::Small,
                     up::Scrollback::Big, up::Scrollback::Full}) {
        TmpHome home{"sb"};
        agentty::store::Settings s;
        s.ui.scrollback = lvl;
        const auto back = save_and_reload(s);
        INFO("scrollback level " << static_cast<int>(lvl));
        CHECK(back.ui.scrollback == lvl);
    }
}

TEST_CASE("settings round-trip: one instance's save does not undo another's") {
    // Ayush runs several agentty sessions in tmux at once. Each process holds
    // its own in-memory Settings from startup and never re-reads the file,
    // and `ui` merges as ONE top-level key. So:
    //
    //   A and B both start with scrollback=Auto.
    //   A changes scrollback -> Small and saves.
    //   B changes something ELSE in `ui` (its theme) and saves.
    //
    // B's `ui` now differs from B's baseline (the theme), so the merge treats
    // the WHOLE block as B's edit -- and B's block still holds the
    // startup-era scrollback=Auto. A's change is silently reverted on disk.
    // That is "settings don't persist": they did, until a sibling saved.
    TmpHome home{"clobber"};
    const auto io = ::agentty::IoAccess::grant();

    // Both instances load the same starting file.
    agentty::store::Settings start;
    start.ui.theme = "nord";
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, start);
    });
    agentty::store::Settings a = persistence::load_settings(io);
    agentty::store::Settings b = a;        // B loaded the same bytes
    // Each instance remembers the file AS IT LOADED IT. One test process
    // has one baseline, so capture B's now and hand it back before B saves.
    std::string b_baseline;
    {
        std::ifstream f(home.dir / "settings.json");
        b_baseline.assign(std::istreambuf_iterator<char>(f), {});
    }

    // A changes scrollback.
    a.ui.scrollback = up::Scrollback::Small;
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, a);
    });
    REQUIRE(persistence::load_settings(io).ui.scrollback == up::Scrollback::Small);

    // B, never having seen A's edit, changes its theme. Restore B's view of
    // the world first: in a real second process this is simply its memory.
    persistence::debug_set_settings_baseline(b_baseline);
    b.ui.theme = "gruvbox";
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, b);
    });

    const auto disk = persistence::load_settings(io);
    CHECK(disk.ui.theme == "gruvbox");                  // B's edit landed
    CHECK(disk.ui.scrollback == up::Scrollback::Small);  // and A's survived
}

TEST_CASE("settings round-trip: resetting to defaults keeps a sibling's edit") {
    // The hole in the first per-field merge. When every ui field is default
    // the writer omits the WHOLE block, so the merge saw B as having dropped
    // every field -- "we changed it" -- and B's missing scrollback beat A's
    // Small. Absence means default, not "no opinion".
    TmpHome home{"reset"};
    const auto io = ::agentty::IoAccess::grant();

    agentty::store::Settings start;
    start.ui.theme = "nord";
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, start);
    });
    agentty::store::Settings a = persistence::load_settings(io);
    agentty::store::Settings b = a;
    std::string b_baseline;
    {
        std::ifstream f(home.dir / "settings.json");
        b_baseline.assign(std::istreambuf_iterator<char>(f), {});
    }

    a.ui.scrollback = up::Scrollback::Small;
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, a);
    });

    // B puts its theme back to the default -- its ui is now ALL defaults,
    // so it writes no ui block at all.
    persistence::debug_set_settings_baseline(b_baseline);
    b.ui.theme.clear();
    REQUIRE(b.ui == up::Prefs{});
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, b);
    });

    const auto disk = persistence::load_settings(io);
    CHECK(disk.ui.theme.empty());                        // B's reset landed
    CHECK(disk.ui.scrollback == up::Scrollback::Small);  // A's edit survived
}

TEST_CASE("settings round-trip: every ui field merges on its own") {
    // The merge needs a table of every ui field and its default. A field
    // missing from that table isn't merged; it just rides along with
    // whichever session's block gets written. So walk every field: A
    // changes only that field, B changes an unrelated one, and A's must
    // survive. Adding a field to Prefs without the table fails here.
    using Set = void (*)(up::Prefs&);
    struct Case { const char* name; Set set; };
    const Case cases[] = {
        {"theme",            [](up::Prefs& p) { p.theme = "nord"; }},
        {"lang",             [](up::Prefs& p) { p.lang = "de"; }},
        {"tier",             [](up::Prefs& p) { p.tier = up::ColorTier::Ansi256; }},
        {"polarity",         [](up::Prefs& p) { p.polarity = up::Polarity::Light; }},
        {"density",          [](up::Prefs& p) { p.density = up::Density::Roomy; }},
        {"prose_width",      [](up::Prefs& p) { p.prose_width = 88; }},
        {"compact_turns",    [](up::Prefs& p) { p.compact_turns = true; }},
        {"thread_preview",   [](up::Prefs& p) { p.thread_preview = false; }},
        {"foreign_sessions", [](up::Prefs& p) { p.foreign_sessions = false; }},
        {"motion",           [](up::Prefs& p) { p.motion = up::Motion::Reduced; }},
        {"scrollback",       [](up::Prefs& p) { p.scrollback = up::Scrollback::Small; }},
        {"syntax",           [](up::Prefs& p) { p.syntax = false; }},
        {"tool_output",      [](up::Prefs& p) { p.tool_output = up::ToolOutput::Full; }},
        {"thinking",         [](up::Prefs& p) { p.thinking = up::Thinking::Shown; }},
        {"timestamps",       [](up::Prefs& p) { p.timestamps = up::Timestamps::Relative; }},
    };
    // B always touches the same unrelated field. Timestamps for every case
    // but its own, where it falls back to motion.
    for (const auto& c : cases) {
        TmpHome home{"field"};
        const auto io = ::agentty::IoAccess::grant();
        agentty::store::Settings start = persistence::load_settings(io);
        maya::thread_root([&](const maya::unlocked& cap) {
            persistence::save_settings(io, cap, start);
        });
        agentty::store::Settings a = persistence::load_settings(io);
        agentty::store::Settings b = a;
        std::string b_baseline;
        {
            std::ifstream f(home.dir / "settings.json");
            if (f) b_baseline.assign(std::istreambuf_iterator<char>(f), {});
        }
        if (b_baseline.empty()) b_baseline = "{}";

        c.set(a.ui);
        const up::Prefs want = a.ui;
        maya::thread_root([&](const maya::unlocked& cap) {
            persistence::save_settings(io, cap, a);
        });

        persistence::debug_set_settings_baseline(b_baseline);
        if (std::string{c.name} == "timestamps") b.ui.motion = up::Motion::Off;
        else                                    b.ui.timestamps = up::Timestamps::Absolute;
        maya::thread_root([&](const maya::unlocked& cap) {
            persistence::save_settings(io, cap, b);
        });

        auto disk = persistence::load_settings(io).ui;
        // Undo B's unrelated edit, then the rest must be exactly A's.
        if (std::string{c.name} == "timestamps") disk.motion = want.motion;
        else                                    disk.timestamps = want.timestamps;
        INFO("field: " << std::string{c.name});
        CHECK(disk == want);
    }
}

TEST_CASE("settings round-trip: an all-default ui writes nothing and reads back default") {
    // Three places hold the ui defaults: the Prefs struct, the loader's
    // fallbacks, and the merge's table. If they drift, a default is read
    // back as a choice (or the reverse) and the merge misjudges what a
    // session changed. A pristine Prefs must round-trip to itself and must
    // not produce a `ui` block at all.
    TmpHome home{"defaults"};
    agentty::store::Settings s;
    REQUIRE(s.ui == up::Prefs{});
    const auto back = save_and_reload(s);
    CHECK(back.ui == up::Prefs{});

    std::ifstream f(home.dir / "settings.json");
    REQUIRE(f.good());
    const std::string text{std::istreambuf_iterator<char>(f), {}};
    INFO(text);
    CHECK(text.find("\"ui\"") == std::string::npos);
}

TEST_CASE("settings round-trip: merge default table matches Prefs") {
    // The merge fills absent ui fields from its own table. If that table
    // disagrees with a Prefs default, a sibling that reset a field to its
    // real default looks like it chose some other value, and the merge
    // misjudges who changed what. Check it directly: a sibling resets each
    // field to its Prefs default while we hold a non-default for a DIFFERENT
    // field; the reset must land.
    TmpHome home{"table"};
    const auto io = ::agentty::IoAccess::grant();

    // Start with every field off its default, so each one has somewhere to
    // reset FROM.
    agentty::store::Settings start;
    start.ui.theme = "nord";   start.ui.lang = "de";
    start.ui.tier = up::ColorTier::Ansi256;
    start.ui.polarity = up::Polarity::Light;
    start.ui.density = up::Density::Roomy;
    start.ui.prose_width = 88;
    start.ui.compact_turns = true;
    start.ui.thread_preview = false;
    start.ui.foreign_sessions = false;
    start.ui.motion = up::Motion::Reduced;
    start.ui.scrollback = up::Scrollback::Small;
    start.ui.syntax = false;
    start.ui.tool_output = up::ToolOutput::Full;
    start.ui.thinking = up::Thinking::Shown;
    start.ui.timestamps = up::Timestamps::Relative;
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, start);
    });
    const auto loaded = persistence::load_settings(io);
    std::string baseline;
    {
        std::ifstream f(home.dir / "settings.json");
        baseline.assign(std::istreambuf_iterator<char>(f), {});
    }

    // A sibling resets EVERYTHING to the shipped defaults and saves.
    agentty::store::Settings sib = loaded;
    sib.ui = up::Prefs{};
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, sib);
    });

    // We, holding the old startup copy, save without changing anything.
    // We changed nothing, so every field must take the sibling's reset.
    persistence::debug_set_settings_baseline(baseline);
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, loaded);
    });
    CHECK(persistence::load_settings(io).ui == up::Prefs{});
}

TEST_CASE("settings round-trip: a SECOND change in one session persists") {
    // The baseline merge in save_settings compares each top-level key with
    // the document this process last loaded or wrote. A first change is easy;
    // the interesting case is changing the SAME block again, and changing it
    // back to the default, without a restart in between.
    TmpHome home{"second"};
    const auto io = ::agentty::IoAccess::grant();

    agentty::store::Settings s = persistence::load_settings(io);   // empty
    s.ui.scrollback = up::Scrollback::Small;
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, s);
    });
    CHECK(persistence::load_settings(io).ui.scrollback == up::Scrollback::Small);

    // Change it again, same session.
    s.ui.scrollback = up::Scrollback::Big;
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, s);
    });
    CHECK(persistence::load_settings(io).ui.scrollback == up::Scrollback::Big);

    // And back to the shipped default. That omits the whole `ui` block from
    // the file, which the merge must read as OUR change, not as "absent, so
    // adopt whatever is on disk".
    s.ui.scrollback = up::Scrollback::Auto;
    REQUIRE(s.ui == up::Prefs{});
    maya::thread_root([&](const maya::unlocked& c) {
        persistence::save_settings(io, c, s);
    });
    CHECK(persistence::load_settings(io).ui.scrollback == up::Scrollback::Auto);
}

// ── Safety: a settings file this build cannot read is never replaced ──────

TEST_CASE("settings safety: an unreadable file is kept, not overwritten by defaults") {
    // The report shape: one stray comma in a hand-edited settings.json and the
    // next model switch wrote defaults over the whole file.
    TmpHome home{"unreadable"};
    const auto io = ::agentty::IoAccess::grant();
    const std::string broken = "{\"model_id\": \"opus\", \"ui\": {\"theme\": \"nord\",}}";
    { std::ofstream(home.dir / "settings.json") << broken; }

    auto s = persistence::load_settings(io);
    CHECK(persistence::settings_file_unreadable());
    s.ui.theme = "gruvbox";
    maya::thread_root([&](const maya::unlocked& c) { persistence::save_settings(io, c, s); });

    std::string now;
    { std::ifstream f(home.dir / "settings.json"); now.assign(std::istreambuf_iterator<char>(f), {}); }
    CHECK(now == broken);                        // untouched
    bool kept_copy = false;
    for (const auto& e : fs::directory_iterator(home.dir))
        kept_copy |= e.path().filename().string().starts_with("settings.json.unreadable-");
    CHECK(kept_copy);                            // and a copy set aside

    // Once the user fixes it, saving works again.
    { std::ofstream(home.dir / "settings.json") << "{\"model_id\": \"opus\"}"; }
    auto fixed = persistence::load_settings(io);
    CHECK(!persistence::settings_file_unreadable());
    fixed.ui.theme = "gruvbox";
    CHECK(save_and_reload(fixed).ui.theme == "gruvbox");
}

TEST_CASE("settings safety: a file broken by someone else after load is not overwritten") {
    TmpHome home{"broken-later"};
    const auto io = ::agentty::IoAccess::grant();
    agentty::store::Settings start;
    start.ui.theme = "nord";
    auto s = save_and_reload(start);
    const std::string broken = "{ not json";
    { std::ofstream(home.dir / "settings.json") << broken; }
    s.ui.theme = "gruvbox";
    maya::thread_root([&](const maya::unlocked& c) { persistence::save_settings(io, c, s); });
    std::string now;
    { std::ifstream f(home.dir / "settings.json"); now.assign(std::istreambuf_iterator<char>(f), {}); }
    CHECK(now == broken);
}

TEST_CASE("settings safety: a newer version's keys survive an older build's save") {
    // agentty 1.1 writes "future_setting"; this build doesn't know it. Saving
    // here (any change at all) used to delete it.
    TmpHome home{"unknown"};
    const auto io = ::agentty::IoAccess::grant();
    { std::ofstream(home.dir / "settings.json")
          << R"({"model_id":"opus","future_setting":{"a":[1,2]},"ui":{"theme":"nord"}})"; }
    auto s = persistence::load_settings(io);
    s.ui.theme = "gruvbox";
    maya::thread_root([&](const maya::unlocked& c) { persistence::save_settings(io, c, s); });
    std::string now;
    { std::ifstream f(home.dir / "settings.json"); now.assign(std::istreambuf_iterator<char>(f), {}); }
    CHECK(now.find("\"future_setting\"") != std::string::npos);
    CHECK(now.find("gruvbox") != std::string::npos);
}

TEST_CASE("settings safety: the writer's keys are all on the known-key list") {
    // A setting written but not listed would look like a newer version's
    // key and be carried forward even after this build resets it.
    agentty::store::Settings s;
    s.ui.theme = "nord";
    s.effort = "high";
    s.provider_models["x"] = "y";
    s.favorite_models.push_back(agentty::ModelId{"m"});
    CHECK(persistence::debug_unknown_written_settings_keys(s).empty());
}

TEST_CASE("settings safety: two instances adding different provider keys both keep them") {
    // The vault is one sealed file written from each process's whole key map,
    // so B's save (holding only its own key) used to delete A's.
    TmpHome home{"keys"};
    const auto io = ::agentty::IoAccess::grant();
    auto a = persistence::load_settings(io);
    auto b = a;                                  // both loaded an empty vault
    a.provider_keys["openai"] = "sk-a";
    maya::thread_root([&](const maya::unlocked& c) { persistence::save_settings(io, c, a); });
    // B's process remembers the vault it loaded (empty).
    b.provider_keys["groq"] = "gsk-b";
    persistence::debug_set_keys_baseline({});
    maya::thread_root([&](const maya::unlocked& c) { persistence::save_settings(io, c, b); });
    const auto disk = persistence::load_settings(io);
    CHECK(disk.provider_keys.contains("openai"));
    CHECK(disk.provider_keys.contains("groq"));

    // And a sign-out in one isn't undone by a stale save from the other.
    auto c1 = disk, c2 = disk;
    c1.provider_keys.erase("openai");
    maya::thread_root([&](const maya::unlocked& c) { persistence::save_settings(io, c, c1); });
    persistence::debug_set_keys_baseline(disk.provider_keys);
    c2.ui.theme = "nord";                        // unrelated change, stale keys
    maya::thread_root([&](const maya::unlocked& c) { persistence::save_settings(io, c, c2); });
    CHECK(!persistence::load_settings(io).provider_keys.contains("openai"));
}

// Prefill: a preset is stored by name; a custom config by what is switched
// off; the default is not stored at all.
TEST_CASE("settings round-trip: prefill presets, custom configs and the default") {
    namespace pf = agentty::prefill;
    TmpHome home{"prefill"};
    const auto settings_json = [&] {
        std::ifstream f(home.dir / "settings.json");
        return std::string{std::istreambuf_iterator<char>{f}, {}};
    };

    agentty::store::Settings s;
    s = save_and_reload(s);
    CHECK(s.prefill == pf::default_config());
    CHECK(settings_json().find("\"prefill\"") == std::string::npos);

    for (pf::Profile p : pf::kProfiles) {
        if (p == pf::Profile::Custom) continue;
        s.prefill = pf::apply_profile({}, p);
        const auto back = save_and_reload(s);
        CHECK(back.prefill == s.prefill);
        CHECK(pf::detect_profile(back.prefill) == p);
    }

    // A custom mix: a section, a tool and MCP off, a custom identity.
    s.prefill = pf::apply_profile({}, pf::Profile::Build);
    s.prefill.identity = pf::Identity::Custom;
    s.prefill.sections.set(pf::Section::InHouseLanguages, false);
    s.prefill.tools.set_tool("git_rebase", false);
    s.prefill.mcp = false;
    const auto back = save_and_reload(s);
    CHECK(back.prefill == s.prefill);
    CHECK(pf::detect_profile(back.prefill) == pf::Profile::Custom);
    const auto text = settings_json();
    CHECK(text.find("\"git_rebase\"") != std::string::npos);
    CHECK(text.find("\"custom\"") != std::string::npos);
}

TEST_CASE("settings load: a broken prefill block falls back to the default") {
    namespace pf = agentty::prefill;
    TmpHome home{"prefill-bad"};
    for (const char* bad : {R"({"prefill": "draft"})", R"({"prefill": {"profile": "custom"}})",
                            R"({"prefill": {"profile": 7}})", R"({"prefill": {}})"}) {
        INFO("settings.json: " << bad);
        std::ofstream(home.dir / "settings.json", std::ios::trunc) << bad;
        CHECK(persistence::load_settings(::agentty::IoAccess::grant()).prefill
              == pf::default_config());
    }
    // Unknown names in a custom block are ignored, known ones still apply.
    std::ofstream(home.dir / "settings.json", std::ios::trunc)
        << R"({"prefill": {"identity": "none", "sections_off": ["bogus", "skills"],
                           "tools_off": ["no_such_tool", "edit"], "mcp": false}})";
    const auto c = persistence::load_settings(::agentty::IoAccess::grant()).prefill;
    CHECK(c.identity == pf::Identity::None);
    CHECK(!c.sections.has(pf::Section::Skills));
    CHECK(c.sections.has(pf::Section::Shell));
    CHECK(!c.tools.enabled("edit"));
    CHECK(c.tools.enabled("read"));
    CHECK(!c.mcp);
}
