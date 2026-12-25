#!/usr/bin/env python3
"""Writes resources/materials3d/materials.json: the materials of the 3D painting (format: src/model/SurfaceMaterial.h).

Sizes are measured in half diagonals of the model."""
import json, os

def pat(type, size, **k):
    return dict(type=type, size=size, **k)

def coat(name, color, rough, metal=0, bump=0, patterns=(), **k):
    c = dict(name=name, color=color, rough=rough, metal=metal)
    if bump: c["bump"] = bump
    if patterns: c["patterns"] = list(patterns)
    c.update(k)
    return c

def wear(kind, amount=0.5, soft=0.25, size=1.0, breakup=0.5, **k):
    return dict(kind=kind, amount=amount, soft=soft, size=size, breakup=breakup, **k)

out = []
def add(group, name, *coats):
    ident = name.lower().replace(" ", "-").replace("'", "")
    out.append(dict(id=ident, name=name, group=group, coats=list(coats)))

smudge = pat("noise", 0.35, lo=0.35, hi=0.8, rough=0.1)

# ---- metals
add("Metal", "Polished Steel", coat("Steel", "#c3c6ca", 0.14, 1, patterns=[smudge]))
add("Metal", "Brushed Steel", coat("Steel", "#b4b7bb", 0.34, 1, patterns=[pat("brushed", 0.16, lo=0.2, hi=0.8, rough=0.14, bump=0.05, color="#8f9296", mix=0.35)]))
add("Metal", "Cast Iron", coat("Iron", "#55575a", 0.62, 1, patterns=[pat("noise", 0.03, bump=0.3, rough=0.1), pat("noise", 0.25, lo=0.3, hi=0.8, color="#3d3e40", mix=0.6)]))
add("Metal", "Hammered Copper", coat("Copper", "#c9784f", 0.26, 1, patterns=[pat("dents", 0.09, bump=0.55, lo=0, hi=0.9), pat("noise", 0.3, lo=0.4, hi=0.8, color="#a85c37", mix=0.6, rough=0.12)]))
add("Metal", "Gold", coat("Gold", "#e6b657", 0.18, 1, patterns=[smudge]))
add("Metal", "Brass", coat("Brass", "#c9a35a", 0.3, 1, patterns=[pat("noise", 0.3, lo=0.35, hi=0.8, color="#a07c3c", mix=0.6, rough=0.15)]))
add("Metal", "Bronze", coat("Bronze", "#8f6b45", 0.36, 1, patterns=[pat("noise", 0.22, lo=0.3, hi=0.8, color="#5f452c", mix=0.7, rough=0.16)]))
add("Metal", "Dark Gunmetal", coat("Gunmetal", "#3c4046", 0.36, 1, patterns=[pat("noise", 0.02, rough=0.12, bump=0.05), smudge]))
add("Metal", "Tread Plate", coat("Plate", "#9b9ea2", 0.38, 1, patterns=[pat("tread", 0.09, bump=0.7, rough=-0.12, color="#c2c5c8", mix=0.6), pat("noise", 0.2, lo=0.4, hi=0.8, rough=0.2)]))
add("Metal", "Knurled Grip", coat("Grip", "#6d7075", 0.35, 1, patterns=[pat("knurl", 0.03, bump=0.8, color="#a2a5aa", mix=0.6)]))
add("Metal", "Perforated Sheet", coat("Sheet", "#a6a9ad", 0.34, 1, patterns=[pat("holes", 0.055, color="#08080a", mix=1, rough=0.5, metal=-1, bump=-0.8)]))

# ---- paint and plastic
add("Paint and Plastic", "Car Paint", coat("Car paint", "#a3121b", 0.16, 0.35, patterns=[pat("flakes", 0.006, lo=0.55, hi=1, color="#ff6a5e", mix=0.35, metal=0.3)]))
add("Paint and Plastic", "Pearl White", coat("Pearl", "#e9e7e2", 0.14, 0.15, patterns=[pat("flakes", 0.007, lo=0.5, hi=1, color="#c9dcf2", mix=0.35), pat("noise", 0.6, color="#f3e6ea", mix=0.5)]))
add("Paint and Plastic", "Matte Paint", coat("Paint", "#3f6f8f", 0.78, 0, patterns=[pat("noise", 0.03, bump=0.07, rough=0.05)]))
add("Paint and Plastic", "Glossy Enamel", coat("Enamel", "#1f6b46", 0.1, 0, patterns=[pat("noise", 0.12, bump=0.05)]))
add("Paint and Plastic", "Hard Plastic", coat("Plastic", "#d8d9da", 0.38, 0, patterns=[pat("noise", 0.012, bump=0.05, rough=0.06)]))
add("Paint and Plastic", "Textured Plastic", coat("Plastic", "#26282b", 0.62, 0, patterns=[pat("cracks", 0.022, bump=-0.35, lo=0.2, hi=1), pat("noise", 0.3, rough=0.1)]))
add("Paint and Plastic", "Rubber", coat("Rubber", "#1d1d1e", 0.86, 0, patterns=[pat("noise", 0.02, bump=0.1), pat("noise", 0.25, lo=0.4, hi=0.8, color="#323233", mix=0.5)]))
add("Paint and Plastic", "Carbon Fiber", coat("Carbon", "#17181a", 0.24, 0.25, patterns=[pat("carbon", 0.03, vary=0.7, color="#3e4146", mix=0.7, bump=0.12)]))
add("Paint and Plastic", "Warning Stripes", coat("Yellow", "#e8b012", 0.45, 0, patterns=[pat("stripes", 0.2, turn=45, lo=0.48, hi=0.52, color="#17171a", mix=1), pat("noise", 0.03, bump=0.05)]))

# ---- wood
add("Wood", "Oak", coat("Oak", "#b98a55", 0.55, 0, patterns=[pat("wood", 0.16, color="#7f5530", mix=0.75, bump=-0.14, rough=0.12)]))
add("Wood", "Dark Walnut", coat("Walnut", "#6d4529", 0.42, 0, patterns=[pat("wood", 0.15, color="#2f1b0f", mix=0.8, bump=-0.1, rough=0.1)]))
add("Wood", "Pine", coat("Pine", "#dcb67c", 0.6, 0, patterns=[pat("wood", 0.22, color="#b57d3e", mix=0.7, bump=-0.08), pat("spots", 0.34, lo=0.3, hi=1, color="#6e4320", mix=0.7)]))
add("Wood", "Floor Boards", coat("Boards", "#a87548", 0.45, 0, patterns=[pat("wood", 0.12, color="#74482a", mix=0.65, rough=0.1), pat("planks", 0.14, vary=0.3), pat("planks", 0.14, lo=1, hi=0, color="#1d120a", mix=0.9, bump=-0.7, rough=0.3)]))
add("Wood", "Weathered Wood", coat("Wood", "#8d857a", 0.86, 0, patterns=[pat("wood", 0.12, color="#4f4840", mix=0.8, bump=-0.4), pat("noise", 0.25, lo=0.4, hi=0.8, color="#a59c8c", mix=0.5)]))

# ---- leather and fabric
add("Leather and Fabric", "Brown Leather", coat("Leather", "#7a4728", 0.52, 0, patterns=[pat("cracks", 0.035, bump=-0.5, lo=0.1, hi=1, color="#4a2814", mix=0.6, warp=0.5), pat("noise", 0.3, lo=0.3, hi=0.8, color="#8f5936", mix=0.6, rough=0.12)]))
add("Leather and Fabric", "Black Leather", coat("Leather", "#201d1c", 0.42, 0, patterns=[pat("cracks", 0.03, bump=-0.5, lo=0.1, hi=1, warp=0.5), pat("noise", 0.3, rough=0.15)]))
add("Leather and Fabric", "Canvas", coat("Canvas", "#b9ab8d", 0.94, 0, patterns=[pat("weave", 0.018, bump=0.5, lo=0, hi=1, color="#d6cab0", mix=0.6), pat("noise", 0.4, color="#a39576", mix=0.4)]))
add("Leather and Fabric", "Denim", coat("Denim", "#2f4567", 0.93, 0, patterns=[pat("carbon", 0.013, bump=0.4, color="#6c83a6", mix=0.7), pat("noise", 0.3, lo=0.4, hi=0.8, color="#48628a", mix=0.5)]))
add("Leather and Fabric", "Wool", coat("Wool", "#94605c", 0.97, 0, patterns=[pat("noise", 0.03, bump=0.7, color="#b98681", mix=0.7), pat("noise", 0.012, bump=0.3)]))

# ---- stone and ground
add("Stone and Walls", "Concrete", coat("Concrete", "#96958f", 0.88, 0, patterns=[pat("noise", 0.35, lo=0.3, hi=0.75, color="#7c7b75", mix=0.7), pat("noise", 0.03, bump=0.16), pat("spots", 0.07, lo=0.5, hi=1, bump=-0.4, color="#6c6b66", mix=0.6)]))
add("Stone and Walls", "Plaster", coat("Plaster", "#e4dfd3", 0.92, 0, patterns=[pat("noise", 0.12, bump=0.3, warp=0.6), pat("noise", 0.03, bump=0.1), pat("noise", 0.5, color="#d2cab8", mix=0.5)]))
add("Stone and Walls", "White Marble", coat("Marble", "#ece9e4", 0.16, 0, patterns=[pat("noise", 0.5, color="#d3d0cc", mix=0.7), pat("veins", 0.5, warp=1.2, lo=0.82, hi=1, color="#77777a", mix=0.75), pat("veins", 0.2, warp=1, lo=0.88, hi=1, color="#a5a3a1", mix=0.6)]))
add("Stone and Walls", "Black Marble", coat("Marble", "#17181a", 0.14, 0, patterns=[pat("noise", 0.4, color="#2b2d30", mix=0.7), pat("veins", 0.45, warp=1.2, lo=0.86, hi=1, color="#d9d5cc", mix=0.8)]))
add("Stone and Walls", "Granite", coat("Granite", "#8d8782", 0.36, 0, patterns=[pat("flakes", 0.02, lo=0.6, hi=0.65, color="#3a3836", mix=0.8), pat("flakes", 0.016, lo=0.72, hi=0.76, color="#d8cfc6", mix=0.8, seed=9), pat("flakes", 0.03, lo=0.85, hi=0.88, color="#a56f5c", mix=0.7, seed=21)]))
add("Stone and Walls", "Rough Rock", coat("Rock", "#7b7469", 0.92, 0, patterns=[pat("cracks", 0.25, bump=-0.5, lo=0.4, hi=1, warp=0.8, color="#4c463d", mix=0.6), pat("noise", 0.2, bump=0.7, color="#9a9284", mix=0.5), pat("noise", 0.03, bump=0.25)]))
add("Stone and Walls", "Bricks", coat("Bricks", "#96482f", 0.86, 0, patterns=[pat("bricks", 0.09, vary=0.28), pat("noise", 0.03, bump=0.18, color="#7c3823", mix=0.5), pat("bricks", 0.09, lo=1, hi=0, color="#b9b0a2", mix=1, bump=-0.8, rough=0.08)]))
add("Stone and Walls", "Bathroom Tiles", coat("Tiles", "#dfe9ec", 0.12, 0, patterns=[pat("tiles", 0.16, vary=0.06), pat("tiles", 0.16, lo=1, hi=0, color="#8c8f8f", mix=1, bump=-0.7, rough=0.75)]))
add("Stone and Walls", "Terracotta", coat("Terracotta", "#b9633f", 0.88, 0, patterns=[pat("noise", 0.3, lo=0.3, hi=0.8, color="#cf8460", mix=0.6), pat("noise", 0.025, bump=0.14)]))

# ---- nature
add("Nature", "Moss", coat("Moss", "#4a6a26", 0.96, 0, patterns=[pat("noise", 0.035, bump=0.8, color="#7d9a3c", mix=0.8), pat("noise", 0.25, lo=0.35, hi=0.7, color="#33501c", mix=0.7)]))
add("Nature", "Sand", coat("Sand", "#cdb07c", 0.96, 0, patterns=[pat("flakes", 0.008, color="#a98a57", mix=0.6, bump=0.2), pat("noise", 0.3, bump=0.3, stretch=0.3, color="#dfc696", mix=0.5)]))
add("Nature", "Dry Mud", coat("Mud", "#7d6349", 0.94, 0, patterns=[pat("cracks", 0.2, warp=0.4, lo=0.55, hi=0.95, color="#33261a", mix=0.85, bump=-1), pat("noise", 0.05, bump=0.15), pat("noise", 0.3, color="#957a5c", mix=0.6)]))
add("Nature", "Snow", coat("Snow", "#f3f7fb", 0.72, 0, patterns=[pat("noise", 0.1, bump=0.35), pat("flakes", 0.007, lo=0.9, hi=1, rough=-0.5)]))
add("Nature", "Ice", coat("Ice", "#bfe0ec", 0.08, 0, patterns=[pat("cracks", 0.35, warp=0.6, lo=0.8, hi=1, color="#ffffff", mix=0.8, bump=-0.2), pat("noise", 0.3, color="#8cc0d8", mix=0.6)]))
add("Nature", "Reptile Skin", coat("Skin", "#5e7a45", 0.44, 0, patterns=[pat("cracks", 0.05, lo=0.35, hi=1, bump=-0.9, color="#27341b", mix=0.85), pat("noise", 0.4, lo=0.4, hi=0.6, color="#93924d", mix=0.7)]))

# ---- glowing
add("Glowing", "Neon Panels", coat("Panels", "#1c2430", 0.32, 0.6, patterns=[pat("hexagons", 0.1, lo=1, hi=0, color="#23e0e8", mix=1, glow="#19d8e8", bump=-0.3)]))
add("Glowing", "Lava", coat("Lava", "#1e1512", 0.9, 0, glow="#000000", patterns=[pat("noise", 0.05, bump=0.4), pat("cracks", 0.28, warp=0.9, lo=0.6, hi=0.95, color="#ff7a18", mix=1, glow="#ff5a08", bump=-0.6)]))

# ---- smart: they wear where the model does
steel = coat("Bare metal", "#a5a8ac", 0.32, 1, patterns=[pat("noise", 0.1, lo=0.3, hi=0.8, color="#7b7e82", mix=0.6, rough=0.2), pat("scratches", 0.12, rough=0.15)])
grime = coat("Grime", "#2a241c", 0.92, patterns=[pat("noise", 0.1, color="#4a4030", mix=0.6)], affect=dict(bump=0.3, metal=0.9, color=0.85), wear=wear("hollows", 0.42, 0.45))
def chipped(color, amount=0.42, metal=steel):
    c = dict(metal); c["bump"] = -0.14; c["wear"] = wear("edges", amount, 0.08, 1, 0.6); return c

add("Smart", "Painted Metal, Worn", coat("Paint", "#2f6d7a", 0.42, 0, patterns=[pat("noise", 0.03, bump=0.05), smudge]), chipped("", 0.42), grime)
add("Smart", "Army Vehicle", coat("Paint", "#5a6240", 0.76, 0, patterns=[pat("noise", 0.45, warp=0.6, lo=0.5, hi=0.54, color="#3c3a26", mix=0.9), pat("noise", 0.03, bump=0.05)]), chipped("", 0.4),
    coat("Dust", "#a8987a", 0.95, patterns=[pat("noise", 0.12, color="#8b7c60", mix=0.5)], affect=dict(bump=0.4, color=0.8, metal=0.9), wear=wear("dust", 0.4, 0.7)),
    coat("Mud", "#5b4630", 0.93, 0, 0.06, [pat("noise", 0.05, bump=0.25, color="#3f2f1f", mix=0.7)], wear=wear("bottom", 0.22, 0.3, 1, 0.8)))
add("Smart", "Rusty Iron", coat("Iron", "#5f6062", 0.5, 1, patterns=[pat("noise", 0.2, lo=0.3, hi=0.8, color="#46474a", mix=0.6, rough=0.15)]),
    coat("Rust", "#7a3b17", 0.92, 0, 0.08, [pat("noise", 0.12, lo=0.3, hi=0.7, color="#a85a22", mix=0.8), pat("noise", 0.03, bump=0.35, color="#4d2410", mix=0.5)], wear=wear("spots", 0.52, 0.12, 1, 0.8)),
    coat("Rust on edges", "#8f4a1b", 0.9, 0, 0.05, [pat("noise", 0.05, bump=0.3, color="#5a2b12", mix=0.7)], wear=wear("edges", 0.5, 0.2, 1, 0.9)),
    coat("Rust runs", "#7d431c", 0.85, affect=dict(bump=0.2, color=0.75, metal=0.7), wear=wear("drips", 0.5, reach=0.4)))
add("Smart", "Yellow Machine", coat("Paint", "#d99a12", 0.4, 0, patterns=[pat("noise", 0.03, bump=0.05), smudge]), chipped("", 0.46), coat("Grease", "#1c1814", 0.3, affect=dict(bump=0.2, color=0.9), wear=wear("hollows", 0.45, 0.4)),
    coat("Rust runs", "#6b3312", 0.85, affect=dict(bump=0.2, color=0.75, metal=0.9), wear=wear("drips", 0.32, reach=0.35)))
add("Smart", "Old Bronze", coat("Bronze", "#80603c", 0.34, 1, patterns=[pat("noise", 0.2, lo=0.3, hi=0.8, color="#523a22", mix=0.7, rough=0.15)]),
    coat("Patina", "#5c9c86", 0.88, 0, 0.04, [pat("noise", 0.06, color="#8cc4ae", mix=0.7, bump=0.2)], affect=dict(color=0.9), wear=wear("hollows", 0.56, 0.4, 1, 0.9)),
    coat("Patina runs", "#6fae98", 0.88, 0, affect=dict(bump=0.2, color=0.7, metal=0.8), wear=wear("drips", 0.45, reach=0.5)),
    coat("Rubbed bright", "#c79a5c", 0.22, 1, wear=wear("edges", 0.45, 0.3, 1, 0.3)))
add("Smart", "Dirty Plastic", coat("Plastic", "#c9c6bd", 0.42, 0, patterns=[pat("noise", 0.012, bump=0.05)]),
    coat("Rubbed edges", "#e6e4dc", 0.6, 0, affect=dict(bump=0), wear=wear("edges", 0.4, 0.3, 1, 0.5)), coat("Scratches", "#e9e8e2", 0.7, 0, -0.1, wear=wear("scratches", 0.55)), grime)
add("Smart", "Dusty Car Paint", coat("Car paint", "#16305e", 0.15, 0.35, patterns=[pat("flakes", 0.006, lo=0.55, hi=1, color="#5a8fe0", mix=0.35, metal=0.3)]),
    coat("Dust", "#b8aa90", 0.95, patterns=[pat("noise", 0.12, color="#9b8d76", mix=0.6)], affect=dict(bump=0.3, color=0.75, metal=0.9), wear=wear("dust", 0.55, 0.7)),
    coat("Road dirt", "#6d5a44", 0.93, affect=dict(bump=0.4, color=0.85), patterns=[pat("noise", 0.08, color="#4d3e2e", mix=0.6)], wear=wear("bottom", 0.25, 0.5, 1, 0.8)))
add("Smart", "Old Wooden Crate", coat("Boards", "#96704a", 0.82, 0, patterns=[pat("wood", 0.12, color="#5c4028", mix=0.75, bump=-0.3), pat("planks", 0.2, vary=0.25), pat("planks", 0.2, lo=1, hi=0, color="#17100a", mix=0.9, bump=-0.7)]),
    coat("Splintered edges", "#c3a274", 0.92, 0, -0.12, [pat("noise", 0.03, bump=0.3)], wear=wear("edges", 0.45, 0.2, 1, 0.8)), grime)
add("Smart", "Mossy Stone", coat("Stone", "#85817a", 0.9, 0, patterns=[pat("cracks", 0.22, bump=-0.4, lo=0.45, hi=1, warp=0.8, color="#55514a", mix=0.6), pat("noise", 0.15, bump=0.4, color="#a09b91", mix=0.5), pat("noise", 0.03, bump=0.2)]),
    coat("Moss", "#4a6a26", 0.96, 0, 0.12, [pat("noise", 0.03, bump=0.7, color="#7d9a3c", mix=0.8)], wear=wear("dust", 0.45, 0.25, 1, 0.9)),
    coat("Moss in corners", "#3c5a1f", 0.96, 0, 0.08, [pat("noise", 0.03, bump=0.6, color="#688438", mix=0.8)], wear=wear("hollows", 0.5, 0.25, 1, 0.8)))
add("Smart", "Worn Leather", coat("Leather", "#6b3b20", 0.5, 0, patterns=[pat("cracks", 0.035, bump=-0.5, lo=0.1, hi=1, color="#40210f", mix=0.6, warp=0.5)]),
    coat("Rubbed edges", "#b07b4f", 0.66, 0, affect=dict(bump=0.2, color=0.85), wear=wear("edges", 0.55, 0.5, 1, 0.5)), coat("Dark corners", "#23130a", 0.6, affect=dict(bump=0, color=0.7), wear=wear("hollows", 0.45, 0.6)))
add("Smart", "Snowed In", coat("Rock", "#6f6b66", 0.9, 0, patterns=[pat("noise", 0.15, bump=0.5, color="#8e8a83", mix=0.5), pat("noise", 0.03, bump=0.2)]),
    coat("Snow", "#f3f7fb", 0.72, 0, 0.3, [pat("noise", 0.1, bump=0.2)], wear=wear("dust", 0.6, 0.12, 1, 0.4)))
add("Smart", "Spaceship Hull", coat("Hull", "#c4c7ca", 0.4, 0.5, patterns=[pat("tiles", 0.24, vary=0.1), pat("tiles", 0.24, lo=0.6, hi=0.2, color="#4b4f55", mix=0.9, bump=-0.6), pat("tiles", 0.08, vary=0.05)]),
    chipped("", 0.35), coat("Scorched", "#1a1816", 0.85, affect=dict(bump=0, color=0.75), wear=wear("spots", 0.32, 0.5)), grime)

# ---- wear by itself, over whatever is there
def only(name, c): add("Wear", name, c)
only("Worn Edges", dict(chipped("", 0.45), name="Worn edges"))
only("Dirt in Corners", grime)
only("Dust", coat("Dust", "#b5a78f", 0.95, patterns=[pat("noise", 0.12, color="#9b8d76", mix=0.6)], affect=dict(bump=0.4, color=0.85, metal=0.9), wear=wear("dust", 0.5, 0.65)))
only("Rust Runs", coat("Rust runs", "#6b3312", 0.85, patterns=[pat("noise", 0.08, color="#8f4a1b", mix=0.7)], affect=dict(bump=0.3, color=0.85, metal=0.9), wear=wear("drips", 0.55, reach=0.5)))
only("Water Stains", coat("Stains", "#3a3a34", 0.4, affect=dict(bump=0, color=0.45, metal=0.3), wear=wear("drips", 0.6, size=1.8, reach=0.8)))
only("Rust Patches", coat("Rust", "#7a3b17", 0.92, 0, 0.08, [pat("noise", 0.12, lo=0.3, hi=0.7, color="#a85a22", mix=0.8), pat("noise", 0.03, bump=0.35, color="#4d2410", mix=0.5)], wear=wear("spots", 0.42, 0.1, 1, 0.8)))
only("Mud Splashes", coat("Mud", "#5b4630", 0.93, 0, 0.1, [pat("noise", 0.05, bump=0.3, color="#3f2f1f", mix=0.7)], wear=wear("bottom", 0.35, 0.15, 1, 1)))
only("Scratches", coat("Scratches", "#cfd0d2", 0.5, 0.6, -0.15, wear=wear("scratches", 0.6)))
only("Snow on Top", coat("Snow", "#f3f7fb", 0.72, 0, 0.3, [pat("noise", 0.1, bump=0.2)], wear=wear("dust", 0.6, 0.12, 1, 0.4)))
only("Moss on Top", coat("Moss", "#4a6a26", 0.96, 0, 0.12, [pat("noise", 0.03, bump=0.7, color="#7d9a3c", mix=0.8)], wear=wear("dust", 0.45, 0.25, 1, 0.9)))

here = os.path.dirname(os.path.abspath(__file__))
path = os.path.join(here, "../../resources/materials3d/materials.json")
with open(path, "w", encoding="utf-8") as f:
    f.write("{\"materials\": [\n" + ",\n".join(json.dumps(m, separators=(",", ":")) for m in out) + "\n]}\n")
print(len(out), "materials")
