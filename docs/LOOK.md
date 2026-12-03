# agentty's look lives in one folder

Everything about how agentty looks, from the shape of a tool card to the colour
of a check mark, is in maya's agentty folder:

```
third_party/maya/include/maya/widget/agentty/   widgets (Config in, Element out)
third_party/maya/src/widget/agentty/            their out-of-line halves
```

agentty's own code (`src/`, `include/agentty/`) never decides how anything
looks. It fills widget Configs with facts from the Model and names
**roles**. Change any file in the folder and agentty follows without being
edited, rebuilt against new names, or reviewed.

## The three layers

| Layer | File | agentty says | The folder decides |
|-------|------|--------------|--------------------|
| screen | `app_layout.hpp` | the parts: a thread, a composer, a status bar, an overlay | their order, nesting, padding, where an overlay floats |
| structure | one widget per surface (`turn.hpp`, `panel.hpp`, `status_bar.hpp`, `report.hpp`, `run_transcript.hpp`, …) | *what* is on screen: a turn with these tool calls, a panel with these items | layout, borders, spacing, truncation, every glyph the widget draws itself |
| rows | `rows.hpp` | *which kind* of row: `pane::Position{.at, .of}`, `pane::Field{.text, .cursor}`, `pane::OutputLine{.number, .body}` | each row kind's margin, columns, separators, wrapping |
| vocabulary | `look.hpp` | *which role* a piece plays: `ink::status_ok`, `tone::chrome()`, `mark::ok` | the colour, weight and symbol of that role |
| theme | `maya/style/` schemes | nothing: the user picks it | the hue behind every slot |

### Rows

A pane's header, footer and body are made of a small number of row kinds,
and agentty names them instead of laying them out:

```cpp
cfg.header.push_back(pane::Field{.label = "rename", .text = t, .cursor = c, .accent = info});
cfg.header.push_back(pane::Rule{});
cfg.prebuilt.push_back(pane::Empty{"no thread matches \"" + q + "\""});
cfg.footer.push_back(pane::Position{.at = i, .of = n, .noun = "settings"});
cache.rows.push_back(pane::OutputLine{.number = i + 1, .gutter = g, .body = line});
```

The kinds are chrome (`Rule`, `Gap`, `Stack`), words (`Help`, `Note`,
`Empty`, `Pending`, `Warning`, `Remedy`, `Status`, `Lede`, `Fact`,
`Finding`, `Caption`, `Words`, `More`, `Affordance`), position and keys
(`Position`, `Window`, `KeyAction`, `Keys`, `Legend`, `Ladder`), input
(`Field`, `Prompt`), and output (`Command`, `CommandRow`, `OutputLine`,
`CaptureLine`, `RailText`, `Placeholder`, `Plain`, `ChildCall`,
`ChildOutput`). Wrapping long text into rows is `pane::wrap`. agentty
reaches them as `ui::pane`.

`look.hpp` is the part that makes this complete. Before it existed agentty
still chose hues (`ThemeSlot::Warning`), weights (`.with_bold()`) and
glyphs (`"✓"`) at about 400 call sites, so restyling meant editing agentty.
Now those call sites name roles, and each role is defined once:

```cpp
namespace maya::look {
namespace ink  { … status_ok, code_path, brand …   tool(ToolCat), family(Family), phase(Phase) … }
namespace tone { … plain, strong, soft, note, chrome, hint, caret, chip, badge … }
namespace mark { … ok, fail, warn, on, off, cursor, enter, updown, rail, sep … }
}
```

agentty reaches them as `ui::ink`, `ui::tone` and `ui::mark`
(`include/agentty/runtime/view/look.hpp`). The older `ui::` names
(`ui::accent`, `ui::fg_dim(c)`, `ui::status_warn`) are aliases into the
same vocabulary, so existing view code reads the same.

## Facts in, looks out

Where a colour depends on data, agentty passes the **fact** and the folder
maps it:

```cpp
// agentty: which category a tool is in
ink::ToolCat tool_category(const std::string& name);   // edit -> Mutate
// the folder: what that category looks like
constexpr Color ink::tool(ToolCat c);                  // Mutate -> brand
```

The same applies to model families (`ink::family`), profiles
(`ink::profile`), phases (`ink::phase`, `mark::phase`), capability tiers
(`ink::tier`) and reasoning prose (`ink::reasoning()`, a computed contrast-safe
ink).

## Shapes: the frames around everything

`look.hpp` also holds **shapes** (`look::kShapes`): what the frames,
rails, rules and prompt glyph are. The user picks one in Appearance →
Shape and it applies live.

| Shape | Looks like |
|-------|-----------|
| stroke | lines: square frames, a heavy rail |
| **fill** (the default) | **no lines at all**: tool cards, the composer and the status bar are filled panels with soft half-block edges, the turn rail is a solid bar, number gutters are blank |

`fill` is drawn by `BorderStyle::Card` (maya core): the box is filled with
the surface it sits on, tinted toward its accent, and its edge is
blocks of that fill (`▄` on top, `▀` below, `█` at the sides), corners included, so it is square. No quadrant
glyphs (`▗▖▘▝`) are cut at a different pixel than half blocks in some
terminals (kitty), which left a 1px notch at every corner. Where colours
can't be measured (no RGB theme and the terminal never reported its
background) it falls back to square frames.

The status bar is a shape-aware widget: `StatusBar::rows()` and
`Composer::chrome_rows()` tell a host how many rows the chrome takes in the
shape in force, so budgets (the welcome screen, the slash menu) never
hard-code them.

**Monotonic.** Every glyph a shape swaps is one column and every frame
keeps its geometry, so all shapes render every surface in exactly the same
rows. Switching never moves the screen, and the scrollback ledger stays
valid. What is already in scrollback keeps its old frames (appearance is
forward-only). `ui_snapshots` pins each shape (`chrome` is stroke, `shape-fill*` is fill).

Settings saved under the retired names still load: `gui` reads as fill,
and the old line styles (classic, heavy, sharp, retro, ascii) read as stroke.
To add a shape, add a row to `kShapes`; the picker lists it automatically.

## Thinking animations: the row above the composer

`thinking.hpp` (included by `look.hpp`) holds **thinking styles**
(`look::kThinkings`): what `ActivityIndicator` draws while the model works
and nothing has arrived. The user picks one in Appearance → Thinking
animation (stored as `ui.activity`); the host publishes it every frame
with `look::set_thinking()`.

The default, `random`, is not a style: its row has `pick_random`, and
`look::thinking_for(seed)` resolves it to one of the showpiece styles per
thinking episode. Rows marked `simple` (spinner, dots, shimmer, scanner,
flow, typewriter, quiet) are left out: they are for choosing on purpose,
and random is for being surprised. Mark a new style `simple` if it is a
plain indicator rather than a scene. The host passes when the model
started working as the seed, so one episode keeps one animation and the
next gets another. `tape` is the hex dump `ActivityIndicator` has always
drawn (its row has `draw == nullptr`). Every other style is one function
`Element (*)(const ThinkingFrame&)` plus a cadence:

```cpp
{"comet", "a comet crossing with a tail of dust", 38, thinking_detail::comet},
```

A `ThinkingFrame` carries the shared animation clock, the width, the
model's accent, the current word (rotated every 3.2 s from the host's word
pool), how far into its turn the word is, and the optional detail
(`3.4s`). The rules every style keeps:

- **One row, never wider than given.** `Row::put` refuses a glyph that
  doesn't fit; `art_cols()` gives the art what's left after the word, so a
  narrow terminal sheds the art, then the detail, and keeps the word.
- **A pure function of the clock.** No state: every instance moves in
  lockstep and `testing::freeze_anim_clock` pins a frame.
- **Wakes only when it changes.** `step_ms` is fed to
  `anim::keep_animating_after`, so the loop sleeps between frames; a still
  style (`quiet`) has 0.
- **Theme colours only.** The accent, `Muted`, `Text`, `Background` and the
  palette slots; gradients mix measured RGB and fall back to the nearer end
  when the theme can't be measured.

`tool_gallery --activity` renders every style at three frozen moments;
the `activity` snapshot in `ui_snapshots` pins them. To add a style, write
the function and add a row; the picker, the setting and the gallery follow.
The website shows each style as a hover clip recorded from the real
binary (agentpp-site `scripts/demo-clips.mjs`, `THINKING`); add a new style
there too.

## Examples: restyling by editing the folder only

- **Check marks become "+".** Edit `mark::ok` in `look.hpp`. Every "✓" in
  agentty (done tools, signed-in rows, doctor checks) follows.
- **Brand is blue, not magenta.** Point `ink::brand` at another slot. The
  thread rail, the `You` label, Write chips and edit tool cards follow.
- **Hints in italic.** Change `tone::hint()`.
- **Retrieval gauge as dots.** Edit `mark::gauge_on` / `gauge_off`.
- **A new tool-card layout.** Edit `agent_timeline.hpp` / `tool_body_preview.hpp`.
- **Status bar above the thread.** Reorder the column in `AppLayout::build()`.
- **Positions as "3 of 40".** Edit `rows::Position`; every picker follows.
- **A different output gutter.** Edit `rows::OutputLine`; the tool viewer follows.
- **CLI tables in a different style.** Edit `report.hpp` (`Table`, `check`).

These were tried: making the first two edits changed the `ui_snapshots`
fixtures and nothing else.

The folder also guards its own rules. A model family may never borrow a
status hue, and `look.hpp` refuses one at compile time. Pointing `brand` at
`Success`, for example, fails the build.

## What keeps it true

`ctest -R no_ui_in_agentty` (`tests/lint/no_ui_in_agentty.py`, no allowlist)
fails if agentty makes any of these decisions itself:

- builds UI (`dsl::`, `text(`, `Element{}`, `| border(` …)
- writes raw escapes, styled runs or `printf` column layout
- **picks a look**: `ThemeSlot::`, `Color::slot/rgb/…`, `Style{}`, `.with_fg(` /
  `.with_bold(` / …
- **spells an icon**: a string literal in view code holding an icon glyph
  instead of its `ui::mark::` name. Prose typography (— … · “ ”) is text
  and is allowed. Two files that parse a wire protocol whose markers are
  glyphs are named in the lint.
- **builds a row**: `maya::Line{…}`, `Line::row(`, `Line::rule()`, `Span{…}`
  in view code. A row is a `pane::` kind.

`ctest -R ui_snapshots` pins every surface byte for byte, colour included,
so a change to the folder shows up as an intentional fixture update:

```sh
tests/ui_snapshots.sh build/tool_gallery --update
```
