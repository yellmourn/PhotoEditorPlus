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
    Zoom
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
        {ToolId::PaintBucket, "Paint Bucket Tool",        ":/icons/bucket.svg",     QKeySequence("K"), true, false},
        {ToolId::Gradient,    "Gradient Tool",            ":/icons/gradient.svg",   QKeySequence("G"), true, false},
        {ToolId::Type,        "Type Tool",                ":/icons/type.svg",       QKeySequence("T"), false, true},
        {ToolId::Hand,        "Hand Tool",                ":/icons/hand.svg",       QKeySequence("H"), true,  true},
        {ToolId::Zoom,        "Zoom Tool",                ":/icons/zoom.svg",       QKeySequence("Z"), true,  false},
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
