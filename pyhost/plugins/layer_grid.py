"""Lines the layers up in rows and columns, for overviews and contact sheets."""
import math
import pep

pep.plugin("Arrange Layers in a Grid", author="PhotoEditorPlus", about="Lines the layers up in rows and columns.")


@pep.command("Arrange Layers in a Grid", settings=[
    pep.slider("columns", "Columns (0 = automatic)", 0, 20, 0),
    pep.slider("gap", "Space between", 0, 300, 20, " px"),
    pep.choice("order", "Order", ["Top layer first", "Bottom layer first", "By name"]),
    pep.check("fit", "Make all fit into the picture", False),
])
def grid(app, s):
    """Every visible layer gets a cell of its own. The Background, layers that fill the whole picture and locked ones stay where they are."""
    doc = app.document
    layers = [l for l in doc.tree if l.visible and not l.locked and not l.is_background and l.kind != "adjustment" and l.box[2] > l.box[0]]
    w, h = doc.size
    smaller = [l for l in layers if l.box[2] - l.box[0] < w or l.box[3] - l.box[1] < h]
    if len(smaller) > 1:  # what fills the whole picture is there as a background
        layers = smaller
    if len(layers) < 2:
        raise pep.Problem("This needs at least two visible layers above the Background.")
    if s.order == "Bottom layer first":
        layers.reverse()
    elif s.order == "By name":
        layers.sort(key=lambda l: l.name.lower())
    columns = s.columns or math.ceil(math.sqrt(len(layers)))
    rows = math.ceil(len(layers) / columns)
    boxes = [l.box for l in layers]
    wide = max(b[2] - b[0] for b in boxes)
    high = max(b[3] - b[1] for b in boxes)
    if s.fit:
        cell_w, cell_h = (w - s.gap * (columns + 1)) / columns, (h - s.gap * (rows + 1)) / rows
        if cell_w < 1 or cell_h < 1:
            raise pep.Problem("There is no room for that many layers with this much space between them.")
        part = min(1, cell_w / wide, cell_h / high)
        if part < 1:
            for l in layers:
                l.scale(part * 100)
        wide, high = cell_w, cell_h
    left = (w - columns * wide - (columns - 1) * s.gap) / 2
    top = (h - rows * high - (rows - 1) * s.gap) / 2
    for i, l in enumerate(layers):
        b = l.box
        x = left + (i % columns) * (wide + s.gap) + (wide - (b[2] - b[0])) / 2
        y = top + (i // columns) * (high + s.gap) + (high - (b[3] - b[1])) / 2
        l.move_to(round(x), round(y))
        pep.progress(100 * (i + 1) / len(layers))
