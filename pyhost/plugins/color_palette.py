"""Finds the main colors of the picture and lays them out as swatches with their codes."""
import numpy as np
from PIL import Image
from scipy.cluster.vq import kmeans2
import pep

pep.plugin("Color Palette from Picture", author="PhotoEditorPlus", about="Finds the main colors of a picture and lays them out as swatches.")


def main_colors(picture, count):
    """The colors as a list, the most used first."""
    small = Image.fromarray(picture.bytes, "RGBA")
    small.thumbnail((160, 160))
    a = np.asarray(small, np.float64) / 255
    points = a[a[..., 3] > 0.5][:, :3]
    if len(points) == 0:
        raise pep.Problem("The picture is empty.")
    # Start from colors that are far apart, so that small bright spots count too.
    start = [points.mean(axis=0)]
    for _ in range(count - 1):
        far = np.min([((points - c) ** 2).sum(axis=1) for c in start], axis=0)
        start.append(points[np.argmax(far)])
    centers, which = kmeans2(points, np.array(start), iter=20, minit="matrix", missing="warn")
    used = np.bincount(which, minlength=count)
    return [pep.Color(centers[i]) for i in np.argsort(-used) if used[i] > 0]


@pep.command("Color Palette from Picture", settings=[
    pep.slider("count", "Colors", 2, 12, 6),
    pep.choice("place", "Put it", ["In a new picture", "Below the picture", "On new layers"]),
    pep.choice("order", "Order", ["Most used first", "Dark to light", "By hue"]),
    pep.check("codes", "Write the color codes", True),
])
def palette(app, s):
    doc = app.document
    colors = main_colors(doc.pixels(), s.count)
    if s.order == "Dark to light":
        colors.sort(key=lambda c: c.hsv[2] * (1 - c.hsv[1] / 3))
    elif s.order == "By hue":
        colors.sort(key=lambda c: (c.hsv[1] > 0.12, c.hsv[0], c.hsv[2]))
    w, h = doc.size
    strip = max(40, round(min(w, h) * 0.16))
    top = h - strip
    if s.place == "In a new picture":
        w, strip = 200 * len(colors), 240
        doc, top = app.new(w, strip, "Color Palette", "white"), 0
    elif s.place == "Below the picture":
        doc.canvas_size(w, h + strip, "top")
        top = h
    layers = []
    edges = np.round(np.linspace(0, w, len(colors) + 1)).astype(int)
    for c, left, right in zip(colors, edges, edges[1:]):
        layers.append(doc.add_layer(c.hex, np.broadcast_to(np.array(c, np.float32), (strip, right - left, 3)), left, top))
        if s.codes:
            size = max(6, min((right - left) / 6, strip / 4))
            light = c.bytes[0] * 0.3 + c.bytes[1] * 0.59 + c.bytes[2] * 0.11 > 140
            layers.append(doc.add_text(c.hex, left + size * 0.5, top + strip - size * 0.5, size, "#000000" if light else "#ffffff"))
    doc.add_group("Color palette", list(reversed(layers)))
