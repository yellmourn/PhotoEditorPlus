"""Paint with confetti: paper bits in all colors, turned every way."""
import math
import random

from PIL import Image, ImageDraw
import pep

pep.plugin("Confetti Brush", author="PhotoEditorPlus", about="A brush that scatters paper bits.")

COLORS = {
    "Party": ["#ff4d6d", "#ffb703", "#ffe066", "#4cc9f0", "#4361ee", "#7ae582", "#c77dff"],
    "Pastel": ["#ffc8dd", "#ffafcc", "#bde0fe", "#a2d2ff", "#cdb4db", "#caffbf", "#fdffb6"],
    "Gold": ["#ffe9a8", "#f7cf5e", "#e2ab2c", "#c48a12", "#fff6d8"],
    "Tool bar colors": None,
}


@pep.tool("Confetti Brush", cursor="none", hint="Drag to scatter. More pressure with a pen: larger bits.", settings=[
    pep.slider("size", "Bits", 3, 100, 16, " px"),
    pep.slider("spread", "Spread", 5, 500, 90, " px"),
    pep.slider("amount", "Amount", 1, 100, 30),
    pep.choice("colors", "Colors", list(COLORS)),
    pep.choice("shape", "Shape", ["Mixed", "Strips", "Dots", "Stars"]),
])
class Confetti:
    def press(self, doc, e):
        self.colors = COLORS[self.s.colors] or [self.app.foreground.hex, self.app.background.hex]
        self.left = 0.0
        self.scatter(doc, e, 1)

    def drag(self, doc, e):
        self.scatter(doc, e, math.dist((e.last_x, e.last_y), (e.x, e.y)) / 12)

    def scatter(self, doc, e, steps):
        s = self.s
        self.left += steps * s.amount / 8
        count = min(int(self.left), 400)
        self.left -= int(self.left)
        if not count:
            return
        bits = []
        for _ in range(count):
            t, way, far = random.random(), random.uniform(0, math.tau), math.sqrt(random.random()) * s.spread / 2
            x = e.last_x + (e.x - e.last_x) * t + math.cos(way) * far
            y = e.last_y + (e.y - e.last_y) * t + math.sin(way) * far
            bits.append((x, y, s.size * random.uniform(0.5, 1) * (0.4 + 0.6 * e.pressure)))
        edge = s.size + 2
        w, h = doc.size
        left, top = max(0, int(min(b[0] for b in bits) - edge)), max(0, int(min(b[1] for b in bits) - edge))
        right, bottom = min(w, int(max(b[0] for b in bits) + edge)), min(h, int(max(b[1] for b in bits) + edge))
        if right <= left or bottom <= top:
            return
        big = 3  # drawn three times as large and made smaller: soft edges
        picture = Image.new("RGBA", ((right - left) * big, (bottom - top) * big))
        draw = ImageDraw.Draw(picture)
        for x, y, r in bits:
            shape = s.shape if s.shape != "Mixed" else random.choice(["Strips", "Strips", "Dots", "Stars"])
            turn = random.uniform(0, math.tau)
            r = r / 2
            if shape == "Dots":
                points = [(math.cos(a / 16 * math.tau) * r, math.sin(a / 16 * math.tau) * r * 0.8) for a in range(16)]
            elif shape == "Stars":
                points = [(math.cos(a / 10 * math.tau) * r * (1 if a % 2 else 0.45), math.sin(a / 10 * math.tau) * r * (1 if a % 2 else 0.45))
                          for a in range(10)]
            else:
                thin = r * random.uniform(0.25, 0.6)
                points = [(-r, -thin), (r, -thin), (r, thin), (-r, thin)]
            c, n = math.cos(turn), math.sin(turn)
            draw.polygon([((x - left + px * c - py * n) * big, (y - top + px * n + py * c) * big) for px, py in points], fill=random.choice(self.colors))
        doc.layer.paint(picture.resize((right - left, bottom - top), Image.Resampling.BOX), left, top)

    def draw(self, view, e):
        view.circle(e.x, e.y, self.s.spread / 2)
