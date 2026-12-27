"""The open pictures, for commands and tools."""
import os

import numpy as np

import pep

_BLENDS = ["Pass Through", "Normal", "Dissolve", "Darken", "Multiply", "Color Burn", "Linear Burn", "Darker Color", "Lighten", "Screen",
           "Color Dodge", "Linear Dodge", "Lighter Color", "Overlay", "Soft Light", "Hard Light", "Vivid Light", "Linear Light", "Pin Light",
           "Hard Mix", "Difference", "Exclusion", "Subtract", "Divide", "Hue", "Saturation", "Color", "Luminosity"]


def _hex(c):
    return pep.Color(c).hex[1:]


def _check_write(path):
    if not pep._job.allowed(path) and "files" not in pep._job.needs:
        raise pep.Problem('This plug-in may not write there. Let the person pick the place with app.choose_save(), or add needs=["files"].')


class App:
    """The program: app.document, app.open(...), app.ask(...), app.menu(...)"""

    @property
    def version(self):
        return pep._call("version")

    # ---- pictures
    @property
    def document(self):
        """The picture in front, or None."""
        i = pep._call("active")
        return Document(i) if i else None

    @property
    def documents(self):
        return [Document(i) for i in pep._call("documents")]

    def open(self, path):
        return Document(pep._call("open", os.path.abspath(path)))

    def new(self, width, height, name="", background="transparent", dpi=72, bits=8):
        """background: "transparent", "white" or a color."""
        plain = {"transparent": 2, "white": 0}.get(background)
        d = Document(pep._call("newDocument", {"w": int(width), "h": int(height), "name": name, "dpi": float(dpi), "bits": int(bits), "mode": 3,
                                               "fill": 2 if plain is None else plain}))
        if plain is None:
            d.layer.set_pixels(np.broadcast_to(np.array(pep.Color(background), np.float32), (int(height), int(width), 3)))
        return d

    # ---- colors
    @property
    def foreground(self):
        return pep.Color(pep._call("color", True))

    @foreground.setter
    def foreground(self, c):
        pep._call("setColor", True, _hex(c))

    @property
    def background(self):
        return pep.Color(pep._call("color", False))

    @background.setter
    def background(self, c):
        pep._call("setColor", False, _hex(c))

    # ---- talking to the person
    def alert(self, text, title=""):
        pep._call("alert", str(text), title or pep._job.title)

    def confirm(self, text, title=""):
        return pep._call("confirm", str(text), False, title or pep._job.title)

    def ask(self, text, default="", title=""):
        """What the person typed, or None after Cancel."""
        return pep._call("prompt", str(text), str(default), title or pep._job.title)

    def choose_file(self, title="Choose a File", types=""):
        """types like "*.png *.jpg". None after Cancel."""
        r = pep._call("askFiles", title, _types(types), False)
        return r[0] if r else None

    def choose_files(self, title="Choose Files", types=""):
        return pep._call("askFiles", title, _types(types), True)

    def choose_save(self, title="Save As", name=""):
        r = pep._call("askSave", title, name)
        if r:
            pep._job.may_write(r)
        return r or None

    def choose_folder(self, title="Choose a Folder"):
        r = pep._call("askFolder", title, "")
        if r:
            pep._job.may_write(r)
        return r or None

    # ---- everything else the program can do
    def menu(self, path):
        """A menu command by its place: app.menu("Image/Auto Tone")"""
        _hold_active()
        pep._call("menu", path)

    def filter(self, id, **settings):
        """One of the program's own filters on the active layer: app.filter("gaussianBlur", radius=8)"""
        _hold_active()
        d = pep._call("active")
        pep._call("layerOp", d, pep._call("doc", d)["active"], "filter", {"id": id, "params": settings})

    def action(self, set, name):
        """Plays an action of the Actions panel."""
        _hold_active()
        pep._call("playAction", set, name)

    @property
    def fonts(self):
        """The names of the fonts that are installed."""
        return sorted({f["family"] for f in pep._call("fonts")})


def _types(types):
    return f"Files:{';'.join(types.split())},All files:*.*" if types else ""


def _hold(id):
    if id not in pep._job.held:
        pep._job.held[id] = True
        pep._call("hold", id)


def _hold_active():
    if i := pep._call("active"):
        _hold(i)


class Document:
    def __init__(self, id):
        self._id = id

    def __eq__(self, o):
        return isinstance(o, Document) and o._id == self._id

    def __hash__(self):
        return self._id

    def __repr__(self):
        return f"Document({self.name!r}, {self.width} x {self.height})"

    def _get(self, key):
        d = pep._call("doc", self._id)
        if not d.get("ok"):
            raise pep.Problem("This picture is closed.")
        return d[key]

    def _op(self, op, **a):
        _hold(self._id)
        return pep._call("docOp", self._id, op, a)

    name = property(lambda self: self._get("name"))
    path = property(lambda self: self._get("path") or None)
    width = property(lambda self: self._get("width"))
    height = property(lambda self: self._get("height"))
    dpi = property(lambda self: self._get("dpi"))
    bits = property(lambda self: self._get("bits"))

    @property
    def size(self):
        d = pep._call("doc", self._id)
        return d["width"], d["height"]

    def activate(self):
        pep._call("activate", self._id)

    # ---- pixels of the whole picture
    def pixels(self, x=0, y=0, width=None, height=None):
        """What the picture looks like with all its layers, as a Picture."""
        return _picture(self._id, "", x, y, width, height)

    # ---- layers
    @property
    def layer(self):
        """The active layer."""
        return Layer(self._id, self._get("active"))

    @layer.setter
    def layer(self, l):
        pep._call("docOp", self._id, "activeLayer", {"id": l._key})

    @property
    def tree(self):
        """The top level of the Layers panel, topmost first; groups have .children."""
        return [Layer(self._id, k) for k in pep._call("children", self._id, "")]

    @property
    def layers(self):
        """Every layer that isn't a group, topmost first."""
        return [l for l in self.all_layers if not l.is_group]

    @property
    def all_layers(self):
        out = []

        def walk(ls):
            for l in ls:
                out.append(l)
                if l.is_group:
                    walk(l.children)
        walk(self.tree)
        return out

    def find(self, name):
        """The topmost layer with this name, or None."""
        return next((l for l in self.all_layers if l.name == name), None)

    def add_layer(self, name="", pixels=None, x=0, y=0):
        """A new layer above the active one, empty or with these pixels (array, Picture or Pillow picture)."""
        _hold(self._id)
        if pixels is None:
            l = Layer(self._id, pep._call("addLayer", self._id, "", False))
            if name:
                l.name = name
            return l
        return Layer(self._id, pep._call("addPixels", self._id, str(name), pep._as_rgba(pixels), int(round(x)), int(round(y))))

    def add_group(self, name="", layers=()):
        """A new group, with these layers in it."""
        _hold(self._id)
        g = Layer(self._id, pep._call("addLayer", self._id, "", True))
        if name:
            g.name = name
        for l in reversed(list(layers)):
            l.move_into(g)
        return g

    def add_text(self, text, x=None, y=None, size=48, color="#000000", font=""):
        """A type layer that can still be edited. x, y = the left end of the line the letters stand on."""
        _hold(self._id)
        l = Layer(self._id, pep._call("addLayer", self._id, "", False))
        l._op("makeText")
        for k, v in (("contents", str(text)), ("size", float(size)), ("color", _hex(color))):
            l._op("text", key=k, value=v)
        if font:
            l._op("text", key="font", value=font)
        if x is not None or y is not None:
            l._op("text", key="position", value=[float(x or 0), float(y if y is not None else size)])
        l.name = str(text).splitlines()[0][:40] if str(text).strip() else "Text"
        return l

    def flatten(self):
        self._op("flatten")

    def merge_visible(self):
        self._op("mergeVisible")

    # ---- selection
    @property
    def selection(self):
        """How much each pixel is selected (floats from 0 to 1), or None when nothing is selected."""
        m = pep._call("selection", self._id)
        return None if m is None else pep._to_floats(m)

    @selection.setter
    def selection(self, mask):
        _hold(self._id)
        w, h = self.size
        pep._call("setSelection", self._id, None if mask is None else pep._as_mask(mask, (h, w)))

    @property
    def selection_box(self):
        """(left, top, right, bottom) around the selection, or None."""
        return tuple(self._get("selection")) or None

    def select_box(self, left, top, right, bottom):
        w, h = self.size
        m = np.zeros((h, w), np.uint8)
        m[max(0, int(top)):max(0, int(bottom)), max(0, int(left)):max(0, int(right))] = 255
        self.selection = m

    # ---- the whole picture
    def resize(self, width, height):
        self._op("imageSize", w=int(width), h=int(height), method=6)

    def canvas_size(self, width, height, anchor="center"):
        """anchor: "center", "top left", "bottom"... = where the picture stays."""
        a = anchor.lower()
        col = 0 if "left" in a else 2 if "right" in a else 1
        row = 0 if "top" in a else 2 if "bottom" in a else 1
        self._op("canvasSize", w=int(width), h=int(height), anchor=row * 3 + col)

    def crop(self, left, top, right, bottom):
        self._op("crop", l=left, t=top, r=right, b=bottom)

    def rotate(self, degrees):
        self._op("rotate", angle=float(degrees))

    def flip(self, horizontal=True):
        self._op("flip", horizontal=bool(horizontal))

    @property
    def guides(self):
        """[("vertical", 100.0), ("horizontal", 50.0), ...]"""
        return [("vertical" if v else "horizontal", at) for v, at in self._get("guides")]

    def add_guide(self, direction, at):
        self._op("guide", vertical=direction.lower().startswith("v"), at=float(at))

    # ---- files
    def save(self, path=None, quality=90, copy=True):
        """Without a path: into its own file. With one: a copy there (the ending .png, .jpg, .psd... says which kind)."""
        self._finish()
        if path is None:
            path = self.path
            if not path:
                raise pep.Problem("This picture has no file yet: save(path) needs a place.")
            _check_write(path)
            pep._call("docOp", self._id, "save", {})
            return
        path = os.path.abspath(path)
        _check_write(path)
        pep._call("docOp", self._id, "saveAs", {"path": path, "quality": int(quality), "copy": bool(copy)})

    def duplicate(self, name="", merged=False):
        return Document(pep._call("docOp", self._id, "duplicate", {"name": name, "merged": bool(merged)}))

    def close(self, save=None):
        """save: True = save changes, False = throw them away, None = ask the person."""
        self._finish()
        if save:
            _check_write(self.path or "")
        pep._call("docOp", self._id, "close", {"how": 2 if save is None else 0 if save else 1})

    def _finish(self):
        if pep._job.held.pop(self._id, None):
            pep._call("letGo", self._id, pep._job.title, True)


def _picture(doc, layer, x, y, width, height):
    d = pep._call("doc", doc)
    if not d.get("ok"):
        raise pep.Problem("This picture is closed.")
    x, y = int(x), int(y)
    w = d["width"] - x if width is None else int(width)
    h = d["height"] - y if height is None else int(height)
    if w < 1 or h < 1:
        raise pep.Problem("That part of the picture is empty.")
    return pep.Picture(pep._call("pixels", doc, layer, [x, y, w, h]), x, y, (d["width"], d["height"]))


class Layer:
    def __init__(self, doc, key):
        self._doc = doc
        self._key = key

    def __eq__(self, o):
        return isinstance(o, Layer) and (o._doc, o._key) == (self._doc, self._key)

    def __hash__(self):
        return hash((self._doc, self._key))

    def __repr__(self):
        return f"Layer({self.name!r})"

    def _get(self, key):
        return pep._call("layer", self._doc, self._key)[key]

    def _set(self, key, value):
        _hold(self._doc)
        pep._call("setLayer", self._doc, self._key, key, value)

    def _op(self, op, **a):
        _hold(self._doc)
        return pep._call("layerOp", self._doc, self._key, op, a)

    document = property(lambda self: Document(self._doc))
    name = property(lambda self: self._get("name"), lambda self, v: self._set("name", str(v)))
    visible = property(lambda self: self._get("visible"), lambda self, v: self._set("visible", bool(v)))
    opacity = property(lambda self: round(self._get("opacity")), lambda self, v: self._set("opacity", float(v)), doc="0 to 100")
    locked = property(lambda self: self._get("locked"), lambda self, v: self._set("locked", bool(v)))
    clipped = property(lambda self: self._get("clipped"), lambda self, v: self._set("clipped", bool(v)))
    is_group = property(lambda self: self._get("group"))
    is_background = property(lambda self: self._get("background"), lambda self, v: self._set("background", bool(v)))

    @property
    def kind(self):
        """"pixels", "group", "text", "smart object", "shape or fill" or "adjustment"."""
        l = pep._call("layer", self._doc, self._key)
        if l["group"]:
            return "group"
        return {"NORMAL": "pixels", "TEXT": "text", "SMARTOBJECT": "smart object", "SOLIDFILL": "shape or fill", "GRADIENTFILL": "shape or fill",
                "PATTERNFILL": "shape or fill"}.get(l["kind"], "adjustment")

    @property
    def blend(self):
        return _BLENDS[self._get("blend")]

    @blend.setter
    def blend(self, name):
        want = str(name).lower().replace(" (add)", "")
        for i, b in enumerate(_BLENDS):
            if b.lower() == want:
                return self._set("blend", i)
        raise pep.Problem(f'There is no blending mode "{name}". There are: {", ".join(_BLENDS)}.')

    @property
    def box(self):
        """(left, top, right, bottom) of what shows."""
        return tuple(self._get("bounds"))

    @property
    def children(self):
        return [Layer(self._doc, k) for k in pep._call("children", self._doc, self._key)] if self.is_group else []

    @property
    def parent(self):
        k = self._get("parent")
        return Layer(self._doc, k) if k else None

    @property
    def text(self):
        """The words of a type layer (None for other layers)."""
        t = pep._call("layer", self._doc, self._key).get("text")
        return t["contents"] if t else None

    @text.setter
    def text(self, v):
        self._op("text", key="contents", value=str(v))

    # ---- pixels
    def pixels(self, x=0, y=0, width=None, height=None):
        """A copy of the layer's pixels as large as the document (or just this part of it), as a Picture."""
        return _picture(self._doc, self._key, x, y, width, height)

    def set_pixels(self, pixels, x=None, y=None):
        """Puts these pixels in place of the old ones. x, y: where (a Picture knows it by itself)."""
        _hold(self._doc)
        x = getattr(pixels, "x", 0) if x is None else x
        y = getattr(pixels, "y", 0) if y is None else y
        pep._call("setPixels", self._doc, self._key, pep._as_rgba(pixels), int(round(x)), int(round(y)))

    def paint(self, pixels, x, y, opacity=1.0):
        """Lays these pixels over the old ones, like a stamp. Only the part it touches is redrawn."""
        _hold(self._doc)
        pep._call("paint", self._doc, self._key, pep._as_rgba(pixels), int(round(x)), int(round(y)), float(opacity))

    @property
    def mask(self):
        """The layer mask as large as the document (1 shows, 0 hides), or None."""
        m = pep._call("mask", self._doc, self._key)
        return None if m is None else pep._to_floats(m)

    @mask.setter
    def mask(self, m):
        _hold(self._doc)
        w, h = self.document.size
        pep._call("setMask", self._doc, self._key, None if m is None else pep._as_mask(m, (h, w)))

    # ---- moving and changing
    def move(self, dx, dy):
        self._op("translate", x=float(dx), y=float(dy))

    def move_to(self, x, y):
        b = self.box
        self.move(x - b[0], y - b[1])

    def scale(self, percent, percent_y=None):
        self._op("resize", w=float(percent), h=float(percent if percent_y is None else percent_y), anchor=4)

    def rotate(self, degrees):
        self._op("rotate", angle=float(degrees), anchor=4)

    def rasterize(self):
        self._op("rasterize")

    def duplicate(self, to=None):
        """A copy in this picture, or in another one."""
        d = to._id if to else self._doc
        if to:
            _hold(to._id)
        return Layer(d, self._op("duplicate", toDoc=d))

    def delete(self):
        self._op("remove")

    def move_above(self, other):
        self._op("move", to=other._key, where="PLACEBEFORE")

    def move_below(self, other):
        self._op("move", to=other._key, where="PLACEAFTER")

    def move_into(self, group):
        self._op("move", to=group._key, where="PLACEINSIDE")

    def activate(self):
        self.document.layer = self


class Event:
    """Where the pointer is. x, y are pixels of the picture; start_x, start_y where it was pressed; last_x, last_y the time before."""

    def __init__(self, d):
        self.x, self.y = d["x"], d["y"]
        self.start_x, self.start_y = d["sx"], d["sy"]
        self.last_x, self.last_y = d["lx"], d["ly"]
        self.pressure = d["p"]
        self.shift, self.ctrl, self.alt = d["shift"], d["ctrl"], d["alt"]
        self.right = d["right"]


class View:
    """What a tool draws over the picture while it is used. Nothing of it stays in the picture."""

    def __init__(self, zoom):
        self.zoom = zoom
        self._items = []

    def line(self, x1, y1, x2, y2, color="#ffffff", width=1.5):
        self._items.append(["line", float(x1), float(y1), float(x2), float(y2), pep.Color(color).hex, float(width)])

    def circle(self, x, y, radius, color="#ffffff", width=1.5):
        self._items.append(["circle", float(x), float(y), float(radius), pep.Color(color).hex, float(width)])

    def box(self, left, top, right, bottom, color="#ffffff", width=1.5):
        self._items.append(["box", float(left), float(top), float(right), float(bottom), pep.Color(color).hex, float(width)])

    def path(self, points, color="#ffffff", width=1.5, closed=False):
        self._items.append(["path", [[float(x), float(y)] for x, y in points], bool(closed), pep.Color(color).hex, float(width)])

    def text(self, x, y, text, color="#ffffff"):
        self._items.append(["text", float(x), float(y), str(text), pep.Color(color).hex])

    def picture(self, pixels, x, y, opacity=1.0):
        a = pep._as_rgba(pixels)
        self._items.append(["picture", float(x), float(y), float(opacity), a if a.dtype == np.uint8 else pep._to_bytes(a)])
