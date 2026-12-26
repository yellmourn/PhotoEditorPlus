"""What plug-ins for PhotoEditorPlus are written with. GUIDE.md beside this folder explains it with examples."""
import colorsys as _colorsys
import os as _os
import re as _re

import numpy as np

from . import _wire

__all__ = ["plugin", "filter", "command", "tool", "slider", "angle", "choice", "check", "color", "text", "file", "folder", "seed",
           "progress", "data_folder", "Color", "Picture", "Stopped", "Problem"]

API = 1
_least, _most = min, max  # (some functions below have settings called min and max)


class Stopped(BaseException):
    """The person pressed Stop."""


class Problem(Exception):
    """raise pep.Problem("...") to say in plain words why it can't be done."""


# ---------------------------------------------------------------------- what a plug-in is and adds

class _Registry:
    def __init__(self):
        self.info = {}
        self.filters = []
        self.commands = []
        self.tools = []


_registry = _Registry()
_job = None  # the _Job that is running


def plugin(name, version="1.0", author="", about="", needs=()):
    """Once, near the top. `needs` can hold "internet", "files" (write files anywhere) and "programs" (start programs):
    the person is asked for them before the plug-in is turned on."""
    _registry.info = {"name": str(name), "version": str(version), "author": str(author), "about": str(about)}


def _slug(name):
    return _re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-") or "x"


def _entry(name, run, about, settings, shortcut=""):
    settings = list(settings)
    keys = [s["key"] for s in settings]
    if len(set(keys)) != len(keys):
        raise Problem(f'"{name}" has two settings with the same name.')
    return {"id": _slug(name), "name": str(name), "about": str(about or ""), "settings": settings,
            "shortcut": str(shortcut or ""), "run": run}


def filter(name, about="", settings=(), shortcut=""):
    """@pep.filter("Name", settings=[...]) above `def run(image, s):` changes the pixels of a layer."""
    def wrap(f):
        _registry.filters.append(_entry(name, f, about or (f.__doc__ or "").strip(), settings, shortcut))
        return f
    return wrap


def command(name, about="", settings=(), shortcut="", document=True):
    """@pep.command("Name", settings=[...]) above `def run(app, s):` can do anything with the open pictures.
    document=False: it also works when no picture is open."""
    def wrap(f):
        e = _entry(name, f, about or (f.__doc__ or "").strip(), settings, shortcut)
        e["document"] = bool(document)
        _registry.commands.append(e)
        return f
    return wrap


def tool(name, about="", settings=(), cursor="cross", hint=""):
    """@pep.tool("Name", settings=[...]) above a class with press, drag, release, hover, double_click, key and draw."""
    def wrap(c):
        e = _entry(name, c, about or (c.__doc__ or "").strip(), settings)
        e["cursor"] = cursor
        e["hint"] = str(hint or "")
        e["hover"] = hasattr(c, "hover") or hasattr(c, "draw")
        e["keys"] = hasattr(c, "key")
        _registry.tools.append(e)
        return c
    return wrap


# ---------------------------------------------------------------------- settings

def _key(key):
    if not _re.fullmatch(r"[A-Za-z][A-Za-z0-9_]*", key):
        raise Problem(f'"{key}" can\'t be the name of a setting: use letters, digits and _.')
    return key


def _setting(kind, key, label, **more):
    return {"type": kind, "key": _key(key), "label": label or key.replace("_", " ").capitalize(), **more}


def slider(key, label="", min=0, max=100, default=None, suffix="", decimals=None):
    if default is None:
        default = min
    if decimals is None:
        decimals = 0 if all(float(v) == int(v) for v in (min, max, default)) and max - min > 2 else 2
    if not min < max:
        raise Problem(f'The slider "{key}" needs a max above its min.')
    return _setting("number", key, label, min=float(min), max=float(max), default=float(_least(max, _most(min, default))),
                    suffix=suffix, decimals=int(decimals))


def angle(key, label="", default=0):
    return _setting("angle", key, label, min=-180.0, max=180.0, default=float(default), suffix="°", decimals=0)


def choice(key, label="", options=(), default=None):
    options = [str(o) for o in options]
    if not options:
        raise Problem(f'The choice "{key}" has no options.')
    return _setting("choice", key, label, options=options, default=options.index(str(default)) if default is not None else 0)


def check(key, label="", default=False):
    return _setting("check", key, label, default=bool(default))


def color(key, label="", default="#ffffff"):
    return _setting("color", key, label, default=Color(default).hex)


def text(key, label="", default="", lines=False):
    return _setting("text", key, label, default=str(default), lines=bool(lines))


def file(key, label="", types="", save=False):
    """types like "*.png *.jpg"."""
    return _setting("file", key, label, default="", types=types, save=bool(save))


def folder(key, label=""):
    return _setting("folder", key, label, default="")


def seed(key="seed", label="Randomize"):
    return _setting("seed", key, label, default=1)


class Settings:
    """What the person chose, as s.name. Choices are the words, colors are Color, everything else is a plain value."""

    def __init__(self, specs, values):
        for d in specs:
            v = values.get(d["key"], d["default"])
            t = d["type"]
            if t == "choice":
                if isinstance(v, str):
                    v = d["options"].index(v) if v in d["options"] else d["default"]
                v = d["options"][_most(0, _least(int(v or 0), len(d["options"]) - 1))]
            elif t == "color":
                v = Color(v or d["default"])
            elif t in ("number", "angle"):
                v = float(v)
                if d["decimals"] == 0:
                    v = int(round(v))
            elif t == "seed":
                v = int(v or 1)
            elif t == "check":
                v = bool(v)
            else:
                v = str(v or "")
                if t in ("file", "folder") and v and _job:
                    _job.may_write(v)
            setattr(self, d["key"], v)

    def __repr__(self):
        return "Settings(" + ", ".join(f"{k}={v!r}" for k, v in vars(self).items()) + ")"


class Color(tuple):
    """Red, green and blue from 0 to 1. Color("#ff8800"), Color(1, 0.5, 0), c.hex, c.hsv, c.bytes"""

    def __new__(cls, *v):
        if len(v) == 1 and isinstance(v[0], str):
            h = v[0].lstrip("#")
            if len(h) == 3:
                h = "".join(c * 2 for c in h)
            if not _re.fullmatch(r"[0-9a-fA-F]{6}", h):
                raise Problem(f'"{v[0]}" is not a color. Write it like "#ff8800".')
            v = [int(h[i:i + 2], 16) / 255 for i in (0, 2, 4)]
        elif len(v) == 1:
            v = list(v[0])[:3]
        if len(v) != 3:
            raise Problem("A color needs red, green and blue.")
        return super().__new__(cls, (float(_most(0.0, _least(1.0, x))) for x in v))

    @classmethod
    def from_hsv(cls, h, s, v):
        """Each from 0 to 1."""
        return cls(*_colorsys.hsv_to_rgb(h % 1.0, s, v))

    @property
    def bytes(self):
        return tuple(int(round(x * 255)) for x in self)

    @property
    def hex(self):
        return "#%02x%02x%02x" % self.bytes

    @property
    def hsv(self):
        return _colorsys.rgb_to_hsv(*self)


# ---------------------------------------------------------------------- pixels

def _to_floats(a):
    a = np.asarray(a)
    if a.dtype == np.uint8:
        return a.astype(np.float32) / 255
    if a.dtype == np.uint16:
        return a.astype(np.float32) / 65535
    if a.dtype == bool:
        return a.astype(np.float32)
    return a.astype(np.float32, copy=False)


def _is_pil(v):
    return type(v).__module__.startswith("PIL.")


def _as_rgba(v):
    """Whatever a plug-in hands over (array or Pillow picture; gray, RGB or RGBA) as RGBA, in bytes or floats."""
    if isinstance(v, Picture):
        return v._array()
    if _is_pil(v):
        return np.asarray(v.convert("RGBA"))
    a = np.asarray(v)
    if a.ndim == 3 and a.shape[2] == 1:
        a = a[..., 0]
    if not (a.ndim == 2 or (a.ndim == 3 and a.shape[2] in (3, 4))) or 0 in a.shape:
        raise Problem(f"A picture has to be rows x columns, with 3 or 4 values for each pixel. This one is {' x '.join(map(str, a.shape))}.")
    if a.dtype != np.uint8:
        a = _to_floats(a)
    if a.ndim == 2:
        a = np.repeat(a[..., None], 3, axis=2)
    if a.shape[2] == 3:
        full = np.full(a.shape[:2] + (1,), 255 if a.dtype == np.uint8 else 1, a.dtype)
        a = np.concatenate([a, full], axis=2)
    return a


def _as_mask(v, shape):
    if _is_pil(v):
        v = np.asarray(v.convert("L"))
    a = np.asarray(v)
    if a.ndim == 3:
        a = a[..., 0]
    if a.shape != shape:
        raise Problem(f"The mask is {a.shape[1]} x {a.shape[0]} pixels, the picture {shape[1]} x {shape[0]}.")
    if a.dtype == np.uint8:
        return a
    return _to_bytes(_to_floats(a))


def _to_bytes(f):
    return (np.clip(np.nan_to_num(f), 0, 1) * 255 + 0.5).astype(np.uint8)


class Picture:
    """The pixels a filter changes.

    .rgb  .alpha  .rgba  .gray   floats from 0 to 1, rows first: image.rgb[y, x]
    .bytes                       the same as whole numbers from 0 to 255 (RGBA), quicker for large pictures
    .to_pil()  .from_pil(p)      for Pillow
    .width .height               .x .y = where it lies in the document, .document_width .document_height
    .foreground .background      the two colors of the tool bar
    """

    def __init__(self, pixels, x=0, y=0, document_size=None, foreground=(0, 0, 0), background=(1, 1, 1)):
        a = _as_rgba(pixels)
        self._f = a if a.dtype != np.uint8 else None
        self._b = a if a.dtype == np.uint8 else None
        self.deep = self._f is not None
        self.x, self.y = x, y
        self.height, self.width = a.shape[:2]
        self.document_width, self.document_height = document_size or (self.width, self.height)
        self.foreground, self.background = Color(foreground), Color(background)

    def _array(self):
        return self._b if self._b is not None else self._f

    def _floats(self):
        if self._f is None:
            self._f = _to_floats(self._b)
            self._b = None
        elif not self._f.flags.writeable:
            self._f = self._f.copy()
        return self._f

    @property
    def shape(self):
        return self.height, self.width

    @property
    def rgba(self):
        return self._floats()

    @rgba.setter
    def rgba(self, v):
        self._put(slice(0, 4), v)

    @property
    def rgb(self):
        return self._floats()[..., :3]

    @rgb.setter
    def rgb(self, v):
        v = _to_floats(v)
        self._put(slice(0, 3), v[..., None] if v.ndim == 2 and v.shape == self.shape else v)

    @property
    def alpha(self):
        return self._floats()[..., 3]

    @alpha.setter
    def alpha(self, v):
        self._put(3, v)

    @property
    def gray(self):
        """How bright each pixel is."""
        return self._floats()[..., :3] @ np.array([0.299, 0.587, 0.114], np.float32)

    def _put(self, where, v):
        f = self._floats()
        v = _to_floats(v)
        try:
            f[..., where] = v
        except ValueError:
            raise Problem(f"The new pixels don't have the size of the picture ({self.width} x {self.height}).") from None

    @property
    def bytes(self):
        if self._b is None:
            self._b = _to_bytes(self._f)
            self._f = None
        elif not self._b.flags.writeable:
            self._b = self._b.copy()
        return self._b

    @bytes.setter
    def bytes(self, v):
        self._take(_to_bytes(_to_floats(v)) if np.asarray(v).dtype != np.uint8 else v)

    def to_pil(self, mode="RGBA"):
        from PIL import Image
        return Image.fromarray(np.ascontiguousarray(self.bytes), "RGBA").convert(mode)

    def from_pil(self, p):
        self._take(p)

    def _take(self, v):
        a = _as_rgba(v)
        if a.shape[:2] != self.shape:
            raise Problem(f"The result is {a.shape[1]} x {a.shape[0]} pixels, but a filter has to keep the size "
                          f"({self.width} x {self.height}). A command can make new layers of any size.")
        has_alpha = not (_is_pil(v) and v.mode in ("RGB", "L", "1")) and not (hasattr(v, "ndim") and (v.ndim == 2 or v.shape[2] < 4))
        if not has_alpha:  # it gave colors only: what is see-through stays so
            a = a.copy()
            a[..., 3] = self._array()[..., 3] if self._array().dtype == a.dtype else (
                self.bytes[..., 3] if a.dtype == np.uint8 else self._floats()[..., 3])
        self._b, self._f = (a, None) if a.dtype == np.uint8 else (None, a)


# ---------------------------------------------------------------------- the running job

class _Job:
    def __init__(self, title, needs, folders):
        self.title = title
        self.needs = set(needs)
        self.folders = [_os.path.realpath(f) for f in folders]  # may be written to
        self.files = set()
        self.held = {}

    def may_write(self, path):
        p = _os.path.realpath(str(path))
        if _os.path.isdir(p):
            self.folders.append(p)
        else:
            self.files.add(p)

    def allowed(self, path):
        p = _os.path.realpath(str(path))
        if p in self.files:
            return True
        return any(p == f or p.startswith(f.rstrip("\\/") + _os.sep) for f in self.folders)


def _call(name, *args):
    _wire.send({"t": "call", "fn": name, "a": list(args)})
    while True:
        m = _wire.receive()
        if m.get("t") == "reply":
            if not m.get("ok"):
                raise Problem(m.get("error") or "That didn't work.")
            return m.get("value")


def progress(percent):
    """How far it is, from 0 to 100. Call it now and then in long work."""
    _wire.send({"t": "progress", "v": float(percent)})


def data_folder():
    """A folder of its own for the plug-in's files."""
    global _job
    job, _job = _job, None  # (the folder around it isn't the plug-in's)
    try:
        _os.makedirs(_registry.folder, exist_ok=True)
    finally:
        _job = job
    return _registry.folder


_registry.folder = ""

from ._document import App, Document, Layer, View, Event  # noqa: E402,F401
