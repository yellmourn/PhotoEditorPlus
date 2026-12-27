# Plug-ins for PhotoEditorPlus

A plug-in is one Python file (`name.py`). It adds filters, commands and tools to the menu **Plug-ins**. Python 3.13 comes with the program, with
**numpy**, **scipy** and **Pillow** (`PIL`); nothing else can be installed, so use only these and the standard library. There is no `print` window and
no tkinter/Qt: settings and messages go through `pep`. Everything a plug-in does is one step in the History panel, and when it fails nothing changes.

Pixels are numpy arrays, rows first: `image.rgb[y, x]`, y grows downwards. Colors are floats from 0 to 1, alpha is separate (not multiplied in).
Pictures can be large (20 million pixels and more): work on whole arrays with numpy, never pixel by pixel in a Python loop.

```python
"""Short description: shown before the plug-in is turned on."""
import numpy as np
import pep

pep.plugin("Night Vision", version="1.0", author="Someone", about="Turns a photo green and grainy.")


@pep.filter("Night Vision", settings=[
    pep.slider("grain", "Grain", 0, 100, 30, "%"),
    pep.color("tint", "Color", "#66ff66"),
    pep.seed(),
])
def night_vision(image, s):
    noise = np.random.default_rng(s.seed).normal(0, s.grain / 300, image.shape)
    light = np.clip(image.gray ** 0.8 + noise, 0, 1)
    image.rgb = light[..., None] * np.array(s.tint)
```

`pep.plugin(...)` comes once, near the top, with plainly written values. `needs=[...]` only when really necessary, the person is asked about it:
`"internet"`, `"files"` (write files at places the person didn't choose), `"programs"` (start other programs).

## Settings

Each setting becomes a row in the window and `s.key` in the code.

| Setting | gives |
|---|---|
| `pep.slider("key", "Label", min, max, default, " px")` | int, or float when a limit has a fraction (`decimals=2` to force it) |
| `pep.angle("key", "Label", default)` | degrees from -180 to 180 |
| `pep.choice("key", "Label", ["One", "Two"], "Two")` | the chosen text |
| `pep.check("key", "Label", True)` | True or False |
| `pep.color("key", "Label", "#ff8800")` | `pep.Color`: a tuple (r, g, b) from 0 to 1, with `.hex`, `.bytes`, `.hsv` and `pep.Color.from_hsv(h, s, v)` |
| `pep.text("key", "Label", "start text", lines=False)` | str |
| `pep.file("key", "Label", "*.png *.jpg", save=False)`, `pep.folder("key", "Label")` | a path, "" when nothing was chosen |
| `pep.seed()` | `s.seed`, a number that a Randomize button changes |

## Filters

`@pep.filter("Name", settings=[...])` above `def run(image, s):`. It changes `image` or returns an array or Pillow picture of the same size.
It gets a live preview, respects the selection, and works on masks and as a smart filter by itself.

- `image.rgb` (h, w, 3), `image.alpha` (h, w), `image.rgba` (h, w, 4), `image.gray` (h, w, read only): float32 from 0 to 1. Set them to change the picture.
- `image.bytes` (h, w, 4): the same as uint8, faster. `image.to_pil()` and `image.from_pil(p)` for Pillow.
- `image.width`, `image.height`, `image.shape` = (h, w).
- `image.x`, `image.y`, `image.document_width`, `image.document_height`: where these pixels lie in the document (for patterns and effects around the middle).
- `image.foreground`, `image.background`: the two colors of the tool bar.
- A filter can't change the size of the picture and has no `app`. Use the same random numbers for the same settings (`np.random.default_rng(s.seed)`).

`pep.progress(40)` (0 to 100) now and then in long work. `raise pep.Problem("Select a layer first.")` stops with a message in plain words.
`pep.data_folder()` is a folder of its own for files the plug-in keeps.

## Commands

`@pep.command("Name", settings=[...])` above `def run(app, s):`. It can do anything with the open pictures. `document=False` when it also works without one.

```python
@pep.command("Frame", settings=[pep.slider("width", "Width", 1, 500, 40, " px"), pep.color("color", "Color", "#ffffff")])
def frame(app, s):
    doc = app.document
    w, h = doc.size
    a = np.zeros((h, w, 4), np.float32)
    a[..., :3] = s.color
    a[..., 3] = 1
    a[s.width:h - s.width, s.width:w - s.width, 3] = 0
    doc.add_layer("Frame", a)
```

**app**: `document`, `documents`, `open(path)`, `new(width, height, name="", background="white" | "transparent" | "#rrggbb")`, `foreground`, `background` (can be set),
`alert(text)`, `confirm(text)` True/False, `ask(text, default)` str or None, `choose_file(title, "*.png *.jpg")`, `choose_files(...)`, `choose_save(title, name)`,
`choose_folder(title)` (None after Cancel), `menu("Image/Auto Tone")` (a menu command by its place), `filter("gaussianBlur", radius=8)`, `fonts`.

**document**: `name`, `path`, `width`, `height`, `size` (w, h), `dpi`, `bits`; `pixels()` = what the picture looks like, as an image like in filters
(`pixels(x, y, width, height)` for a part); `layer` (the active one, can be set), `layers` (all but groups, topmost first), `all_layers`, `tree` (top level),
`find("name")`; `add_layer(name="", pixels=None, x=0, y=0)`, `add_group(name, [layers])`, `add_text("Hello", x, y, size=48, color="#000000", font="")`;
`selection` (h, w) floats or None, can be set, `selection_box` (left, top, right, bottom) or None, `select_box(l, t, r, b)`; `resize(w, h)`,
`canvas_size(w, h, "center" | "top left" | ...)`, `crop(l, t, r, b)`, `rotate(degrees)`, `flip(horizontal=True)`, `add_guide("vertical", x)`, `guides`;
`flatten()`, `merge_visible()`, `duplicate(name)`, `save()`, `save(path, quality=90)` (a copy; .png, .jpg, .psd...; the place must come from `choose_save`,
`choose_folder` or a file or folder setting), `close(save=False)`, `activate()`.

**layer**: `name`, `visible`, `opacity` (0 to 100), `blend` ("Multiply", "Screen"...), `locked`, `clipped` can be set; `kind` ("pixels", "text", "group", "shape or fill",
"adjustment", "smart object"), `is_group`, `is_background`, `box` (left, top, right, bottom) of what shows, `children`, `parent`, `text` (can be set);
`pixels()` = a copy as large as the document, `set_pixels(array, x=0, y=0)`, `paint(array, x, y, opacity=1)` lays pixels over the old ones and keeps to the selection;
`mask` (h, w) floats or None, can be set; `move(dx, dy)`, `move_to(x, y)`, `scale(percent)`, `rotate(degrees)`, `duplicate()`, `delete()`, `rasterize()`,
`move_above(layer)`, `move_below(layer)`, `move_into(group)`, `activate()`. Only layers of the kind "pixels" can be painted on.

## Tools

`@pep.tool("Name", settings=[...], cursor="cross" | "arrow" | "hand" | "none", hint="What to do with it")` above a class. The settings stand in the options bar.
One object lives as long as the tool is in use. Leave out what isn't needed:

```python
@pep.tool("Dot Pen", hint="Drag to set dots.", settings=[pep.slider("size", "Size", 4, 200, 30, " px")])
class DotPen:
    def press(self, doc, e):          # the button goes down
        self.dot(doc, e)

    def drag(self, doc, e):           # it moves while pressed; called often: only do a little here
        self.dot(doc, e)

    def release(self, doc, e):        # everything since press becomes one History step
        pass

    def draw(self, view, e):          # what shows over the picture meanwhile, also while just pointing
        view.circle(e.x, e.y, self.s.size / 2)

    def dot(self, doc, e):
        n = self.s.size
        y, x = np.mgrid[0:n, 0:n] + 0.5 - n / 2
        soft = np.clip(n / 2 - np.hypot(x, y), 0, 1)
        dot = np.zeros((n, n, 4), np.float32)
        dot[..., :3] = self.app.foreground
        dot[..., 3] = soft * e.pressure
        doc.layer.paint(dot, e.x - n / 2, e.y - n / 2)
```

Also `start(self, doc, e)` once in the beginning, `hover(self, doc, e)`, `double_click(self, doc, e)`, and `key(self, doc, key)` ("enter", "escape", "left", "delete"...; return
False when it isn't for you; letters mostly pick another tool before they get here). `self.s` = the settings, `self.app` = as in commands.
**e**: `x`, `y`, `start_x`, `start_y` (where it was pressed), `last_x`, `last_y` (the time before; join them with a line, events can be far apart), `pressure` (0 to 1), `shift`, `ctrl`, `alt`.
**view**: `line(x1, y1, x2, y2, color, width)`, `circle(x, y, radius, color, width)`, `box(l, t, r, b, ...)`, `path([(x, y), ...], color, width, closed=False)`,
`text(x, y, "words", color)`, `picture(array, x, y, opacity)`; places are pixels of the picture, `view.zoom`.
Paint only small parts while dragging (`layer.paint`, `layer.pixels(x, y, w, h)`), and do slow work in `release`.
