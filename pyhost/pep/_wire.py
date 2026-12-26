"""How a plug-in's process talks to PhotoEditorPlus. Plug-ins don't use this: they use `import pep`.

Every message: u32 length of the JSON text, u32 number of data blocks, the JSON text, then each block as u64 length + bytes.
Pictures in the JSON are {"$block": number, "w": width, "h": height, "kind": "rgba8" | "rgbaf" | "gray8"}.
"""
import json
import struct
import sys

import numpy as np

_in = None
_out = None


def open_streams():
    """Keeps the real stdin and stdout for messages; what a plug-in prints goes to stderr, which the program collects."""
    global _in, _out
    import os
    _in = os.fdopen(os.dup(0), "rb", buffering=1 << 20)
    _out = os.fdopen(os.dup(1), "wb", buffering=1 << 20)
    os.dup2(2, 1)
    null = os.open(os.devnull, os.O_RDONLY)
    os.dup2(null, 0)
    sys.stdin = open(os.devnull)
    sys.stdout = sys.stderr


class Closed(BaseException):
    """The program is gone."""


def _read(n):
    data = bytearray(n)
    view = memoryview(data)
    at = 0
    while at < n:
        got = _in.readinto(view[at:])
        if not got:
            raise Closed()
        at += got
    return data


def receive():
    size, count = struct.unpack("<II", _read(8))
    message = json.loads(_read(size).decode("utf-8")) if size else {}
    blocks = [_read(struct.unpack("<Q", _read(8))[0]) for _ in range(count)]
    return _unpack(message, blocks) if blocks else message


def send(message):
    blocks = []
    text = json.dumps(_pack(message, blocks), ensure_ascii=False, allow_nan=False).encode("utf-8", "replace")
    _out.write(struct.pack("<II", len(text), len(blocks)))
    _out.write(text)
    for b in blocks:
        _out.write(struct.pack("<Q", b.nbytes))
        _out.write(b.data)
    _out.flush()


def _unpack(v, blocks):
    if isinstance(v, dict):
        if "$block" in v:
            data = blocks[v["$block"]]
            kind, h, w = v["kind"], v["h"], v["w"]
            if kind == "gray8":
                return np.frombuffer(data, np.uint8).reshape(h, w)
            return np.frombuffer(data, np.uint8 if kind == "rgba8" else np.float32).reshape(h, w, 4)
        return {k: _unpack(x, blocks) for k, x in v.items()}
    if isinstance(v, list):
        return [_unpack(x, blocks) for x in v]
    return v


def _pack(v, blocks):
    if isinstance(v, np.ndarray):
        a = np.ascontiguousarray(v)
        kind = "gray8" if a.ndim == 2 else "rgba8" if a.dtype == np.uint8 else "rgbaf"
        blocks.append(a)
        return {"$block": len(blocks) - 1, "w": int(a.shape[1]), "h": int(a.shape[0]), "kind": kind}
    if isinstance(v, dict):
        return {str(k): _pack(x, blocks) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [_pack(x, blocks) for x in v]
    if isinstance(v, np.bool_):
        return bool(v)
    if isinstance(v, np.integer):
        return int(v)
    if isinstance(v, (float, np.floating)):
        f = float(v)
        return f if f == f and abs(f) != float("inf") else 0.0
    return v
