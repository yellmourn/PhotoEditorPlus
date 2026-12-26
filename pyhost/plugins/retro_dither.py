"""Draws the picture with the few colors of an old computer or handheld game, in a fine dot pattern."""
import numpy as np
import pep

pep.plugin("Retro Dither", author="PhotoEditorPlus", about="Few colors and a dot pattern, like on old computers and handheld games.")

PALETTES = {
    "Handheld green": ["#0f380f", "#306230", "#8bac0f", "#9bbc0f"],
    "Black and white": ["#000000", "#ffffff"],
    "Four grays": ["#101010", "#565656", "#a8a8a8", "#f4f4f4"],
    "Pink and cyan": ["#000000", "#ff55ff", "#55ffff", "#ffffff"],
    "Red and green": ["#000000", "#ff5555", "#55ff55", "#ffff55"],
    "Eight bright colors": ["#000000", "#0000ff", "#ff0000", "#ff00ff", "#00ff00", "#00ffff", "#ffff00", "#ffffff"],
    "Home computer (16 colors)": ["#000000", "#ffffff", "#8b4131", "#7bbdc5", "#8b41ac", "#6aac41", "#3931a4", "#d5de73", "#945a20", "#5a4100",
                                  "#bd736a", "#525252", "#838383", "#acee8b", "#7b73de", "#acacac"],
    "Sunset": ["#1b1035", "#4a1c5c", "#8c2a68", "#cf4b5f", "#f28157", "#fbbf6b", "#fff3c4"],
    "Two tool bar colors": None,
}


def dots(n):
    """The order in which the dots of an n x n tile are filled."""
    m = np.zeros((1, 1))
    while m.shape[0] < n:
        m = np.block([[4 * m, 4 * m + 2], [4 * m + 3, 4 * m + 1]])
    return (m + 0.5) / m.size - 0.5


@pep.filter("Retro Dither", settings=[
    pep.choice("palette", "Colors", list(PALETTES)),
    pep.slider("size", "Pixel size", 1, 32, 3, " px"),
    pep.slider("dots", "Dots", 0, 100, 60, "%"),
    pep.slider("contrast", "Contrast", -50, 100, 15),
])
def retro(image, s):
    colors = [pep.Color(c) for c in PALETTES[s.palette] or (image.foreground, image.background)]
    a, n = image.rgba, s.size
    # Large pixels: the middle of each block. The blocks start at the corner of the document.
    ys = np.clip((np.arange(image.height) + image.y) // n * n + n // 2 - image.y, 0, image.height - 1)
    xs = np.clip((np.arange(image.width) + image.x) // n * n + n // 2 - image.x, 0, image.width - 1)
    rows, row = np.unique(ys, return_inverse=True)
    cols, col = np.unique(xs, return_inverse=True)
    small = a[np.ix_(rows, cols)]
    rgb = (small[..., :3] - 0.5) * (1 + s.contrast / 100) + 0.5
    grid = dots(8)
    first_y, first_x = (rows[0] + image.y) // n, (cols[0] + image.x) // n
    pattern = grid[np.ix_((np.arange(len(rows)) + first_y) % 8, (np.arange(len(cols)) + first_x) % 8)]
    rgb = rgb + (pattern[..., None] * s.dots / 100 * 1.2 / max(1, len(colors) ** (1 / 2) - 0.4)).astype(np.float32)
    best = np.full(rgb.shape[:2], np.inf, np.float32)
    out = np.zeros_like(rgb)
    weight = np.array([0.3, 0.59, 0.11], np.float32)
    for i, c in enumerate(colors):
        c = np.array(c, np.float32)
        far = ((rgb - c) ** 2) @ weight
        closer = far < best
        best[closer] = far[closer]
        out[closer] = c
        pep.progress(100 * (i + 1) / len(colors))
    alpha = (small[..., 3:] > 0.5).astype(np.float32)
    image.rgba = np.concatenate([out, alpha], axis=2)[np.ix_(row, col)]
