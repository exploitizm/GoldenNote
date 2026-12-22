# The UI kit: API reference

GoldenNote draws every screen with a small kit that came with ytps5 (from
BlackBearReloaded's ps5-homebrew-ui). This page is the map of it. The headers are
short and commented; read them for exact signatures. The game's own look is in
[UI.md](UI.md); the components are in [COMPONENTS.md](COMPONENTS.md), the theme
data in [THEMES.md](THEMES.md).

| Need | Header |
| --- | --- |
| Shapes, text, images, clipping, transforms | `gfx/draw_list.hpp` |
| Procedural backgrounds and post overlays | `gfx/backdrop_spec.hpp` ([BACKDROPS.md](BACKDROPS.md)) |
| One frame's layers | `app/frame.hpp` |
| The renderer interface (OpenGL; AGC on the PS5; OpenGL ES 2.0 on the PS4) | `gfx/render_backend.hpp` |
| Fonts and text helpers | `ui/fonts.hpp`, `gfx/font.hpp` |
| Controller glyphs and hint rows | `ui/glyphs.hpp` |
| Theme data and stateless widgets | `ui/theme.hpp`, `ui/widgets.hpp` ([THEMES.md](THEMES.md)) |
| GoldenNote's palette, theme, stage backdrop and menu button | `app/theme.hpp` |
| Components: song tiles, pill menu, level strip, keyboard, toasts | `ui/components.hpp` ([COMPONENTS.md](COMPONENTS.md)) |
| Sounds and rumble a screen asks for | `ui/feedback.hpp` |
| Easing curves and springs | `core/tween.hpp` |
| Focus rings, scrolling, pulses, colour springs | `ui/motion.hpp` |
| Controller input | `core/input.hpp` |
| Sound cues | `audio/cues.hpp` ([SOUND.md](SOUND.md)) |

## Coordinates and colour

- The canvas is **1920 x 1080 virtual pixels**, origin top-left, y down
  (`gfx::kVirtualWidth`, `gfx::kVirtualHeight`). `gfx::fit_viewport` scales it
  to the surface.
- `gfx::Rect{x, y, w, h}` with helpers `cx()`, `cy()`, `inset(amount)`.
- `gfx::Color{r, g, b, a}` in 0..1, straight alpha. `Color::rgb(0x7cf0c8)`,
  `Color::rgb(0x000000, 0.5f)`, `c.with_alpha(0.6f)`, `gfx::mix(a, b, t)`.
  Screens take their colours from `app::karaoke_palette()` or
  `app::karaoke_theme()`, not as loose hex values.
- **Angles** are radians, clockwise from 12 o'clock.

## DrawList: what you can draw

A `DrawList` records one frame of 2D drawing. Later calls draw on top.

| Call | Draws |
| --- | --- |
| `rounded_rect(r, radius, fill)` | Filled rectangle; radius 0 is square, half the height is a pill |
| `gradient_rect(r, radius, top, bottom)` | Vertical gradient |
| `gradient_rect_h(r, radius, left, right)` | Horizontal gradient |
| `bordered_rect(r, radius, fill, border, border_color)` | Fill plus an inner border; a transparent fill gives an outline |
| `rotated_rect(r, radius, angle, fill)` | Rectangle turned about its centre |
| `chamfer_rect(r, cut, fill, border, border_color)` | Rectangle with corners cut at 45 degrees |
| `circle(cx, cy, radius, fill)` / `ring(cx, cy, radius, thickness, color)` | Disc / outline |
| `arc(cx, cy, radius, thickness, start, sweep, color, round_caps)` | Ring sector; `radius` is the outer edge |
| `line(x1, y1, x2, y2, thickness, color)` | Segment with round caps |
| `triangle(r, fill, outline, angle)` | Triangle pointing up, or turned by `angle` (1.5708 points right). `outline > 0` strokes it |
| `star(cx, cy, radius, fill, outline)` | Five-pointed star |
| `shadow(r, radius, softness, color)` | Soft dark falloff |
| `glow(r, radius, spread, color)` | The same falloff used as coloured light |
| `image(texture, r, uv, tint, radius)` | Texture, tinted, optional rounded corners |
| `image_gradient(texture, r, uv, top, bottom, radius)` | The same with a tint that blends top to bottom |
| `glass(texture, r, radius, tint)` | The blurred copy of what is behind `r` (frosted panels) |
| `polygon(xy, count, fill)` | Filled polygon; edges are not anti-aliased |
| `text(...)` | One line of text; prefer `ui::text` below |

Shapes are anti-aliased in the shader and stay sharp at any scale.

### State: clip, transform, opacity

```cpp
list.push_clip(rect);               // scissor; nests by intersection
list.push_transform(scale, origin_x, origin_y, dx, dy);  // zooms and slides
list.push_opacity(alpha);           // multiplies every alpha drawn inside
...
list.pop_opacity(); list.pop_transform(); list.pop_clip();
```

Transforms and opacity are applied when a shape is recorded, so they cost
nothing at draw time and nest freely. Clipping is rectangular, and each
distinct clip rectangle starts a new draw call: clip regions, not single items.

### Images

`image(texture, rect, uv, tint, radius)`: textures uploaded with
`create_texture(width, height, rgba)` use `gfx::kFullUv`; textures rendered
into (a `gfx::Canvas`) are stored bottom row first and use `gfx::kCanvasUv`.

## Text

```cpp
ui::text(list, fonts.semibold, "Resume", x, baseline, 28, color);
ui::text(list, fonts.regular, value, right_edge, baseline, 24, color, gfx::Align::right);
ui::paragraph(list, fonts.regular, blurb, x, first_baseline, 26, width, line_height, color, max_lines);
fonts.regular.measure("text", 24);            // width in virtual pixels
fonts.regular.font->fit(text, 24, max_width); // ellipsis if too long
fonts.regular.font->wrap(text, 24, width);    // lines
```

`ui::Fonts` holds the faces the game loads at start:

| Member | Face | Use |
| --- | --- | --- |
| `regular` | Google Sans Flex Regular | Body text |
| `semibold` | Google Sans Flex Medium | Titles, labels, buttons |
| `display` | Google Sans Flex Bold | Headlines |
| `mono` | DejaVu Sans Mono | Numbers that must not jump |
| `pixel`, `hand` | none | Slots of the kit's Pixel and Sketch themes; GoldenNote leaves them empty |

Text is positioned by its **baseline**. Fonts are baked signed-distance fields
(`tools/bake-fonts.sh`, `make fonts`): any size is sharp. Every face is baked
with printable ASCII plus accented Latin, Greek and Cyrillic, because song
titles are not ASCII. Google Sans Flex has no Greek or Cyrillic, so each weight
gets a Noto Sans fallback face for those letters (`gfx::Font::add_fallback`). A
code point the font lacks is drawn from the first fallback that has it, in the
same call to `ui::text`; what none has is drawn as `?`. Check
`font->has_glyph(codepoint)` before relying on a symbol, and draw icons from
shapes. `wrap` breaks at spaces; a word wider than the line is cut between code
points.

UI.md sets the smallest text size (24 px on the canvas) and asks for long names
to be shortened with `Font::fit`.

## A frame

`app::Frame` (`src/app/frame.hpp`) holds one frame's layers, drawn back to front:

```
backdrop -> scene -> [glass capture] -> overlay -> post
```

```cpp
frame.backdrop = app::stage_backdrop(clock_);  // the menus' bokeh stage (UI.md)
// frame.scene: the screen; frame.overlay: dialogs, toasts, the pause menu
```

`gfx::BackdropSpec` chooses what the full-screen shader paints: a mode and up to
four colours and four parameters. [BACKDROPS.md](BACKDROPS.md) lists the modes.

### Frosted glass

```cpp
frame.glass = true;                                    // ask for the blurred copy
frame.overlay.glass(frame.glass_texture, panel, 40, white);
```

The blur holds the backdrop and `frame.scene`; only things drawn in
`frame.overlay` can use it. It costs one extra low-resolution pass, only on
frames that ask for it. The OpenGL renderer and the PS4's OpenGL ES renderer
make it (the PS4 only while its optional `blur` shader compiled,
[PS4.md](PS4.md)); the PS5's AGC renderer does not, and its `glass_texture` is 0.

## Motion

`core/tween.hpp`:

| Tool | Use |
| --- | --- |
| `tween::Spring` | A value that chases a target, critically damped |
| `tween::Bounce` | The same with overshoot; `kick(impulse)` for flicks |
| `tween::Timer` | A one-shot 0..1 timeline: `start(seconds)`, `update(dt)`, `progress()` |
| `cubic_out`, `quint_out`, `expo_out` | Arrive |
| `cubic_in` | Leave |
| `cubic_in_out`, `smoothstep` | Move within the screen |
| `back_out`, `elastic_out` | Pop |
| `ping` | 0 to 1 to 0 |
| `stagger(elapsed, index, step, duration)` | Entrance progress of the nth item |
| `lerp`, `inverse_lerp`, `clamp01` | Arithmetic |

`ui/motion.hpp`:

| Tool | Use |
| --- | --- |
| `ui::SpringRect` | A rectangle that glides to the focus: `snap`, `target`, `update`, `value` |
| `ui::SpringColor` | A colour that eases to a target |
| `ui::Scroller` | `reveal(start, end, view, margin, limit)` keeps the focus on screen; draw at `-offset()` |
| `ui::Pulse` | Flash to 1 and decay: `trigger()`, `update(dt, rate)`, `value` |
| `ui::shake(pulse, time)` | Horizontal offset of a refusal nudge |
| `ui::breathe(time)` | Slow 0..1 for idle glows |
| `ui::pan_for_x(x)` | Stereo position for a sound made at virtual x |

## Input

Screens receive an `InputFrame` (`core/input.hpp`), the same on PS5, PS4 and PC
(`pc/input.hpp` makes it from the keyboard and SDL gamepads, [PC.md](PC.md)):

| Field | Meaning |
| --- | --- |
| `nav` | `Direction::up/down/left/right/none` from the D-pad or left stick; fires on press, then repeats while held |
| `nav_repeat` | True when `nav` is a repeat, not a fresh press |
| `is_pressed(Action::confirm)` | Went down this frame |
| `is_held(Action::west)` | Is down |
| `nav_from_stick` | The step came from the left stick, not the D-pad |
| `stick_x`, `stick_y`, `stick2_x`, `stick2_y` | Sticks, -1..1, after a radial dead zone |
| `trigger_l`, `trigger_r` | Analog triggers, 0..1 |

Actions: `confirm` (Cross), `back` (Circle), `north` (Triangle), `west`
(Square), `page_prev` / `page_next` (L1 / R1), `jump_prev` / `jump_next`
(L2 / R2), `menu` (Options), `touch`, `l3`, `r3`. Confirm and back follow the
player's button-swap setting.

## Controller glyphs and hints

```cpp
const ui::Hint hints[] = {{ui::Button::cross, "Select"}, {ui::Button::l1, "Page", ui::Button::r1}};
ui::draw_hints(list, fonts, ui::GlyphStyle::dark(), hints, 2, 1824, true);  // right-aligned at x
float width = ui::measure_hints(fonts, hints, 2);
ui::draw_button(list, fonts, style, ui::Button::triangle, x, cy, 40);       // one glyph
```

UI.md says where the hint row sits and how large its labels are.

## Feedback: sound and rumble

```cpp
feedback.play(audio::Cue::focus, 1.0f, ui::pan_for_x(x));   // cue, pitch, pan, gain
feedback.rumble(0.25f, 0.05f);                              // strength 0..1, seconds
```

Cues are listed in `audio/cues.hpp`; [SOUND.md](SOUND.md) explains the sound sets.
The frame loop plays what a screen asked for.

## What the kit does not do

- **No retained widget tree or layout engine.** Screens are immediate mode:
  they compute rectangles and draw.
- **No rotation of text or images**, only of rounded rectangles and
  triangles. `push_transform` scales both axes alike.
- **`glow` and `shadow` are filled.** They light the area under a shape as
  well as around it: draw them first, then the shape on top.
- **No rounded clipping.** Clips are rectangles; rounded images use the
  `radius` argument.
- **No text shaping.** Left to right, in the baked glyph sets and their
  fallbacks.
- **No image decoder in the kit.** Textures are RGBA pixels; covers are decoded
  by `src/yt/image.*`.
