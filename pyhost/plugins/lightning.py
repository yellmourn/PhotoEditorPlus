"""Drag to let lightning strike from one place to the other."""
import math
import random

import numpy as np
from PIL import Image, ImageDraw, ImageFilter
import pep

pep.plugin("Lightning", author="PhotoEditorPlus", about="A tool that draws lightning with branches and a glow.")


def bolt(rng, a, b, rough, depth):
    """A jagged line from a to b: the middle of every piece is pushed aside, again and again."""
    points = [a, b]
    push = math.dist(a, b) * rough
    for _ in range(depth):
        out = [points[0]]
        for p, q in zip(points, points[1:]):
            d = rng.gauss(0, push) / (math.dist(p, q) or 1)
            out += [((p[0] + q[0]) / 2 - (q[1] - p[1]) * d, (p[1] + q[1]) / 2 + (q[0] - p[0]) * d), q]
        points = out
        push *= 0.5
    return points


@pep.tool("Lightning Tool", hint="Drag from where the lightning starts to where it strikes. Another try: undo and drag again.", settings=[
    pep.slider("width", "Width", 1, 60, 6, " px"),
    pep.slider("branches", "Branches", 0, 12, 5),
    pep.slider("rough", "Jagged", 1, 40, 14, "%"),
    pep.slider("glow", "Glow", 0, 100, 60, "%"),
    pep.color("color", "Color", "#7db4ff"),
    pep.check("own_layer", "New layer", True),
])
class Lightning:
    def __init__(self):
        self.lines = []

    def plan(self, e):
        s, rng = self.s, random.Random(self.number)
        a, b = (e.start_x, e.start_y), (e.x, e.y)
        depth = max(3, min(9, int(math.log2(max(8, math.dist(a, b) / 4)))))
        main = bolt(rng, a, b, s.rough / 100, depth)
        self.lines = [(main, s.width)]
        for _ in range(s.branches):
            i = rng.randrange(len(main) * 3 // 4)
            left = math.dist(main[i], b) * rng.uniform(0.25, 0.7)
            way = math.atan2(b[1] - a[1], b[0] - a[0]) + rng.choice((-1, 1)) * rng.uniform(0.3, 0.9)
            end = main[i][0] + math.cos(way) * left, main[i][1] + math.sin(way) * left
            self.lines.append((bolt(rng, main[i], end, s.rough / 100, max(2, depth - 1)), max(1, s.width * rng.uniform(0.3, 0.55))))

    def press(self, doc, e):
        self.number = random.random()
        self.lines = []

    def drag(self, doc, e):
        self.plan(e)

    def release(self, doc, e):
        lines, self.lines = self.lines, []
        if math.dist((e.start_x, e.start_y), (e.x, e.y)) < 4 or not lines:
            return
        s = self.s
        edge = int(s.width * 5 + 8)
        xs, ys = [p[0] for l, _ in lines for p in l], [p[1] for l, _ in lines for p in l]
        w, h = doc.size
        left, top = max(0, int(min(xs)) - edge), max(0, int(min(ys)) - edge)
        right, bottom = min(w, int(max(xs)) + edge), min(h, int(max(ys)) + edge)
        if right <= left or bottom <= top:
            return
        mask = Image.new("L", (right - left, bottom - top))
        draw = ImageDraw.Draw(mask)
        for line, wide in lines:
            n = len(line)
            for i, (p, q) in enumerate(zip(line, line[1:])):  # thinner towards the end
                thin = max(1, round(wide * (1 - 0.6 * i / n)))
                p, q = (p[0] - left, p[1] - top), (q[0] - left, q[1] - top)
                draw.line([p, q], fill=255, width=thin)
                if thin > 3:
                    r = thin / 2
                    draw.ellipse([q[0] - r, q[1] - r, q[0] + r, q[1] + r], fill=255)
        core = np.asarray(mask.filter(ImageFilter.GaussianBlur(max(0.6, s.width * 0.12))), np.float32) / 255
        near = np.asarray(mask.filter(ImageFilter.GaussianBlur(s.width * 0.6 + 1)), np.float32) / 255
        far = np.asarray(mask.filter(ImageFilter.GaussianBlur(s.width * 1.8 + 3)), np.float32) / 255
        glow = np.clip((near * 0.9 + far * 1.6) * s.glow / 60, 0, 1)
        alpha = 1 - (1 - core) * (1 - glow * 0.9)
        white = np.clip(core + near * 0.25, 0, 1)[..., None]
        rgb = np.array(s.color, np.float32) * (1 - white) + white
        layer = doc.add_layer("Lightning") if s.own_layer else doc.layer
        if s.own_layer:
            layer.blend = "Screen"
        layer.paint(np.dstack([rgb, alpha]), left, top)

    def draw(self, view, e):
        for line, wide in self.lines:
            view.path(line, self.s.color.hex, max(1, wide * view.zoom * 0.5))
