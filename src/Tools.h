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
    Transform // Free Transform (Ctrl+T); not shown in the tool bar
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
        {ToolId::Type,        "Type Tool",                ":/icons/type.svg",       QKeySequence("T"), false, true},
        {ToolId::Hand,        "Hand Tool",                ":/icons/hand.svg",       QKeySequence("H"), true,  true},
        {ToolId::Zoom,        "Zoom Tool",                ":/icons/zoom.svg",       QKeySequence("Z"), true,  false},
        {ToolId::Transform,   "Free Transform",           ":/icons/move.svg",       QKeySequence("Ctrl+T"), true, false},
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
};

inline const std::vector<ToolGroup>& toolGroups()
{
    static const std::vector<ToolGroup> groups = {
        {{{"Move Tool", ":/icons/move.svg", "V", ToolId::Move, 0, true}}, false},
        {{{"Rectangular Marquee Tool", ":/icons/marquee.svg", "M", ToolId::RectMarquee, 0, true},
          {"Elliptical Marquee Tool", ":/icons/marquee-ellipse.svg", "M", ToolId::RectMarquee, 1, true},
          {"Single Row Marquee Tool", ":/icons/marquee-row.svg", "", ToolId::RectMarquee, 2, true},
          {"Single Column Marquee Tool", ":/icons/marquee-col.svg", "", ToolId::RectMarquee, 3, true}}, false},
        {{{"Lasso Tool", ":/icons/lasso.svg", "L", ToolId::Lasso, 0, true},
          {"Polygonal Lasso Tool", ":/icons/lasso-polygon.svg", "L", ToolId::Lasso, 1, false},
          {"Magnetic Lasso Tool", ":/icons/lasso-magnetic.svg", "L", ToolId::Lasso, 2, false}}, false},
        {{{"Crop Tool", ":/icons/crop.svg", "C", ToolId::Crop, 0, true},
          {"Perspective Crop Tool", ":/icons/crop-perspective.svg", "C", ToolId::Crop, 1, false},
          {"Slice Tool", ":/icons/slice.svg", "C", ToolId::Crop, 2, false}}, false},
        {{{"Eyedropper Tool", ":/icons/eyedropper.svg", "I", ToolId::Eyedropper, 0, true},
          {"Color Sampler Tool", ":/icons/color-sampler.svg", "I", ToolId::Eyedropper, 1, false},
          {"Ruler Tool", ":/icons/ruler.svg", "I", ToolId::Eyedropper, 2, false},
          {"Note Tool", ":/icons/note.svg", "I", ToolId::Eyedropper, 3, false}}, false},
        {{{"Brush Tool", ":/icons/brush.svg", "B", ToolId::Brush, 0, true},
          {"Pencil Tool", ":/icons/pencil.svg", "B", ToolId::Brush, 1, false},
          {"Color Replacement Tool", ":/icons/color-replace.svg", "B", ToolId::Brush, 2, false},
          {"Mixer Brush Tool", ":/icons/mixer-brush.svg", "B", ToolId::Brush, 3, false}}, true},
        {{{"Eraser Tool", ":/icons/eraser.svg", "E", ToolId::Eraser, 0, true},
          {"Background Eraser Tool", ":/icons/eraser-bg.svg", "E", ToolId::Eraser, 1, false},
          {"Magic Eraser Tool", ":/icons/eraser-magic.svg", "E", ToolId::Eraser, 2, false}}, false},
        {{{"Gradient Tool", ":/icons/gradient.svg", "G", ToolId::Gradient, 0, true},
          {"Paint Bucket Tool", ":/icons/bucket.svg", "G", ToolId::PaintBucket, 0, true}}, false},
        {{{"Horizontal Type Tool", ":/icons/type.svg", "T", ToolId::Type, 0, false},
          {"Vertical Type Tool", ":/icons/type-vertical.svg", "T", ToolId::Type, 1, false}}, true},
        {{{"Hand Tool", ":/icons/hand.svg", "H", ToolId::Hand, 0, true},
          {"Rotate View Tool", ":/icons/rotate-view.svg", "R", ToolId::Hand, 1, false}}, true},
        {{{"Zoom Tool", ":/icons/zoom.svg", "Z", ToolId::Zoom, 0, true}}, false},
    };
    return groups;
}
