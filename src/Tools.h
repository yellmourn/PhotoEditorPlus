#pragma once

#include <QString>
#include <QKeySequence>
#include <vector>

// Every tool shown in the tool bar. Tools marked "implemented = false" are
// shown so the layout is complete, and are built in later steps of the plan.
enum class ToolId {
    Move,
    RectMarquee,
    Lasso,
    Crop,
    Eyedropper,
    Brush,
    Eraser,
    PaintBucket,
    Gradient,
    Type,
    Hand,
    Zoom,
    Transform, // Free Transform (Ctrl+T); not shown in the tool bar
    PolyLasso,
    MagneticLasso,
    QuickSelect,
    MagicWand,
    Pencil,
    ColorReplace,
    MixerBrush,
    BgEraser,
    MagicEraser,
    CloneStamp,
    PatternStamp,
    SpotHeal,
    Heal,
    Patch,
    RedEye,
    HistoryBrush,
    Blur,
    Sharpen,
    Smudge,
    Dodge,
    Burn,
    Sponge,
    Pen,
    PathSelect,
    Shape,
    ContentAwareMove,
    PuppetWarp, // Edit > Puppet Warp on the canvas; not shown in the tool bar
    ColorSampler,
    Ruler,
    Note,
    Count,
    PerspectiveCrop,
    Frame,
    ArtHistoryBrush,
    RotateView,
    BlurGallery, // Filter > Blur Gallery on the canvas; not shown in the tool bar
    SelectionBrush,  // paints a selection
    AdjustmentBrush, // paints where an adjustment layer applies (its mask)
    CageWarp,        // Edit > Cage Warp on the canvas; not shown in the tool bar
    Relight,         // Filter > Render > Relight on the canvas; not shown in the tool bar
    WireBrush,       // Remove Wire brush (healing group)
    ObjectSelect,    // Object Selection (offline AI, classic colour guess without it)
    RemoveTool,      // Remove tool: paint over things to take them away (offline AI or Content-Aware)
    Artboard,        // draws, resizes and moves artboards
    Slice,           // cuts the page into pieces for the web
    SliceSelect,
    PerspectiveGuide, // vanishing points that brush strokes follow
    ToneBrush,       // matches a pasted object to the light underneath
    AutoColor,       // rough strokes color line art
    ComicPanel,      // cuts comic panels apart and joins them
    DrawingGuide,    // rulers, ellipses, curves and grids that brush strokes follow
    MyPaint,         // the brushes of MyPaint
    TileMap,         // puts tiles on a tile layer
    Balloon,         // speech balloons with tails
    GradientMesh,    // a net of colors that flow into each other
    Plugin,          // the tools of Python plug-ins (PyPlugins.h says which one is in hand)
    PhotoText,       // turns the words in a photo into type (offline AI)
    Animate,         // keyframes of a video layer on the canvas; started from the Timeline, not shown in the tool bar
};

struct ToolInfo {
    ToolId id;
    QString name;
    QString iconPath;
    QKeySequence shortcut;
    bool implemented;
    bool separatorBefore;
};

inline const std::vector<ToolInfo>& allTools()
{
    static const std::vector<ToolInfo> tools = {
        {ToolId::Move,        "Move Tool",                ":/icons/move.svg",       QKeySequence("V"), true, false},
        {ToolId::RectMarquee, "Marquee Tool", ":/icons/marquee.svg",    QKeySequence("M"), true, false},
        {ToolId::Lasso,       "Lasso Tool",               ":/icons/lasso.svg",      QKeySequence("L"), true, false},
        {ToolId::Crop,        "Crop Tool",                ":/icons/crop.svg",       QKeySequence("C"), true, false},
        {ToolId::Eyedropper,  "Eyedropper Tool",          ":/icons/eyedropper.svg", QKeySequence("I"), true,  false},
        {ToolId::Brush,       "Brush Tool",               ":/icons/brush.svg",      QKeySequence("B"), true, true},
        {ToolId::Eraser,      "Eraser Tool",              ":/icons/eraser.svg",     QKeySequence("E"), true, false},
        {ToolId::PaintBucket, "Paint Bucket Tool",        ":/icons/bucket.svg",     QKeySequence("G"), true, false},
        {ToolId::Gradient,    "Gradient Tool",            ":/icons/gradient.svg",   QKeySequence("G"), true, false},
        {ToolId::Type,        "Type Tool",                ":/icons/type.svg",       QKeySequence("T"), true, true},
        {ToolId::PhotoText,   "Edit Photo Text Tool",     ":/icons/photo-text.svg", QKeySequence("T"), true, false},
        {ToolId::Hand,        "Hand Tool",                ":/icons/hand.svg",       QKeySequence("H"), true,  true},
        {ToolId::Zoom,        "Zoom Tool",                ":/icons/zoom.svg",       QKeySequence("Z"), true,  false},
        {ToolId::Transform,   "Free Transform",           ":/icons/move.svg",       QKeySequence("Ctrl+T"), true, false},
        {ToolId::PolyLasso,   "Polygonal Lasso Tool",     ":/icons/lasso-polygon.svg", QKeySequence("L"), true, false},
        {ToolId::MagneticLasso, "Magnetic Lasso Tool",    ":/icons/lasso-magnetic.svg", QKeySequence("L"), true, false},
        {ToolId::QuickSelect, "Quick Selection Tool",     ":/icons/quick-select.svg", QKeySequence("W"), true, false},
        {ToolId::MagicWand,   "Magic Wand Tool",          ":/icons/magic-wand.svg", QKeySequence("W"), true, false},
        {ToolId::Pencil,      "Pencil Tool",              ":/icons/pencil.svg",     QKeySequence("B"), true, false},
        {ToolId::ColorReplace,"Color Replacement Tool",   ":/icons/color-replace.svg", QKeySequence("B"), true, false},
        {ToolId::MixerBrush,  "Mixer Brush Tool",         ":/icons/mixer-brush.svg", QKeySequence("B"), true, false},
        {ToolId::MyPaint,     "MyPaint Brush Tool",       ":/icons/mypaint.svg", QKeySequence("B"), true, false},
        {ToolId::BgEraser,    "Background Eraser Tool",   ":/icons/eraser-bg.svg",  QKeySequence("E"), true, false},
        {ToolId::MagicEraser, "Magic Eraser Tool",        ":/icons/eraser-magic.svg", QKeySequence("E"), true, false},
        {ToolId::CloneStamp,  "Clone Stamp Tool",         ":/icons/clone-stamp.svg", QKeySequence("S"), true, false},
        {ToolId::PatternStamp,"Pattern Stamp Tool",       ":/icons/pattern-stamp.svg", QKeySequence("S"), true, false},
        {ToolId::SpotHeal,    "Spot Healing Brush Tool",  ":/icons/spot-heal.svg",  QKeySequence("J"), true, false},
        {ToolId::Heal,        "Healing Brush Tool",       ":/icons/heal.svg",       QKeySequence("J"), true, false},
        {ToolId::Patch,       "Patch Tool",               ":/icons/patch.svg",      QKeySequence("J"), true, false},
        {ToolId::WireBrush,   "Remove Wire Brush Tool",   ":/icons/wire-brush.svg", QKeySequence("J"), true, false},
        {ToolId::ObjectSelect,"Object Selection Tool",    ":/icons/object-select.svg", QKeySequence("W"), true, false},
        {ToolId::RemoveTool,  "Remove Tool",              ":/icons/remove-tool.svg", QKeySequence("J"), true, false},
        {ToolId::RedEye,      "Red Eye Tool",             ":/icons/red-eye.svg",    QKeySequence("J"), true, false},
        {ToolId::ContentAwareMove, "Content-Aware Move Tool", ":/icons/ca-move.svg", QKeySequence("J"), true, false},
        {ToolId::HistoryBrush,"History Brush Tool",       ":/icons/history-brush.svg", QKeySequence("Y"), true, false},
        {ToolId::Blur,        "Blur Tool",                ":/icons/blur.svg",       QKeySequence(), true, false},
        {ToolId::Sharpen,     "Sharpen Tool",             ":/icons/sharpen.svg",    QKeySequence(), true, false},
        {ToolId::Smudge,      "Smudge Tool",              ":/icons/smudge.svg",     QKeySequence(), true, false},
        {ToolId::Dodge,       "Dodge Tool",               ":/icons/dodge.svg",      QKeySequence("O"), true, false},
        {ToolId::Burn,        "Burn Tool",                ":/icons/burn.svg",       QKeySequence("O"), true, false},
        {ToolId::Sponge,      "Sponge Tool",              ":/icons/sponge.svg",     QKeySequence("O"), true, false},
        {ToolId::Pen,         "Pen Tool",                 ":/icons/pen.svg",        QKeySequence("P"), true, false},
        {ToolId::PathSelect,  "Path Selection Tool",      ":/icons/path-select.svg", QKeySequence("A"), true, false},
        {ToolId::Shape,       "Rectangle Tool",           ":/icons/shape-rect.svg", QKeySequence("U"), true, false},
        {ToolId::PuppetWarp,  "Puppet Warp",              ":/icons/move.svg",       QKeySequence(), true, false},
        {ToolId::ColorSampler, "Color Sampler Tool",      ":/icons/color-sampler.svg", QKeySequence("I"), true, false},
        {ToolId::Ruler,       "Ruler Tool",               ":/icons/ruler.svg",      QKeySequence("I"), true, false},
        {ToolId::Note,        "Note Tool",                ":/icons/note.svg",       QKeySequence("I"), true, false},
        {ToolId::Count,       "Count Tool",               ":/icons/count.svg",      QKeySequence("I"), true, false},
        {ToolId::PerspectiveCrop, "Perspective Crop Tool", ":/icons/crop-perspective.svg", QKeySequence("C"), true, false},
        {ToolId::Frame,       "Frame Tool",               ":/icons/frame.svg",      QKeySequence("K"), true, false},
        {ToolId::ArtHistoryBrush, "Art History Brush Tool", ":/icons/art-history-brush.svg", QKeySequence("Y"), true, false},
        {ToolId::RotateView,  "Rotate View Tool",         ":/icons/rotate-view.svg", QKeySequence("R"), true, false},
        {ToolId::SelectionBrush, "Selection Brush Tool",  ":/icons/selection-brush.svg", QKeySequence("W"), true, false},
        {ToolId::AdjustmentBrush, "Adjustment Brush Tool", ":/icons/adjustment-brush.svg", QKeySequence("B"), true, false},
        {ToolId::Artboard,    "Artboard Tool",            ":/icons/artboard.svg",   QKeySequence("V"), true, false},
        {ToolId::Slice,       "Slice Tool",               ":/icons/slice.svg",      QKeySequence("C"), true, false},
        {ToolId::SliceSelect, "Slice Select Tool",        ":/icons/slice-select.svg", QKeySequence("C"), true, false},
        {ToolId::PerspectiveGuide, "Perspective Guide Tool", ":/icons/perspective.svg", QKeySequence("I"), true, false},
        {ToolId::ToneBrush,   "Tone Brush Tool",          ":/icons/tone-brush.svg", QKeySequence("O"), true, false},
        {ToolId::TileMap,     "Tile Map Tool",            ":/icons/tile-map.svg", QKeySequence("B"), true, false},
        {ToolId::AutoColor,   "Auto Color Tool",          ":/icons/auto-color.svg", QKeySequence("G"), true, false},
        {ToolId::ComicPanel,  "Comic Panel Tool",         ":/icons/comic-panel.svg", QKeySequence("K"), true, false},
        {ToolId::DrawingGuide, "Drawing Guide Tool",      ":/icons/drawing-guide.svg", QKeySequence("I"), true, false},
        {ToolId::Balloon,     "Speech Balloon Tool",      ":/icons/balloon.svg",    QKeySequence("K"), true, false},
        {ToolId::GradientMesh, "Gradient Mesh Tool",      ":/icons/gradient-mesh.svg", QKeySequence("G"), true, false},
        {ToolId::Plugin,      "Plug-in Tool",             ":/icons/plugin-tool.svg", QKeySequence(), true, false},
        {ToolId::Animate,     "Animate",                  ":/icons/move.svg",       QKeySequence(), true, false},
        {ToolId::CageWarp,    "Cage Warp",                ":/icons/move.svg",       QKeySequence(), true, false},
        {ToolId::Relight,     "Relight",                  ":/icons/move.svg",       QKeySequence(), true, false},
    };
    return tools;
}

inline const ToolInfo& toolInfo(ToolId id)
{
    for (const auto& t : allTools())
        if (t.id == id)
            return t;
    return allTools().front();
}

// ------------------------------------------------------------------ tool groups
// Each slot in the tool bar holds a group of related tools (like the familiar
// editor). Hold the mouse on a slot or right-click it to pick another tool of the
// group; Shift + the group's letter cycles through them.
struct ToolVariant {
    QString name;
    QString iconPath;
    QString key;       // shortcut letter ("" = none)
    ToolId id;
    int variant;       // e.g. marquee shape
    bool implemented;
};

struct ToolGroup {
    std::vector<ToolVariant> items;
    bool separatorBefore;
    bool extra = false; // the tools put away under the ⋯ button (last group, when there are any)
};

// The tool bar as it is now: the standard one, or the person's own (Edit > Customize Toolbar, ToolLayout.h).
const std::vector<ToolGroup>& toolGroups();

inline const std::vector<ToolGroup>& defaultToolGroups()
{
    static const std::vector<ToolGroup> groups = {
        {{{"Move Tool", ":/icons/move.svg", "V", ToolId::Move, 0, true},
          {"Artboard Tool", ":/icons/artboard.svg", "V", ToolId::Artboard, 0, true}}, false},
        {{{"Rectangular Marquee Tool", ":/icons/marquee.svg", "M", ToolId::RectMarquee, 0, true},
          {"Elliptical Marquee Tool", ":/icons/marquee-ellipse.svg", "M", ToolId::RectMarquee, 1, true},
          {"Single Row Marquee Tool", ":/icons/marquee-row.svg", "", ToolId::RectMarquee, 2, true},
          {"Single Column Marquee Tool", ":/icons/marquee-col.svg", "", ToolId::RectMarquee, 3, true}}, false},
        {{{"Lasso Tool", ":/icons/lasso.svg", "L", ToolId::Lasso, 0, true},
          {"Polygonal Lasso Tool", ":/icons/lasso-polygon.svg", "L", ToolId::PolyLasso, 0, true},
          {"Magnetic Lasso Tool", ":/icons/lasso-magnetic.svg", "L", ToolId::MagneticLasso, 0, true}}, false},
        {{{"Object Selection Tool", ":/icons/object-select.svg", "W", ToolId::ObjectSelect, 0, true},
          {"Quick Selection Tool", ":/icons/quick-select.svg", "W", ToolId::QuickSelect, 0, true},
          {"Magic Wand Tool", ":/icons/magic-wand.svg", "W", ToolId::MagicWand, 0, true},
          {"Selection Brush Tool", ":/icons/selection-brush.svg", "W", ToolId::SelectionBrush, 0, true}}, false},
        {{{"Crop Tool", ":/icons/crop.svg", "C", ToolId::Crop, 0, true},
          {"Perspective Crop Tool", ":/icons/crop-perspective.svg", "C", ToolId::PerspectiveCrop, 0, true},
          {"Slice Tool", ":/icons/slice.svg", "C", ToolId::Slice, 0, true},
          {"Slice Select Tool", ":/icons/slice-select.svg", "C", ToolId::SliceSelect, 0, true}}, false},
        {{{"Frame Tool", ":/icons/frame.svg", "K", ToolId::Frame, 0, true},
          {"Comic Panel Tool", ":/icons/comic-panel.svg", "K", ToolId::ComicPanel, 0, true},
          {"Speech Balloon Tool", ":/icons/balloon.svg", "K", ToolId::Balloon, 0, true}}, false},
        {{{"Eyedropper Tool", ":/icons/eyedropper.svg", "I", ToolId::Eyedropper, 0, true},
          {"Color Sampler Tool", ":/icons/color-sampler.svg", "I", ToolId::ColorSampler, 0, true},
          {"Ruler Tool", ":/icons/ruler.svg", "I", ToolId::Ruler, 0, true},
          {"Note Tool", ":/icons/note.svg", "I", ToolId::Note, 0, true},
          {"Count Tool", ":/icons/count.svg", "I", ToolId::Count, 0, true},
          {"Perspective Guide Tool", ":/icons/perspective.svg", "I", ToolId::PerspectiveGuide, 0, true},
          {"Drawing Guide Tool", ":/icons/drawing-guide.svg", "I", ToolId::DrawingGuide, 0, true}}, false},
        {{{"Spot Healing Brush Tool", ":/icons/spot-heal.svg", "J", ToolId::SpotHeal, 0, true},
          {"Remove Tool", ":/icons/remove-tool.svg", "J", ToolId::RemoveTool, 0, true},
          {"Healing Brush Tool", ":/icons/heal.svg", "J", ToolId::Heal, 0, true},
          {"Patch Tool", ":/icons/patch.svg", "J", ToolId::Patch, 0, true},
          {"Content-Aware Move Tool", ":/icons/ca-move.svg", "J", ToolId::ContentAwareMove, 0, true},
          {"Red Eye Tool", ":/icons/red-eye.svg", "J", ToolId::RedEye, 0, true},
          {"Remove Wire Brush Tool", ":/icons/wire-brush.svg", "J", ToolId::WireBrush, 0, true}}, true},
        {{{"Brush Tool", ":/icons/brush.svg", "B", ToolId::Brush, 0, true},
          {"Pencil Tool", ":/icons/pencil.svg", "B", ToolId::Pencil, 0, true},
          {"Color Replacement Tool", ":/icons/color-replace.svg", "B", ToolId::ColorReplace, 0, true},
          {"Mixer Brush Tool", ":/icons/mixer-brush.svg", "B", ToolId::MixerBrush, 0, true},
          {"MyPaint Brush Tool", ":/icons/mypaint.svg", "B", ToolId::MyPaint, 0, true},
          {"Tile Map Tool", ":/icons/tile-map.svg", "B", ToolId::TileMap, 0, true},
          {"Adjustment Brush Tool", ":/icons/adjustment-brush.svg", "B", ToolId::AdjustmentBrush, 0, true}}, false},
        {{{"Clone Stamp Tool", ":/icons/clone-stamp.svg", "S", ToolId::CloneStamp, 0, true},
          {"Pattern Stamp Tool", ":/icons/pattern-stamp.svg", "S", ToolId::PatternStamp, 0, true}}, false},
        {{{"History Brush Tool", ":/icons/history-brush.svg", "Y", ToolId::HistoryBrush, 0, true},
          {"Art History Brush Tool", ":/icons/art-history-brush.svg", "Y", ToolId::ArtHistoryBrush, 0, true}}, false},
        {{{"Eraser Tool", ":/icons/eraser.svg", "E", ToolId::Eraser, 0, true},
          {"Background Eraser Tool", ":/icons/eraser-bg.svg", "E", ToolId::BgEraser, 0, true},
          {"Magic Eraser Tool", ":/icons/eraser-magic.svg", "E", ToolId::MagicEraser, 0, true}}, false},
        {{{"Gradient Tool", ":/icons/gradient.svg", "G", ToolId::Gradient, 0, true},
          {"Gradient Mesh Tool", ":/icons/gradient-mesh.svg", "G", ToolId::GradientMesh, 0, true},
          {"Paint Bucket Tool", ":/icons/bucket.svg", "G", ToolId::PaintBucket, 0, true},
          {"Auto Color Tool", ":/icons/auto-color.svg", "G", ToolId::AutoColor, 0, true}}, false},
        {{{"Blur Tool", ":/icons/blur.svg", "", ToolId::Blur, 0, true},
          {"Sharpen Tool", ":/icons/sharpen.svg", "", ToolId::Sharpen, 0, true},
          {"Smudge Tool", ":/icons/smudge.svg", "", ToolId::Smudge, 0, true}}, false},
        {{{"Dodge Tool", ":/icons/dodge.svg", "O", ToolId::Dodge, 0, true},
          {"Burn Tool", ":/icons/burn.svg", "O", ToolId::Burn, 0, true},
          {"Sponge Tool", ":/icons/sponge.svg", "O", ToolId::Sponge, 0, true},
          {"Tone Brush Tool", ":/icons/tone-brush.svg", "O", ToolId::ToneBrush, 0, true}}, false},
        {{{"Horizontal Type Tool", ":/icons/type.svg", "T", ToolId::Type, 0, true},
          {"Vertical Type Tool", ":/icons/type-vertical.svg", "T", ToolId::Type, 1, true},
          {"Vertical Type Mask Tool", ":/icons/type-vertical-mask.svg", "T", ToolId::Type, 2, true},
          {"Horizontal Type Mask Tool", ":/icons/type-mask.svg", "T", ToolId::Type, 3, true},
          {"Edit Photo Text Tool", ":/icons/photo-text.svg", "T", ToolId::PhotoText, 0, true}}, true},
        {{{"Pen Tool", ":/icons/pen.svg", "P", ToolId::Pen, 0, true},
          {"Curvature Pen Tool", ":/icons/pen-curvature.svg", "P", ToolId::Pen, 5, true},
          {"Freeform Pen Tool", ":/icons/pen-freeform.svg", "P", ToolId::Pen, 1, true},
          {"Add Anchor Point Tool", ":/icons/anchor-add.svg", "", ToolId::Pen, 2, true},
          {"Delete Anchor Point Tool", ":/icons/anchor-delete.svg", "", ToolId::Pen, 3, true},
          {"Convert Point Tool", ":/icons/anchor-convert.svg", "", ToolId::Pen, 4, true}}, false},
        {{{"Path Selection Tool", ":/icons/path-select.svg", "A", ToolId::PathSelect, 0, true},
          {"Direct Selection Tool", ":/icons/direct-select.svg", "A", ToolId::PathSelect, 1, true}}, false},
        {{{"Rectangle Tool", ":/icons/shape-rect.svg", "U", ToolId::Shape, 1, true},
          {"Ellipse Tool", ":/icons/shape-ellipse.svg", "U", ToolId::Shape, 2, true},
          {"Triangle Tool", ":/icons/shape-triangle.svg", "U", ToolId::Shape, 3, true},
          {"Polygon Tool", ":/icons/shape-polygon.svg", "U", ToolId::Shape, 4, true},
          {"Line Tool", ":/icons/shape-line.svg", "U", ToolId::Shape, 5, true},
          {"Custom Shape Tool", ":/icons/shape-custom.svg", "U", ToolId::Shape, 6, true}}, false},
        {{{"Hand Tool", ":/icons/hand.svg", "H", ToolId::Hand, 0, true},
          {"Rotate View Tool", ":/icons/rotate-view.svg", "R", ToolId::RotateView, 0, true}}, true},
        {{{"Zoom Tool", ":/icons/zoom.svg", "Z", ToolId::Zoom, 0, true}}, false},
    };
    return groups;
}
