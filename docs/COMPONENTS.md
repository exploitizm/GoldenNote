# Components

A component is a small class that owns one piece of interface: its focus, its
values, its motion, its sounds and its drawing. A screen places it, forwards
input to it and reads what happened. GoldenNote's screens (`src/app/`) are drawn
mostly by hand with the kit ([KIT.md](KIT.md)) and use components where a piece
repeats: the song tiles, the Home menu, the singers' level strip, the on-screen
keyboard, toasts and notifications.

All components live in `src/ui/components/`, in namespace `hui::ui`.
`#include "ui/components.hpp"` brings in all of them; each header starts with a
usage example.

## The components

| Component | Header | What it is for | Used by |
| --- | --- | --- | --- |
| `ui::CoverTile` | [`cover_tile.hpp`](../src/ui/components/cover_tile.hpp) | A song tile: 16:9 cover or a generated gradient placeholder with initials, title, artist, language tag, focus glow | song browser, song setup, karaoke screen, results |
| `ui::PillMenu` | [`pill_menu.hpp`](../src/ui/components/pill_menu.hpp) | A column of big pill buttons with a neon focus | Home, Online |
| `ui::LevelStrip` | [`level_strip.hpp`](../src/ui/components/level_strip.hpp) | One pill per singer with its microphone state and level, in the singers' colours | Home |
| `ui::neon_glow`, `ui::neon_outline` | [`neon_glow.hpp`](../src/ui/components/neon_glow.hpp) | The soft light and bright outline around a focused element | most screens, `app::draw_menu_button` |
| `ui::GridFocus` | [`grid_focus.hpp`](../src/ui/components/grid_focus.hpp) | Focus movement and paging in a grid, without drawing | song browser |
| `ui::Keyboard` | [`keyboard.hpp`](../src/ui/components/keyboard.hpp) | An on-screen keyboard for a controller | song browser search |
| `ui::ToastStack` | [`toast.hpp`](../src/ui/components/toast.hpp) | Timed notifications that never take the focus | the app (`Context`) |
| `ui::NotificationStack` | [`notification.hpp`](../src/ui/components/notification.hpp) | Notifications the player can answer | the app (the update card) |
| `ui::ProgressBar` | [`progress.hpp`](../src/ui/components/progress.hpp) | A horizontal bar for progress with a known or unknown end | inside `NotificationStack` |
| button face helpers | [`button.hpp`](../src/ui/components/button.hpp) | A button's body and focus ring | inside `NotificationStack` |
| action glyph helpers | [`action_glyph.hpp`](../src/ui/components/action_glyph.hpp) | The controller glyph for a logical action, following the button swap | inside `NotificationStack` |
| status kinds | [`overlay.hpp`](../src/ui/components/overlay.hpp) | `ui::StatusKind` (info, success, warning, danger, question), its colour and icon | toasts, notifications |

The update card is only shown when a build has a release feed; GoldenNote has
none yet ([ARCHITECTURE.md](ARCHITECTURE.md)).

## The five rules

Every component follows them
([`component.hpp`](../src/ui/components/component.hpp)):

1. **`style`** is a public struct of plain values. It holds a `ui::Theme`
   (palette, how surfaces are built, corners, type, speed, sound set) and the
   component's own knobs. Change any of it at any time; state is kept.
2. **`set_bounds(rect)`** says where it is, in the 1920 x 1080 virtual canvas.
3. **`handle(input, feedback)`** takes one frame of input while the component
   has the focus and returns a `ui::Event` (`moved`, `changed`, `activated`,
   `cancelled`, `refused` or `none`). It plays its own cues and rumble.
4. **`update(dt)`** advances its animation. Call it every frame, focused or not.
5. **`draw(canvas)`** is `const`. It may run more than once per frame.
   (`CoverTile::draw` also takes the song it shows, so one tile can draw many.)

```cpp
ui::PillMenu menu;
menu.style.theme = app::karaoke_theme();
menu.set_items({"Sing", "Microphones", "Settings", "Quit"});
menu.set_bounds({660, 420, 600, 0});   // the height follows the items

// every frame
if (menu.handle(input, feedback) == ui::Event::activated)
    open(menu.activated());
menu.update(dt);
ui::Canvas canvas{frame.scene, context.fonts, frame.glass_texture, clock};
menu.draw(canvas);
```

Only one component receives `handle()` in a frame: the one that has the focus.
Moving the focus between components is the screen's job.

## Customising

1. **The theme.** GoldenNote's components use `app::karaoke_theme()`
   ([THEMES.md](THEMES.md)). The style holds its own copy, so one component's
   tokens can differ: `tile.style.theme.radius = 0;`
2. **The knobs.** Sizes, gaps, text sizes and behaviour are commented fields
   with defaults in each style struct (`PillMenuStyle::item_height`,
   `CoverTileStyle`, ...).
3. **Slots.** Some components take `std::function` members: the keyboard's
   `on_text`, `on_backspace` and `on_done`; a notification's icon and its action
   and close callbacks.
4. **Sound.** `style.sounds` (`ui::Sounds`) maps each thing a component does to
   a cue. Assign another cue, name a sound set, scale gain and rumble, or set a
   cue to `audio::Cue::count` to silence it.
5. **Reduced motion.** `style.reduced_motion` turns travel and bounce into
   plain fades; screens mirror the player's setting
   (`settings.reduced_motion`) into it.

## Shared pieces

- **`ui::Highlight`** (`component.hpp`): a focus highlight that glides between
  items, in seven kinds (ring, fill, tint, bar, underline, glow, none).
- **`ui::play_cue`** and **`ui::refuse`**: cues placed in the stereo field by
  screen position, and the standard soft refusal (quiet error, short rumble,
  shake, silent on a held direction).
- **`ui::fit_label`**: text cut to a width in the theme's label face.
- **`ui::EdgeExits`**: lets the focus leave a collection through an edge
  instead of refusing, so a screen can chain them.
- **`ui::Feedback`**: what a component asks the platform to play; the frame
  loop plays it.

## Writing a component

Start from [`cover_tile.hpp`](../src/ui/components/cover_tile.hpp) and
[`cover_tile.cpp`](../src/ui/components/cover_tile.cpp).

- [ ] A style struct deriving from `ui::ComponentStyle`; every number someone
      might want to change is a commented field with a default.
- [ ] Colours come from `style.theme` (or `app::karaoke_palette()` in screens),
      never as literals; the look follows [UI.md](UI.md).
- [ ] Motion uses `style.omega()` and `style.damping()`; `reduced_motion`
      removes travel.
- [ ] Sounds go through `ui::play_cue(feedback, style, style.sounds.x, x)`.
- [ ] Edges refuse softly and stay silent on `input.nav_repeat`.
- [ ] Changing `style` never resets state.
- [ ] Host tests in `tests/unit/` (`components_*_test.cpp`; the existing ones
      also draw every component in every built-in theme), and the screens that
      use it in `make host-snapshots`.
- [ ] It includes nothing from `src/app/`: components stay usable by any screen.
