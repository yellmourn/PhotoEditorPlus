"""Sorts stretches of pixels by brightness, so that the picture seems to melt or run in streaks."""
import numpy as np
import pep

pep.plugin("Pixel Sort", author="PhotoEditorPlus", about="Sorts stretches of pixels by brightness: a glitch look with long streaks.")


@pep.filter("Pixel Sort", settings=[
    pep.choice("direction", "Direction", ["Down", "Up", "Right", "Left"]),
    pep.slider("dark", "From brightness", 0, 100, 25, "%"),
    pep.slider("light", "To brightness", 0, 100, 80, "%"),
    pep.slider("longest", "Longest streak", 1, 100, 60, "%"),
    pep.slider("amount", "Amount", 0, 100, 100, "%"),
])
def pixel_sort(image, s):
    """Pixels between the two brightness values are sorted; darker and lighter ones stay where they are."""
    a = image.rgba
    before = a
    if s.direction in ("Down", "Up"):
        a = a.swapaxes(0, 1)
    light = a[..., :3] @ np.array([0.299, 0.587, 0.114], np.float32)
    low, high = sorted((s.dark / 100, s.light / 100))
    inside = (light >= low) & (light <= high) & (a[..., 3] > 0)
    length = max(2, a.shape[1] * s.longest // 100)
    cut = ~inside
    cut[:, 1:] |= cut[:, :-1]
    # Long streaks are cut here and there, at another place in every row.
    where = (np.arange(a.shape[1]) + np.random.default_rng(1).integers(0, length, (a.shape[0], 1))) % length
    cut |= where == 0
    streak = np.cumsum(cut, axis=1, dtype=np.float64)
    order = light if s.direction in ("Down", "Right") else 1 - light
    pep.progress(30)
    places = np.argsort(streak + np.clip(order, 0, 1) * 0.999, axis=1)
    pep.progress(80)
    a = np.take_along_axis(a, places[..., None], axis=1)
    if s.direction in ("Down", "Up"):
        a = a.swapaxes(0, 1)
    image.rgba = before + (a - before) * (s.amount / 100)
