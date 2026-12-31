// Where every menu command stands. The menus are built all over the program (createMenus and its helpers) and get
// their ids there ("Edit/Puppet Warp": shortcuts, recorded actions, lessons and help use them, so an id never changes).
// Then tidyMenus() puts the commands in the order below. A new command that isn't named here lands at the end of the
// menu it was made in, and the check in tests/LooksChecks.cpp asks for a place for it.
#include "MainWindow.h"

#include "Shortcuts.h"

#include <QAction>
#include <QMenu>
#include <QMenuBar>

#include <vector>

namespace {

// [Title]        a menu of the menu bar; "[Title = File/X]" makes the submenu File/X one
// Edit/Undo      a command or a whole submenu, by its id
// > Title        a submenu (made here, unless "Edit/Title" is one already) with the lines indented below it
// -              a line between groups
// *              here goes what isn't named, in the order it was made in
const char* const kLayout = R"(
[File]
File/New
File/Open
File/Browse Photos
File/Open in Camera Raw
File/Open Recent
> &Templates
  File/New from Template
  File/Save as Template
> Clou&d
  File/Open from Cloud
  File/Save to Cloud
-
File/Close
File/Close All
-
File/Save
File/Save As
File/Save a Copy
File/Revert
File/Version History
-
> Pla&ce
  File/Place Embedded
  File/Place Linked
File/Import
File/Export
File/Generate
-
File/Automate
File/Scripts
File/Time-Lapse
-
File/File Info
File/Print Layout
File/Print
File/Print One Copy
-
File/Exit

[Edit]
Edit/Undo
Edit/Redo
Edit/Fade
-
Edit/Cut
Edit/Copy
Edit/Copy Merged
Edit/Paste
> Edit/Paste Special
  Edit/Paste as New Document
Edit/Clear
-
Edit/Fill
> Fill with Color
  Edit/Fill with Foreground Color
  Edit/Fill with Background Color
Edit/Stroke
> &Retouch
  Edit/Content-Aware Fill
  Edit/Remove Selected Area
  Edit/Find Distractions
  Edit/Hide Private Things
  Edit/Remove Wires and Power Lines
  -
  Edit/Sky Replacement
-
Edit/Free Transform
Edit/Transform
> &Warp and Scale
  Edit/Content-Aware Scale
  Edit/Puppet Warp
  Edit/Cage Warp
  Edit/Perspective Warp
> Auto-Align and Blend
  Edit/Auto-Align Layers
  Edit/Auto-Blend Layers
-
> &Define Preset
  Edit/Define Brush Preset
  Edit/Define Pattern
  Edit/Define Custom Shape
> Color Mana&gement
  Edit/Color Settings
  Edit/Assign Profile
  Edit/Convert to Profile
-
Edit/Customize Toolbar
Edit/Keyboard Shortcuts
Edit/Preferences

[Image]
Image/Mode
-
Image/Adjustments
-
Image/Auto Tone
Image/Auto Contrast
Image/Auto Color
-
Image/Image Size
Image/Canvas Size
Image/Image Rotation
Image/Crop
Image/Trim
-
Image/Pages
-
Image/Duplicate
Image/Apply Image
Image/Calculations
-
Image/Variables

[Layer]
Layer/New
Layer/Duplicate Layer
Layer/Delete Layer
Layer/Rename Layer
-
Layer/Layer Style
Layer/New Fill Layer
Layer/New Adjustment Layer
Layer/New Live Filter Layer
-
Layer/Layer Mask
Layer/Vector Mask
Layer/Live Mask
Layer/Create/Release Clipping Mask
-
Layer/Smart Objects
Layer/Image Trace
Layer/Rasterize
Layer/Sprite Animation
-
Layer/Group Layers
Layer/Ungroup Layers
Layer/Hide/Show Layers
Layer/Lock/Unlock Layers
-
Layer/Arrange
Layer/Align
Layer/Distribute
-
Layer/Merge Down
Layer/Merge Visible
Layer/Flatten Image
Layer/Clean Up Layers
-
Layer/Matting

[Select]
*

[Filter]
Filter/Last Filter
-
Filter/Convert for Smart Filters
Filter/Smart Filters
-
Filter/Filter Gallery
Filter/Camera Raw Filter
Filter/Lens Correction
Filter/Adaptive Wide Angle
Filter/Liquify
Filter/Vanishing Point
-
Filter/Portrait Touch-Up
Filter/Repair Old Photo
-
> Gallery &Effects
  Filter/Artistic
  Filter/Brush Strokes
  Filter/Sketch
  Filter/Texture
*

[A&I]
Edit/Generative Fill
Image/Generative Expand
Edit/Describe a Change
Edit/Draw a Change
-
Select/Subject
Select/Select by Typing
Layer/Remove Background
Edit/Remove Reflections
-
Edit/Harmonize
Edit/Rotate Object
Edit/Split into Layers
-
Filter/Neural Filters
Image/Upscale
-
Edit/Preferences/Local Models

[&3D = File/3D Model]
*
-
File/Minecraft

[View]
View/Zoom In
View/Zoom Out
View/Fit on Screen
View/100%
View/200%
-
View/Rotate View
View/Flip View Horizontal
View/Full Screen
-
View/Split View (Before / After)
View/Pattern Preview
View/360° Photo
View/Reference Image
-
View/Proof Setup
View/Proof Colors
View/Gamut Warning
-
View/Extras
> View/Show
  -
  View/Pixel Grid
View/Rulers
> &Guides
  View/New Guide
  View/New Guide Layout
  View/New Guides From Shape
  -
  View/Lock Guides
  View/Clear Guides
> Sli&ces
  Layer/New Layer Based Slice
  -
  View/Lock Slices
  View/Clear Slices
-
View/Snap
View/Snap To

[Type]
Type/Panels
Type/Anti-Alias
Type/Orientation
Type/Language
-
Type/Convert to Paragraph Text
> &Convert Type
  Type/Create Work Path
  Type/Convert to Shape
  Type/Convert to Frame
  -
  Type/Rasterize Type Layer
-
Type/Edit Text in Photo
Type/Warp Text
Type/Flip Type on Path
-
> &Fonts
  Type/Font Browser
  Type/Match Font
  -
  Type/Replace Missing Fonts
Type/Insert Dynamic Text
-
Edit/Check Spelling
Edit/Find and Replace Text

[Plug-ins]
Plug-ins/Make a Plug-in
Plug-ins/Add Plug-in File
Plug-ins/Plug-in Manager
Plug-ins/Open Plug-in Folder

[Window]
Window/Arrange
Window/Workspace
Window/Contextual Task Bar
Window/Options
Window/Tools
-
Window/Actions
Window/Adjustments
Window/Channels
Window/History
Window/Info
Window/Layer Comps
Window/Layers
Window/Navigator
Window/Pages
Window/Paths
Window/Properties
Window/Timeline
-
> &Brush Panels
  Window/Brush Settings
  Window/Brushes
  Window/Clone Source
  Window/Tool Presets
> &Color Panels
  Window/Color
  Window/Color Wheel
  Window/Gradients
  Window/Histogram
  Window/Swatches
> &Type Panels
  Window/Character
  Window/Character Styles
  Window/Glyphs
  Window/Paragraph
  Window/Paragraph Styles
> &Preset Panels
  Window/Patterns
  Window/Shapes
  Window/Styles
> &3D and Game Panels
  Window/Materials
  Window/Minecraft Addon
  Window/Pixel Art
  Window/Sprite Animation
> &Notes and Measuring
  Window/Measurement Log
  Window/Notes

[Help]
*
)";

} // namespace

void MainWindow::tidyMenus()
{
    QMenuBar* bar = menuBar();
    m_menuProblems.clear();
    struct Item {
        QAction* action;
        QString id;
        bool placed = false;
    };
    // What there is, menu by menu, in the order it was made in. Then the menus are emptied.
    QHash<QString, QMenu*> tops;
    QHash<QMenu*, std::vector<Item>> made;
    QHash<QString, std::pair<QMenu*, int>> byId;
    auto take = [&](QMenu* m, const QString& path) {
        std::vector<Item>& items = made[m];
        for (QAction* a : m->actions()) {
            const QString id = a->isSeparator() ? QString() : path + "/" + Shortcuts::cleanText(a->text());
            if (!id.isEmpty())
                byId.insert(id, {m, int(items.size())});
            items.push_back({a, id});
        }
        for (const Item& i : items)
            m->removeAction(i.action);
    };
    for (QAction* a : bar->actions())
        if (a->menu()) {
            const QString name = Shortcuts::cleanText(a->text());
            tops.insert(name, a->menu());
            take(a->menu(), name);
        }

    // Menus with a "*": what is left is known only at the end.
    QHash<QMenu*, QAction*> star;
    QMenu* top = nullptr;
    QMenu* sub = nullptr;
    QAction* before = nullptr; // the menu bar keeps its order; new menus go behind the one named before them
    const QStringList lines = QString::fromUtf8(kLayout).split('\n', Qt::SkipEmptyParts);
    auto place = [&](QMenu* into, const QString& id) -> QAction* {
        const auto it = byId.constFind(id);
        if (it != byId.constEnd()) {
            Item& item = made[it->first][size_t(it->second)];
            if (item.placed)
                m_menuProblems << "twice in the menus: " + id;
            item.placed = true;
            into->addAction(item.action);
            return item.action;
        }
        if (QAction* a = Shortcuts::findCommand(id)) { // inside a submenu: it stands there too
            into->addAction(a);
            return a;
        }
        m_menuProblems << "no menu command " + id;
        return nullptr;
    };
    for (const QString& line : lines) {
        const QString text = line.trimmed();
        if (text.startsWith('[')) {
            const QString title = text.mid(1, text.size() - 2).section(" = ", 0, 0), from = text.mid(1, text.size() - 2).section(" = ", 1);
            top = tops.value(title);
            if (!top) {
                const auto it = byId.constFind(from);
                if (it != byId.constEnd()) {
                    Item& item = made[it->first][size_t(it->second)];
                    item.placed = true;
                    top = item.action->menu();
                    take(top, from);
                } else {
                    top = new QMenu(this);
                }
                top->setTitle(title);
                const auto all = bar->actions();
                bar->insertMenu(all.value(all.indexOf(before) + 1), top);
            }
            top->setToolTipsVisible(true);
            before = top->menuAction();
            sub = nullptr;
            if (Shortcuts::cleanText(title) == "AI")
                m_aiMenu = top;
            continue;
        }
        if (text.startsWith("> ")) {
            const QString title = text.mid(2);
            sub = nullptr;
            if (byId.contains(title)) {
                QAction* a = place(top, title);
                sub = a ? a->menu() : nullptr;
            }
            if (!sub)
                sub = top->addMenu(title);
            sub->setToolTipsVisible(true);
            continue;
        }
        QMenu* into = line.startsWith(' ') && sub ? sub : top;
        if (text == "-")
            into->addSeparator();
        else if (text == "*")
            star.insert(top, top->addSeparator()); // (filled below, when it's known what is left)
        else
            place(into, text);
    }
    for (auto it = star.begin(); it != star.end(); ++it) {
        for (Item& i : made[it.key()])
            if (!i.placed) {
                i.placed = true;
                it.key()->insertAction(it.value(), i.action);
            }
        it.key()->removeAction(it.value());
        delete it.value();
    }
    for (auto it = made.begin(); it != made.end(); ++it)
        for (const Item& i : it.value()) {
            if (i.placed)
                continue;
            if (i.id.isEmpty()) {
                delete i.action; // a line of the old order
                continue;
            }
            m_menuProblems << "no place in the menus for " + i.id;
            it.key()->addAction(i.action);
        }
    // Between the other AI commands "Subject" alone says too little.
    if (QAction* a = Shortcuts::findCommand("Select/Subject"))
        a->setText("Select Subject");
}
