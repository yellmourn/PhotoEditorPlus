#include "UiStyle.h"

#include <QJsonArray>

#include <algorithm>

namespace UiStyle {

QString name(int style)
{
    switch (style) {
    case Gimp: return "GIMP style";
    case Krita: return "Krita style";
    case Affinity: return "Affinity style";
    case PaintNet: return "Paint.NET style";
    default: return "Standard";
    }
}

QString description(int style)
{
    switch (style) {
    case Gimp: return "Menus, panels and shortcuts arranged like GIMP: a Colors and a Tools menu, R/E/F/U selection keys.";
    case Krita: return "Laid out like Krita: color, layers and brush presets on the right, a pop-up palette on right-click.";
    case Affinity: return "Laid out like Affinity Photo: studio panels on the right and a persona bar along the top.";
    case PaintNet: return "Laid out like Paint.NET: a toolbar of common commands, floating Layers, History and Colors windows.";
    default: return "Today's PhotoEditorPlus layout and shortcuts.";
    }
}

QHash<QString, QStringList> menuKeys(int style)
{
    QHash<QString, QStringList> k;
    switch (style) {
    case Gimp:
        k = {{"File/Export/Quick Export as PNG", {"Ctrl+E"}},
             {"File/Export/Export As", {"Ctrl+Shift+E"}},
             {"File/Close All", {"Ctrl+Shift+W"}},
             {"Edit/Redo", {"Ctrl+Y"}},
             {"Edit/Paste Special/Paste in Place", {"Ctrl+Alt+V"}},
             {"Edit/Paste as New Document", {"Ctrl+Shift+V"}},
             {"Edit/Clear", {"Del"}},
             {"Edit/Fill with Foreground Color", {"Ctrl+,"}},
             {"Edit/Fill with Background Color", {"Ctrl+."}},
             {"Edit/Free Transform", {"Shift+T"}},
             {"Edit/Transform/Scale", {"Shift+S"}},
             {"Edit/Transform/Rotate", {"Shift+R"}},
             {"Edit/Transform/Skew", {"Shift+H"}},
             {"Edit/Transform/Perspective", {"Shift+P"}},
             {"Edit/Transform/Flip Horizontal", {"Shift+F"}},
             {"Filter/Liquify", {"W"}},
             {"Select/Deselect", {"Ctrl+Shift+A"}},
             {"Select/Inverse", {"Ctrl+I"}},
             {"Select/Color Range", {"Shift+O"}},
             {"Select/Edit in Quick Mask Mode", {"Shift+Q"}},
             {"View/Zoom In", {"+", "="}},
             {"View/Zoom Out", {"-"}},
             {"View/Fit on Screen", {"Ctrl+Shift+J"}},
             {"View/100%", {"1"}},
             {"View/200%", {"2"}},
             {"View/Rulers", {"Ctrl+Shift+R"}},
             {"Layer/New/Layer", {"Ctrl+Shift+N"}},
             {"Layer/Duplicate Layer", {"Ctrl+Shift+D"}},
             {"Layer/Merge Visible", {"Ctrl+M"}},
             {"Layer/Merge Down", {}},
             {"Filter/Last Filter", {"Ctrl+F"}},
             {"Window/Layers", {"Ctrl+L"}},
             {"Window/Tools", {"Ctrl+B"}},
             {"Keys/Command Search", {"/"}},
             {"Keys/Screen Mode", {"Tab"}}};
        break;
    case Krita:
        k = {{"Edit/Fill with Foreground Color", {"Shift+Backspace"}},
             {"Edit/Fill with Background Color", {"Backspace"}},
             {"Edit/Clear", {"Del"}},
             {"Select/Deselect", {"Ctrl+Shift+A"}},
             {"Select/Inverse", {"Ctrl+Shift+I"}},
             {"Image/Adjustments/Invert", {"Ctrl+I"}},
             {"Image/Adjustments/Desaturate", {"Ctrl+Shift+U"}},
             {"Image/Image Size", {"Ctrl+Alt+I"}},
             {"Image/Canvas Size", {"Ctrl+Alt+C"}},
             {"Layer/New/Layer", {"Ins"}},
             {"Layer/New/Layer via Copy", {"Ctrl+Alt+J"}},
             {"Layer/Delete Layer", {"Shift+Del"}},
             {"Layer/Merge Visible", {}},
             {"Layer/Flatten Image", {"Ctrl+Shift+E"}},
             {"Layer/Arrange/Bring Forward", {"Ctrl+PgUp"}},
             {"Layer/Arrange/Send Backward", {"Ctrl+PgDown"}},
             {"View/Zoom In", {"Ctrl+=", "+"}},
             {"View/Zoom Out", {"Ctrl+-", "-"}},
             {"View/100%", {"1"}},
             {"View/Fit on Screen", {"2"}},
             {"View/Full Screen", {"Ctrl+Shift+F"}},
             {"View/Show/Grid", {"Ctrl+Shift+'"}},
             {"Filter/Last Filter", {"Ctrl+F"}},
             {"Keys/Command Search", {"Ctrl+Return"}},
             {"Keys/Screen Mode", {"Tab"}}};
        break;
    case Affinity:
        k = {{"Edit/Redo", {"Ctrl+Y", "Ctrl+Shift+Z"}},
             {"Select/Inverse", {"Ctrl+Shift+I"}},
             {"Select/Select and Mask", {"Ctrl+Alt+R"}},
             {"View/100%", {"Ctrl+1"}},
             {"View/200%", {"Ctrl+2"}}};
        break;
    case PaintNet:
        k = {{"Edit/Redo", {"Ctrl+Y"}},
             {"Edit/Paste as New Document", {"Ctrl+Alt+V"}},
             {"Edit/Clear", {"Del"}},
             {"Edit/Fill with Foreground Color", {"Backspace"}},
             {"Select/Inverse", {"Ctrl+I"}},
             {"Image/Crop", {"Ctrl+Shift+X"}},
             {"Image/Image Size", {"Ctrl+R"}},
             {"Image/Canvas Size", {"Ctrl+Shift+R"}},
             {"Image/Image Rotation/90° Clockwise", {"Ctrl+H"}},
             {"Image/Image Rotation/90° Counter Clockwise", {"Ctrl+G"}},
             {"Image/Image Rotation/180°", {"Ctrl+J"}},
             {"Layer/Flatten Image", {"Ctrl+Shift+F"}},
             {"Layer/New/Layer", {"Ctrl+Shift+N"}},
             {"Layer/Delete Layer", {"Ctrl+Shift+Del"}},
             {"Layer/Duplicate Layer", {"Ctrl+Shift+D"}},
             {"Layer/Merge Down", {"Ctrl+M"}},
             {"Image/Auto Tone", {"Ctrl+Shift+L"}},
             {"Image/Adjustments/Desaturate", {"Ctrl+Shift+G"}},
             {"Image/Adjustments/Curves", {"Ctrl+Shift+M"}},
             {"Image/Adjustments/Hue/Saturation", {"Ctrl+Shift+U"}},
             {"Image/Adjustments/Invert", {"Ctrl+Shift+I"}},
             {"Image/Adjustments/Levels", {"Ctrl+L"}},
             {"Image/Adjustments/Posterize", {"Ctrl+Shift+P"}},
             {"Filter/Last Filter", {"Ctrl+F"}},
             {"View/Fit on Screen", {"Ctrl+B"}},
             {"View/100%", {"Ctrl+0", "Ctrl+Shift+A"}},
             {"View/Rulers", {"Ctrl+Alt+R"}},
             {"View/Pixel Grid", {"Ctrl+'"}},
             {"Window/Tools", {"F5"}},
             {"Window/History", {"F6"}},
             {"Window/Layers", {"F7"}},
             {"Window/Color", {"F8"}},
             {"Keys/Command Search", {"Ctrl+E"}},
             {"Keys/Screen Mode", {}}};
        break;
    default:
        break;
    }
    return k;
}

QHash<QString, QString> toolKeys(int style)
{
    switch (style) {
    case Gimp:
        return {{"Rectangular Marquee Tool", "R"}, {"Elliptical Marquee Tool", "E"}, {"Lasso Tool", "F"},
                {"Magnetic Lasso Tool", "I"}, {"Magic Wand Tool", "U"}, {"Move Tool", "M"}, {"Crop Tool", "Shift+C"},
                {"Eyedropper Tool", "O"}, {"Ruler Tool", "Shift+M"}, {"Healing Brush Tool", "H"}, {"Brush Tool", "P"},
                {"Pencil Tool", "N"}, {"Mixer Brush Tool", "Y"}, {"Clone Stamp Tool", "C"}, {"Eraser Tool", "Shift+E"},
                {"Gradient Tool", "G"}, {"Paint Bucket Tool", "Shift+B"}, {"Blur Tool", "Shift+U"},
                {"Sharpen Tool", "Shift+U"}, {"Smudge Tool", "S"}, {"Dodge Tool", "Shift+D"}, {"Burn Tool", "Shift+D"},
                {"Horizontal Type Tool", "T"}, {"Pen Tool", "B"}, {"Zoom Tool", "Z"}};
    case Krita:
        return {{"Move Tool", "T"}, {"Crop Tool", "C"}, {"Brush Tool", "B"}, {"Eraser Tool", "E"}, {"Gradient Tool", "G"},
                {"Paint Bucket Tool", "F"}, {"Eyedropper Tool", "P"}, {"Rectangular Marquee Tool", "Ctrl+R"},
                {"Elliptical Marquee Tool", "J"}, {"Line Tool", "V"}};
    case Affinity:
        return {{"Move Tool", "V"}, {"Hand Tool", "H"}, {"Zoom Tool", "Z"}, {"Eyedropper Tool", "I"}, {"Crop Tool", "C"},
                {"Selection Brush Tool", "W"}, {"Magic Wand Tool", "W"}, {"Rectangular Marquee Tool", "M"},
                {"Elliptical Marquee Tool", "M"}, {"Lasso Tool", "L"}, {"Brush Tool", "B"}, {"Pencil Tool", "B"},
                {"Eraser Tool", "E"}, {"Background Eraser Tool", "E"}, {"Paint Bucket Tool", "G"}, {"Gradient Tool", "G"},
                {"Clone Stamp Tool", "S"}, {"Healing Brush Tool", "J"}, {"Spot Healing Brush Tool", "J"},
                {"Patch Tool", "J"}, {"Red Eye Tool", "J"}, {"Dodge Tool", "O"}, {"Burn Tool", "O"}, {"Sponge Tool", "O"},
                {"Smudge Tool", "R"}, {"Blur Tool", "R"}, {"Sharpen Tool", "R"}, {"Horizontal Type Tool", "T"},
                {"Pen Tool", "P"}, {"Direct Selection Tool", "A"}, {"Rectangle Tool", "U"}, {"Ellipse Tool", "U"}};
    case PaintNet:
        return {{"Rectangular Marquee Tool", "S"}, {"Lasso Tool", "S"}, {"Elliptical Marquee Tool", "S"},
                {"Magic Wand Tool", "S"}, {"Move Tool", "M"}, {"Zoom Tool", "Z"}, {"Hand Tool", "H"},
                {"Paint Bucket Tool", "F"}, {"Gradient Tool", "G"}, {"Brush Tool", "B"}, {"Eraser Tool", "E"},
                {"Pencil Tool", "P"}, {"Eyedropper Tool", "K"}, {"Clone Stamp Tool", "L"},
                {"Color Replacement Tool", "R"}, {"Horizontal Type Tool", "T"}, {"Line Tool", "O"},
                {"Rectangle Tool", "O"}, {"Ellipse Tool", "O"}};
    default:
        return {};
    }
}

namespace {
QJsonObject group(const QStringList& panels, int height, int current = 0)
{
    QJsonObject o;
    o["panels"] = QJsonArray::fromStringList(panels);
    o["current"] = current;
    o["height"] = height;
    return o;
}

QJsonObject column(bool iconic, const QJsonArray& groups, int width = 290)
{
    QJsonObject o;
    o["iconic"] = iconic;
    o["width"] = width;
    o["iconWidth"] = 36;
    o["groups"] = groups;
    return o;
}

// A small window that keeps its place in a corner: 1 top left, 2 top right, 3 bottom left, 4 bottom right.
QJsonObject corner(int where, const QStringList& panels, const QSize& size, const QPoint& off)
{
    QJsonObject o = group(panels, 0);
    o["corner"] = where;
    o["dx"] = off.x();
    o["dy"] = off.y();
    o["w"] = size.width();
    o["h"] = size.height();
    return o;
}
} // namespace

QJsonObject panelLayout(int style)
{
    QJsonArray cols, floats;
    switch (style) {
    case Gimp: {
        // Left: the tool box, and below it the options of the tool. Right: brushes above layers.
        QJsonObject tools = group({"Tools"}, 0);
        tools["bare"] = true;
        QJsonObject left = column(false, {tools, group({"Tool Options", "Info", "History", "Images"}, 700)}, 190);
        left["left"] = true;
        cols = {left, column(false, {group({"Brushes", "Patterns", "Character", "Document History"}, 455), group({"Layers", "Channels", "Paths"}, 500)}, 255)};
        break;
    }
    case Krita:
        cols = {column(false, {group({"Color", "Tool Options"}, 225), group({"Layers"}, 330), group({"Brushes"}, 360)}, 262)};
        break;
    case Affinity:
        // The studio.
        cols = {column(false, {group({"Color", "Swatches", "Adjustments"}, 265), group({"Layers", "Channels", "Brushes", "Styles"}, 320),
                               group({"Properties", "Navigator", "History"}, 330, 2)}, 264)};
        break;
    case PaintNet: {
        QJsonObject tools = corner(1, {"Tools"}, QSize(51, 284), QPoint(5, 6));
        tools["bare"] = true; // as large as the tools
        floats = {tools, corner(2, {"History"}, QSize(180, 210), QPoint(6, 6)),
                  corner(4, {"Layers"}, QSize(180, 210), QPoint(6, 6)), corner(3, {"Color"}, QSize(209, 248), QPoint(5, 6))};
        break;
    }
    default:
        break; // the Essentials workspace
    }
    QJsonObject o;
    o["columns"] = cols;
    o["floaters"] = floats;
    return o;
}

const ToolCells& toolCells(int style, int persona)
{
    static const ToolCells none;
    static const QString type = "Horizontal Type Tool|Vertical Type Tool|Horizontal Type Mask Tool|Vertical Type Mask Tool|Edit Photo Text Tool";
    static const QString heal = "Healing Brush Tool|Spot Healing Brush Tool|Patch Tool|Remove Tool|Content-Aware Move Tool|Red Eye Tool|Remove Wire Brush Tool";
    static const ToolCells gimp{5, QSize(37, 34), 22,
        {"Move Tool|Path Selection Tool|Artboard Tool|Hand Tool|Rotate View Tool", "Rectangular Marquee Tool|Elliptical Marquee Tool|Single Row Marquee Tool|Single Column Marquee Tool",
         "Lasso Tool|Polygonal Lasso Tool|Magnetic Lasso Tool|Object Selection Tool", "Magic Wand Tool|Quick Selection Tool|Selection Brush Tool", "Crop Tool|Perspective Crop Tool|Slice Tool|Slice Select Tool",
         "cmd:Edit/Free Transform|transform|Unified Transform", "cmd:Filter/Liquify|warp|Warp Transform", "Paint Bucket Tool|Gradient Tool|Gradient Mesh Tool|Auto Color Tool",
         "Brush Tool|Pencil Tool|Tile Map Tool|MyPaint Brush Tool|Mixer Brush Tool|Color Replacement Tool|History Brush Tool|Art History Brush Tool|Adjustment Brush Tool", "Eraser Tool|Background Eraser Tool|Magic Eraser Tool",
         "Clone Stamp Tool|Pattern Stamp Tool|" + heal, "Smudge Tool|Blur Tool|Sharpen Tool|Dodge Tool|Burn Tool|Sponge Tool|Tone Brush Tool",
         "Pen Tool|Freeform Pen Tool|Curvature Pen Tool|Direct Selection Tool|Add Anchor Point Tool|Delete Anchor Point Tool|Convert Point Tool", type,
         "Eyedropper Tool|Color Sampler Tool|Ruler Tool|Note Tool|Count Tool|Perspective Guide Tool|Drawing Guide Tool",
         "Zoom Tool", "Rectangle Tool|Ellipse Tool|Triangle Tool|Polygon Tool|Line Tool|Custom Shape Tool|Frame Tool|Comic Panel Tool|Speech Balloon Tool"}};
    static const ToolCells krita{2, QSize(26, 26), 18,
        {"Path Selection Tool", type,
         "Direct Selection Tool|Add Anchor Point Tool|Delete Anchor Point Tool|Convert Point Tool", "Freeform Pen Tool",
         "Comic Panel Tool|Speech Balloon Tool|Frame Tool|Artboard Tool", "", "-",
         "Brush Tool|Eraser Tool|MyPaint Brush Tool|History Brush Tool", "Line Tool",
         "Rectangle Tool", "Ellipse Tool",
         "Polygon Tool", "Triangle Tool|Custom Shape Tool",
         "Pen Tool", "Curvature Pen Tool",
         "Pencil Tool|Tile Map Tool", "Mixer Brush Tool|Art History Brush Tool", "-",
         "cmd:Edit/Free Transform|transform|Transform a layer or a selection", "Move Tool",
         "Crop Tool|Perspective Crop Tool|Slice Tool|Slice Select Tool", "", "-",
         "Gradient Tool|Gradient Mesh Tool", "Eyedropper Tool|Color Sampler Tool",
         "Auto Color Tool", "Patch Tool|Healing Brush Tool|Spot Healing Brush Tool|Remove Tool|Content-Aware Move Tool|Red Eye Tool|Clone Stamp Tool|Pattern Stamp Tool",
         "Paint Bucket Tool", "Color Replacement Tool|Adjustment Brush Tool|Tone Brush Tool", "-",
         "Perspective Guide Tool|Drawing Guide Tool", "Ruler Tool|Note Tool|Count Tool",
         "cmd:View/Reference Image|pin|Reference Images", "", "-",
         "Rectangular Marquee Tool|Single Row Marquee Tool|Single Column Marquee Tool", "Elliptical Marquee Tool",
         "Polygonal Lasso Tool", "Lasso Tool",
         "Magic Wand Tool|Quick Selection Tool", "cmd:Select/Color Range|select-color|Similar Color Selection",
         "Selection Brush Tool|Object Selection Tool", "Magnetic Lasso Tool", "-",
         "Zoom Tool", "Hand Tool|Rotate View Tool"}};
    static const ToolCells pdn{2, QSize(25, 25), 18,
        {"Rectangular Marquee Tool|Single Row Marquee Tool|Single Column Marquee Tool", "Move Tool",
         "Lasso Tool|Polygonal Lasso Tool|Magnetic Lasso Tool", "Path Selection Tool|Direct Selection Tool",
         "Elliptical Marquee Tool", "Zoom Tool",
         "Magic Wand Tool|Quick Selection Tool|Object Selection Tool|Selection Brush Tool", "Hand Tool|Rotate View Tool",
         "Paint Bucket Tool|Auto Color Tool", "Gradient Tool|Gradient Mesh Tool",
         "Brush Tool|Mixer Brush Tool|MyPaint Brush Tool", "Eraser Tool|Background Eraser Tool|Magic Eraser Tool",
         "Pencil Tool|Tile Map Tool", "Eyedropper Tool|Color Sampler Tool",
         "Clone Stamp Tool|Pattern Stamp Tool|" + heal, "Color Replacement Tool",
         type, "Line Tool|Curvature Pen Tool|Pen Tool|Freeform Pen Tool",
         "Rectangle Tool|Ellipse Tool|Triangle Tool|Polygon Tool|Custom Shape Tool"}};
    // Affinity: each persona (Vector, Pixel, Layout, AI) brings its own tools.
    static const QStringList viewTools = {"-", "Hand Tool|Rotate View Tool", "Zoom Tool", "-"};
    static const QSize af(40, 36);
    static const ToolCells affinity[4] = {
        {1, af, 18, QStringList{"Move Tool", "Artboard Tool", "Direct Selection Tool|Path Selection Tool", "Convert Point Tool|Add Anchor Point Tool|Delete Anchor Point Tool",
                    "Curvature Pen Tool", "Pen Tool", "Pencil Tool|Freeform Pen Tool", "Brush Tool|Mixer Brush Tool|MyPaint Brush Tool", "Gradient Tool|Gradient Mesh Tool|Paint Bucket Tool|Auto Color Tool",
                    "Rectangle Tool|Ellipse Tool|Triangle Tool|Polygon Tool|Line Tool", "Custom Shape Tool|Comic Panel Tool|Speech Balloon Tool", type, "Frame Tool",
                    "Crop Tool|Perspective Crop Tool", "Ruler Tool|Perspective Guide Tool|Drawing Guide Tool|Note Tool|Count Tool", "Eyedropper Tool|Color Sampler Tool"} + viewTools},
        {1, af, 18, QStringList{"Move Tool", "Crop Tool|Perspective Crop Tool", "Selection Brush Tool|Quick Selection Tool|Object Selection Tool|Magic Wand Tool",
                    "Rectangular Marquee Tool|Elliptical Marquee Tool|Single Row Marquee Tool|Single Column Marquee Tool", "Lasso Tool|Polygonal Lasso Tool|Magnetic Lasso Tool",
                    "Brush Tool|Pencil Tool|Tile Map Tool|Mixer Brush Tool|Color Replacement Tool|MyPaint Brush Tool|Adjustment Brush Tool", "Eraser Tool|Background Eraser Tool|Magic Eraser Tool",
                    "Gradient Tool|Gradient Mesh Tool|Paint Bucket Tool|Auto Color Tool", "Dodge Tool|Burn Tool|Sponge Tool|Tone Brush Tool", "Clone Stamp Tool|Pattern Stamp Tool", "History Brush Tool|Art History Brush Tool",
                    heal, "Smudge Tool|Blur Tool|Sharpen Tool", type, "Eyedropper Tool|Color Sampler Tool"} + viewTools},
        {1, af, 18, QStringList{"Move Tool", "Artboard Tool|Slice Tool|Slice Select Tool", "Direct Selection Tool|Path Selection Tool", "Pen Tool|Curvature Pen Tool|Freeform Pen Tool",
                    type, "Frame Tool|Comic Panel Tool|Speech Balloon Tool", "Rectangle Tool|Ellipse Tool|Triangle Tool|Polygon Tool|Line Tool|Custom Shape Tool", "Gradient Tool|Gradient Mesh Tool|Paint Bucket Tool",
                    "Crop Tool", "Ruler Tool|Note Tool|Count Tool", "Eyedropper Tool|Color Sampler Tool"} + viewTools},
        {1, af, 18, QStringList{"Move Tool", "Object Selection Tool|Quick Selection Tool|Selection Brush Tool|Magic Wand Tool", "Rectangular Marquee Tool|Elliptical Marquee Tool", "Lasso Tool|Polygonal Lasso Tool|Magnetic Lasso Tool",
                    "Remove Tool|Spot Healing Brush Tool|Healing Brush Tool|Patch Tool|Red Eye Tool", "Content-Aware Move Tool", "Edit Photo Text Tool", "cmd:Edit/Generative Fill|sparkle|Generative Fill",
                    "cmd:Image/Generative Expand|expand|Generative Expand", "cmd:Filter/Neural Filters|wand-stars|Neural Filters", "Brush Tool|Pencil Tool", "Eraser Tool"} + viewTools}};
    switch (style) {
    case Gimp: return gimp;
    case Krita: return krita;
    case PaintNet: return pdn;
    case Affinity: return affinity[std::clamp(persona, 0, 3)];
    default: return none;
    }
}

} // namespace UiStyle
