"""Gives many layers new names at once."""
import pep

pep.plugin("Rename Layers", author="PhotoEditorPlus", about="Gives many layers new names at once.")


@pep.command("Rename Layers", settings=[
    pep.choice("what", "Do this", ["Replace words", "Number them", "Put words in front"]),
    pep.choice("which", "Layers", ["All layers", "Layers in this group"]),
    pep.text("find", "Find"),
    pep.text("new", "New words"),
    pep.slider("start", "First number", 0, 100, 1),
    pep.check("groups", "Groups too", False),
])
def rename(app, s):
    """Replace words: "Find" becomes "New words". Number them: the new words and a number. Put words in front: before every name."""
    doc = app.document
    layers = doc.all_layers
    if s.which == "Layers in this group":
        group = doc.layer if doc.layer.is_group else doc.layer.parent
        if not group:
            raise pep.Problem("The active layer isn't in a group.")

        def inside(l):
            while l := l.parent:
                if l == group:
                    return True
        layers = [l for l in layers if inside(l)]
    layers = [l for l in layers if s.groups or not l.is_group]
    if s.what == "Replace words" and not s.find:
        raise pep.Problem("Type what to find first.")
    for i, l in enumerate(layers):
        if s.what == "Replace words":
            name = l.name.replace(s.find, s.new)
        elif s.what == "Number them":
            name = f"{s.new or 'Layer'} {i + s.start}"
        else:
            name = s.new + l.name
        if name and name != l.name:
            l.name = name
