# Themes

A `ui::Theme` (`src/ui/theme.hpp`) is plain data that tells the components
([COMPONENTS.md](COMPONENTS.md)) and the stateless widgets (`ui::Painter`,
`src/ui/widgets.hpp`) how to look: palette, how surfaces are built, corners,
type, motion and sound set.

## GoldenNote's theme

GoldenNote Disco uses `app::karaoke_theme()` and `app::karaoke_palette()` in
`src/app/theme.cpp`. See [UI.md](UI.md) for the colours and focus rules.
The theme uses hard shadows, pill controls, 24 px card corners, 2 px borders
and the glass sound set. `app::draw_stage` draws the static ribbon background.
The app uploads both stage and logo once and releases them on shutdown.

The source PNGs in `assets/branding` ship with the game. Run
`bash tools/build-artwork.sh` from the repository root to refresh the phone
logo, Windows icon and console icon and backgrounds. Keep icon, stage and logo
at 512 × 512, 1920 × 1080 and 2176 × 723 respectively. Review the two 4K
previews under `build/artwork` and run `make host-snapshots` after changes.

Screens read colours from the palette or the theme, never as loose hex values.

## What a theme is made of

| Group | Tokens |
| --- | --- |
| Page | `backdrop`, `page`, `page_text`, `page_text_muted` |
| Palette | `surface`, `surface_high`, `text`, `text_muted`, `primary`, `on_primary`, `secondary`, `on_secondary`, `accent`, `outline`, `focus`, `shadow`, `light`, `danger`, `success`, `warning` |
| Shape | `style`, `corner`, `radius`, `radius_card`, `border`, `button_border`, `pill_chips`, `pill_switches`, `shadow_offset`, `shadow_blur`, `focus_width`, `focus_gap`, `underline_fields` |
| Type | `heading`, `label`, `caps`, `tracking` |
| Motion and sound | `omega`, `damping`, `sounds`, `dark` |

`style` (`ui::SurfaceStyle`) is how a surface is built: `flat`, `soft`,
`hard`, `neumorphic`, `bevel`, `gloss`, `glass`, `outline`, `glow`, `pixel` or
`sketch`; GoldenNote uses `glow` (dark fill, bright stroke, coloured light
around it). `corner` is `round` (radius 0 is square, 100 or more is a pill),
`chamfer` (cut at 45 degrees) or `pixel`.

## The widgets

`ui::Painter` draws standard controls in a theme. It is stateless: the caller
keeps values and eases a `ui::Look{focus, press, disabled}`.

```cpp
ui::Painter paint(frame.scene, context.fonts, app::karaoke_theme(), frame.glass_texture);
paint.panel(card);
paint.button(rect, "Continue", ui::ButtonKind::primary, look);
```

| Painter call | Widget |
| --- | --- |
| `panel(rect)` | Card, dialog body |
| `button(rect, label, kind, look)` | `primary`, `secondary`, `ghost` |
| `toggle`, `checkbox`, `radio`, `slider`, `progress` | Controls given their value as 0..1 |
| `tabs(rect, labels, active, look)` | Tabs; `active` may be fractional while it moves |
| `field(rect, text, caret, look)` | Text field |
| `chip(rect, label, selected, look)` | Chip, tag, badge |
| `row(rect, label, value, selected, look)` | List row |
| `focus_ring`, `halo`, `surface`, `well`, `fill`, `stroke` | Building blocks for one's own widgets |
| `heading`, `label`, `body` | Text in the theme's faces |

In GoldenNote the kit's own components (keyboard, toasts, notifications) draw
with the painter; the screens and GoldenNote's components draw with the kit
directly, `ui::neon_glow` and `app::draw_menu_button`.

## The built-in themes

`ui::themes()` (`src/ui/theme.cpp`) still holds the thirty themes of the
ps5-homebrew-ui kit (Acrylic, Brutal, Clay, ..., Code). The game shows none of
them. They stay because `ui::default_theme()` is the first of them (it is what
a component looks like before a screen sets `style.theme`, and
`karaoke_theme()` starts from it), and because the component tests in
`tests/unit/components_*_test.cpp` draw every component in every theme. The
Pixel and Sketch themes ask for the `pixel` and `hand` faces, which GoldenNote
does not load ([KIT.md](KIT.md)).

## Changing the look

- A colour or shape of the whole game: change `karaoke_palette()` or
  `karaoke_theme()` in `src/app/theme.cpp`, following [UI.md](UI.md), and look
  at every screen with `make host-snapshots`.
- A construction no `SurfaceStyle` gives: add one and handle it in
  `Painter::surface`, `well` and `focus_ring` (`src/ui/widgets.cpp`); every
  widget and component then has it.
- Check contrast at a distance: text against `surface`, `on_primary` against
  `primary`, the focus against the control and the page. UI.md asks for at least
  4.5:1 for text on panels.
