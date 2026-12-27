"""Runs plug-ins for PhotoEditorPlus in a process of their own (src/PyPlugins.h starts it).

A plug-in that crashes, hangs or eats all memory never takes the program down with it. One job at a time:
  peek      reads what a file says about itself without running any of it
  describe  loads it and lists its filters, commands and tools with their settings
  filter, command, tool   run them
Messages: see pep/_wire.py.
"""
import ast
import hashlib
import importlib.util
import os
import sys
import tempfile
import traceback
import types

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import numpy as np  # noqa: E402

import pep  # noqa: E402
from pep import _wire  # noqa: E402

LIBRARIES = [os.path.realpath(p) for p in {sys.prefix, sys.base_prefix, sys.exec_prefix, os.path.dirname(os.__file__), os.path.dirname(np.__path__[0])}]

# ---------------------------------------------------------------------- what plug-ins may do
# A plug-in has to say when it wants to use the internet, start programs or write files outside its own folder, and the
# person sees that before turning it on. This keeps honest plug-ins to their word and catches mistakes. It is no wall
# against a harmful one: Python can't be locked up from the inside. That's why every new file has to be allowed first.

_WANTS = {"internet": "use the internet", "files": "write files outside its own folder", "programs": "start other programs"}
_NET = {"socket.connect", "socket.bind", "socket.sendto", "socket.getaddrinfo", "socket.gethostbyname", "urllib.Request", "http.client.connect",
        "ftplib.connect", "smtplib.connect"}
_RUN = {"subprocess.Popen", "os.system", "os.exec", "os.posix_spawn", "os.spawn", "os.startfile", "os.startfile/2", "pty.spawn", "winreg.SetValue",
        "winreg.CreateKey", "winreg.DeleteKey", "winreg.DeleteValue"}
_CHANGE = {"os.remove", "os.rename", "os.rmdir", "os.mkdir", "os.truncate", "os.link", "os.symlink", "shutil.rmtree", "shutil.move"}
_WRITE_FLAGS = os.O_WRONLY | os.O_RDWR | os.O_CREAT | os.O_TRUNC | os.O_APPEND
_checking = False


def _refuse(want):
    raise pep.Problem(f'This plug-in tried to {_WANTS[want]}, but it doesn\'t say so. Its plug-in line needs needs=["{want}"].')


def _guard(event, args):
    global _checking
    job = pep._job
    if job is None or _checking:
        return
    if event in _NET:
        if "internet" not in job.needs:
            _refuse("internet")
    elif event in _RUN:
        if "programs" not in job.needs:
            _refuse("programs")
    elif event == "ctypes.dlopen":
        name = args[0]
        if name and "programs" not in job.needs:
            _checking = True
            try:
                inside = os.path.isabs(str(name)) and any(os.path.realpath(str(name)).startswith(p) for p in LIBRARIES)
            finally:
                _checking = False
            if not inside:
                _refuse("programs")
    elif event == "open" or event in _CHANGE:
        if "files" in job.needs:
            return
        if event == "open":
            path, mode, flags = args
            if isinstance(path, int) or not ((mode and any(c in mode for c in "wax+")) or (mode is None and flags & _WRITE_FLAGS)):
                return
            paths = [path]
        else:
            paths = [p for p in args[:2] if isinstance(p, (str, bytes, os.PathLike))]
        _checking = True
        try:
            ok = all(job.allowed(os.fsdecode(p)) or os.fsdecode(p) == os.devnull for p in paths)
        finally:
            _checking = False
        if not ok:
            _refuse("files")


# ---------------------------------------------------------------------- loading

_loaded = {}  # path -> (hash of the text, registry)


def _main_file(path):
    return os.path.join(path, "__init__.py") if os.path.isdir(path) else path


def _load(job):
    path = job["path"]
    main = _main_file(path)
    with open(main, "rb") as f:
        code = f.read()
    # The program let the person allow exactly this text: nothing else is run.
    if job.get("hash") and hashlib.sha256(code).hexdigest() != job["hash"]:
        raise pep.Problem("The file was changed just now.")
    key = hashlib.sha256(code).hexdigest()
    have = _loaded.get(path)
    if have and have[0] == key:
        pep._registry = have[1]
        return have[1]
    reg = pep._Registry()
    reg.folder = job["data"]
    pep._registry = reg
    name = "plugin_" + "".join(c if c.isalnum() else "_" for c in os.path.splitext(os.path.basename(path))[0])
    for m in [m for m in sys.modules if m == name or m.startswith(name + ".")]:
        del sys.modules[m]
    if os.path.isdir(path):
        spec = importlib.util.spec_from_file_location(name, main, submodule_search_locations=[path])
        module = importlib.util.module_from_spec(spec)
    else:
        module = types.ModuleType(name)
        module.__file__ = main
    sys.modules[name] = module
    exec(compile(code, main, "exec"), module.__dict__)
    _loaded[path] = (key, reg)
    return reg


def _peek(job):
    """The docstring and the pep.plugin(...) line, read without running anything."""
    main = _main_file(job["path"])
    with open(main, "rb") as f:
        code = f.read()
    tree = ast.parse(code, main)
    info = {"about": (ast.get_docstring(tree) or "").strip(), "needs": [], "adds": 0, "pep": False}
    for n in ast.walk(tree):
        if isinstance(n, (ast.Import, ast.ImportFrom)):
            names = [a.name for a in n.names] if isinstance(n, ast.Import) else [n.module or ""]
            info["pep"] = info["pep"] or "pep" in names
        if not isinstance(n, ast.Call):
            continue
        f = n.func.attr if isinstance(n.func, ast.Attribute) else getattr(n.func, "id", "")
        if f in ("filter", "command", "tool"):
            info["adds"] += 1
        if f != "plugin":
            continue
        given = dict(zip(("name", "version", "author", "about", "needs"), n.args))
        given.update({k.arg: k.value for k in n.keywords})
        for k, v in given.items():
            try:
                v = ast.literal_eval(v)
            except ValueError:
                raise pep.Problem(f"The {k} in pep.plugin(...) has to be written out plainly.") from None
            if k == "needs":
                v = [v] if isinstance(v, str) else list(v)
                for w in v:
                    if w not in _WANTS:
                        raise pep.Problem(f'pep.plugin(needs=...) knows "internet", "files" and "programs", not "{w}".')
            info[k] = v
    return info


def _describe(job):
    reg = _load(job)

    def plain(e):
        return {k: v for k, v in e.items() if k != "run"}
    seen = set()
    for e in reg.filters + reg.commands + reg.tools:
        if e["id"] in seen:
            raise pep.Problem(f'Two things in it are called "{e["name"]}".')
        seen.add(e["id"])
    with open(_main_file(job["path"]), encoding="utf-8-sig", errors="replace") as f:
        code = f.read()
    for e in reg.filters:
        e["colors"] = ".foreground" in code or ".background" in code
    if not seen:
        raise pep.Problem("It adds no filter, command or tool.")
    return {"info": reg.info, "filters": [plain(e) for e in reg.filters], "commands": [plain(e) for e in reg.commands],
            "tools": [plain(e) for e in reg.tools]}


def _pick(entries, id):
    for e in entries:
        if e["id"] == id:
            return e
    raise pep.Problem("That isn't in the plug-in any more.")


# ---------------------------------------------------------------------- running

def _filter(job):
    e = _pick(_load(job).filters, job["id"])
    c = job["context"]
    picture = pep.Picture(job["pixels"], c["x"], c["y"], (c["w"], c["h"]), c["fg"], c["bg"])
    back = e["run"](picture, pep.Settings(e["settings"], job["settings"]))
    if back is not None and back is not picture:
        picture._take(back)
    a = picture._array()
    if picture.deep and a.dtype == np.uint8:
        a = pep._to_floats(a)
    elif not picture.deep and a.dtype != np.uint8:
        a = pep._to_bytes(a)
    if a.dtype != np.uint8:
        a = np.nan_to_num(a)
    return {"pixels": a}


def _command(job):
    e = _pick(_load(job).commands, job["id"])
    e["run"](pep.App(), pep.Settings(e["settings"], job["settings"]))
    return {}


_tools = {}


def _tool(job):
    reg = _load(job)
    e = _pick(reg.tools, job["id"])
    key = (job["path"], job["id"])
    have = _tools.get(key)
    if have is None or have[0] is not reg or job["event"]["kind"] == "start":
        have = _tools[key] = (reg, e["run"]())
    t = have[1]
    t.app = pep.App()
    t.settings = t.s = pep.Settings(e["settings"], job["settings"])
    doc = pep.Document(job["doc"])
    event = pep.Event(job["event"])
    kind = job["event"]["kind"]
    out = {}
    if kind == "double_click" and not hasattr(t, kind):
        kind = "press"
    f = getattr(t, kind, None)
    if f:
        used = f(doc, job["event"]["key"]) if kind == "key" else f(doc, event)
        out["used"] = used is not False
    else:
        out["used"] = False
    draw = getattr(t, "draw", None)
    if draw and kind not in ("stop",):
        view = pep.View(job["zoom"])
        draw(view, event)
        out["overlay"] = view._items
    return out


_jobs = {"peek": _peek, "describe": _describe, "filter": _filter, "command": _command, "tool": _tool}


def _where(e, path):
    """The last line of the plug-in's own file that had to do with it."""
    main = _main_file(path)
    if isinstance(e, SyntaxError) and e.lineno:
        return e.lineno, (e.text or "").strip()
    line = 0, ""
    for f in traceback.extract_tb(e.__traceback__):
        if os.path.normcase(f.filename) == os.path.normcase(main) or (os.path.isdir(path) and f.filename.startswith(path)):
            line = f.lineno, f.line or ""
    return line


def _words(e):
    if isinstance(e, pep.Problem):
        return str(e)
    if isinstance(e, MemoryError) or "Unable to allocate" in str(e):
        return "There wasn't enough memory for it on a picture this large."
    if isinstance(e, ModuleNotFoundError):
        return f'It needs "{e.name}", which isn\'t part of PhotoEditorPlus. Plug-ins can use numpy, scipy, Pillow and what comes with Python.'
    if isinstance(e, SyntaxError):
        return f"It isn't complete or has a typing mistake ({e.msg})."
    return f"{type(e).__name__}: {e}" if str(e) else type(e).__name__


def run(job):
    before = pep._job, pep._registry
    temp = tempfile.gettempdir()
    pep._job = None
    j = pep._Job(job.get("title", ""), job.get("needs", ()), [f for f in (job.get("data"), temp) if f])
    pep._job = j
    try:
        out = _jobs[job["kind"]](job)
        out.update(t="done", ok=True, held=list(j.held))
    except _wire.Closed:
        raise
    except BaseException as e:  # (SystemExit too: a plug-in must not end the process quietly)
        line, code = _where(e, job["path"])
        out = {"t": "done", "ok": False, "held": list(j.held), "error": _words(e), "plain": isinstance(e, pep.Problem), "line": line, "code": code,
               "details": "".join(traceback.format_exception(e))[-6000:]}
    finally:
        pep._job, pep._registry = before
    _wire.send(out)


def main():
    _wire.open_streams()
    trace = "PEP_PLUGIN_TRACE" in os.environ
    if trace:
        import faulthandler
    sys.addaudithook(_guard)
    _wire.send({"t": "ready", "python": sys.version.split()[0], "numpy": np.__version__, "api": pep.API})
    try:
        while True:
            job = _wire.receive()
            if trace:
                faulthandler.dump_traceback_later(5, repeat=True, file=sys.stderr)
            run(job)
            if trace:
                faulthandler.cancel_dump_traceback_later()
    except _wire.Closed:
        pass
    os._exit(0)


main()
