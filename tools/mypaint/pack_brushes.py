#!/usr/bin/env python3
"""Packs the brushes of the mypaint-brushes package (CC0) for resources/mypaint:
   python3 pack_brushes.py <mypaint-brushes>/brushes <libmypaint>/brushsettings.json resources/mypaint
Settings that have their normal value are left out; the preview pictures go into one sheet."""
import json, os, re, sys
from PIL import Image

src, settings, out = sys.argv[1:4]
normal = {s["internal_name"]: s["default"] for s in json.load(open(settings))["settings"]}
names = {"classic": "Classic", "deevad": "Deevad", "experimental": "Experimental", "kaerhon_v1": "Kaerhon",
         "ramon": "Ramon", "tanda": "Tanda", "Dieterle": "Dieterle"}
order = []
for line in open(os.path.join(src, "order.conf"), encoding="utf-8"):
    line = line.strip().split("#1")[0]
    if "/" in line and line not in order:
        order.append(line)
for d in sorted(names):
    for f in sorted(os.listdir(os.path.join(src, d))):
        if f.endswith(".myb") and f"{d}/{f[:-4]}" not in order:
            order.append(f"{d}/{f[:-4]}")
CELL, COLS = 96, 14
found = [o for o in order if os.path.exists(os.path.join(src, o + ".myb")) and o.split("/")[0] in names]
sheet = Image.new("RGB", (CELL * COLS, CELL * ((len(found) + COLS - 1) // COLS)), "white")
brushes = []
for i, o in enumerate(found):
    data = json.load(open(os.path.join(src, o + ".myb"), encoding="utf-8"))
    keep = {}
    for k, v in data["settings"].items():
        inputs = {a: b for a, b in v.get("inputs", {}).items() if b}
        # (the pen pressure of "opaque_multiply" is there by itself, so an empty one has to be said)
        if inputs or k == "opaque_multiply" or abs(v["base_value"] - normal.get(k, 0)) > 1e-6:
            keep[k] = {"base_value": round(v["base_value"], 5)}
            if inputs:
                keep[k]["inputs"] = {a: [[round(q, 4) for q in p] for p in b] for a, b in inputs.items()}
    group, name = o.split("/")
    name = re.sub(r"[_]+", " ", name).strip()
    brushes.append({"name": name[0].upper() + name[1:], "group": names[group], "version": 3, "settings": keep})
    pic = os.path.join(src, o + "_prev.png")
    if os.path.exists(pic):
        p = Image.open(pic).convert("RGBA").resize((CELL, CELL), Image.LANCZOS)
        sheet.paste(p, (i % COLS * CELL, i // COLS * CELL), p)
json.dump({"cell": CELL, "columns": COLS, "brushes": brushes}, open(os.path.join(out, "brushes.json"), "w"), separators=(",", ":"))
sheet.save(os.path.join(out, "previews.jpg"), quality=86)
print(len(brushes), "brushes")
