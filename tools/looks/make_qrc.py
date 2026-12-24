#!/usr/bin/env python3
"""Lists every picture of resources/looks in resources/looks.qrc (run after adding or removing one)."""
import pathlib

root = pathlib.Path(__file__).resolve().parents[2] / "resources"
files = sorted(p.relative_to(root).as_posix() for p in (root / "looks").rglob("*.svg"))
lines = ["<RCC>", '    <qresource prefix="/">', *(f"        <file>{f}</file>" for f in files), "    </qresource>", "</RCC>", ""]
(root / "looks.qrc").write_text("\n".join(lines))
print(len(files), "pictures")
