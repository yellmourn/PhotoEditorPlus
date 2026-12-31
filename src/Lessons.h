#pragma once

#include "GroupShot.h"

#include <QList>
#include <QSize>
#include <QString>
#include <QStringList>

#include <memory>

class Document;

// Help > Lessons: short lessons and a walkthrough for every tool. The words are in resources/lessons/lessons.json;
// LessonCoach shows them step by step on top of the program.
//
// A step has a text, a spot to point at and a sign that it is done:
//   text: {menu:Edit/Fill} = where that command is now, {keys:Edit/Fill} = its shortcut, {tool:Brush Tool} = the tool's
//         name, {key:Brush Tool} = " (its key is B)" when it has one
//   spot: canvas, tools, swatches, browser (the photo browser), tool:<name>, panel:<name>, menu:<command id>, option:<words in the options bar>
//         (option:0 = the first control there), or nothing
//   done: history (a new step in the document), undo, selection, noselection, zoom, view, color, layer (another one is
//         active), meta (guides, notes, slices...), paths (clicks on the canvas), tool:<name>, viewtool:<name>; empty =
//         only the Next button goes on
struct LessonStep {
    QString text, spot, done;
};

struct Lesson {
    QString id;       // "first", or "tool:Brush Tool"
    QString title;
    QString about;
    QString picture;  // practice picture
    QString tool;     // walkthrough of a tool: its name
    int minutes = 0;
    QList<LessonStep> steps;
    QString group;    // heading in the list of lessons
    QString files;    // practice files it needs besides, see practiceFolder
};

namespace Lessons {
const QList<Lesson>& lessons();
const QList<Lesson>& tools();              // in the order of the tool bar
const Lesson* find(const QString& id);
const Lesson* forTool(const QString& name);

// Practice pictures, drawn by the program: scene, overcast, dull, layers, face, old, sign, logo, lines, shape,
// pixels and sprite (32 x 32), blank, robot, prints, wide, film, tiles (320 x 192), crate, evening.
QStringList pictures();
std::unique_ptr<Document> practice(const QString& picture);
// Practice files, for lessons that open several photos, a sound or an addon: photos, wide, group, film, addon. Writes them anew
// into a folder in the program's own data and tells which; empty when that isn't possible.
QStringList fileSets();
QString practiceFolder(const QString& set);
// Where the faces of the drawn practice people are ("group"): no AI would take them for real ones. Empty for all other files.
std::vector<GroupShot::Face> practiceFaces(const QString& path);

bool isDone(const QString& id);
void setDone(const QString& id);
} // namespace Lessons
