"""Draws the picture with letters: dense ones where it is dark, thin ones where it is light."""
import numpy as np
from PIL import Image, ImageDraw, ImageFont
import pep

pep.plugin("ASCII Art", author="PhotoEditorPlus", about="Draws the picture with letters and signs.")

LETTERS = {
    "Classic": " .'`^,:;Il!i><~+_-?][}{1)(|/tfjrxnuvczXYUJCLQ0OZmwqpdbkhao*#MW&8%B@$",
    "Few signs": " .:-=+*#%@",
    "Numbers": " 1723456908",
    "Zeros and ones": " 01",
    "My own": "",
}


@pep.filter("ASCII Art", settings=[
    pep.slider("size", "Letter size", 5, 60, 12, " px"),
    pep.choice("letters", "Letters", list(LETTERS)),
    pep.text("own", "My own letters", "photo"),
    pep.choice("look", "Colors", ["Colors of the picture", "Letter and paper color", "Green screen"]),
    pep.color("ink", "Letter color", "#1a1a1a"),
    pep.color("paper", "Paper color", "#ffffff"),
    pep.slider("contrast", "Contrast", -50, 100, 20),
])
def ascii_art(image, s):
    high, wide = s.size, max(3, round(s.size * 0.6))
    ink, paper = {"Green screen": (pep.Color("#33ff66"), pep.Color("#06140a")),
                  "Colors of the picture": (None, pep.Color("#0c0c0c"))}.get(s.look, (s.ink, s.paper))
    letters = "".join(dict.fromkeys(" " + (LETTERS[s.letters] or s.own or "photo")))
    font = ImageFont.load_default(size=high * 0.95)
    tiles = []
    for c in letters:
        t = Image.new("L", (wide, high))
        ImageDraw.Draw(t).text((wide / 2, high / 2), c, fill=255, font=font, anchor="mm")
        tiles.append(np.asarray(t, np.float32) / 255)
    tiles.sort(key=lambda t: t.sum())
    tiles = np.stack(tiles)

    # The mean color of every cell. The picture is filled up to whole cells.
    a = image.rgba
    rows, cols = -(-image.height // high), -(-image.width // wide)
    a = np.pad(a, ((0, rows * high - image.height), (0, cols * wide - image.width), (0, 0)), mode="edge")
    cells = a.reshape(rows, high, cols, wide, 4).mean(axis=(1, 3))
    pep.progress(40)
    light = np.clip((cells[..., :3] @ np.array([0.299, 0.587, 0.114], np.float32) - 0.5) * (1 + s.contrast / 100) + 0.5, 0, 1)
    if ink is not None and sum(ink) < sum(paper):
        light = 1 - light  # dark letters on light paper: many strokes make it darker
    which = np.round(light * (len(tiles) - 1)).astype(int)
    drawn = tiles[which].transpose(0, 2, 1, 3).reshape(rows * high, cols * wide)[:image.height, :image.width, None]
    pep.progress(70)
    if ink is None:
        bright = cells[..., :3] / np.maximum(cells[..., :3].max(axis=2, keepdims=True), 0.25)
        ink = np.repeat(np.repeat(bright, high, axis=0), wide, axis=1)[:image.height, :image.width]
    else:
        ink = np.array(ink, np.float32)
    image.rgb = np.array(paper, np.float32) * (1 - drawn) + ink * drawn
