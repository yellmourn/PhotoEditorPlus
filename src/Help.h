#pragma once

#include <QList>
#include <QString>

// The pages of Help > PhotoEditorPlus Help (F1), shown by dialogs/HelpWindow. The words are in resources/help/help.txt:
//   # Section
//   ## id | Title | more words to find it by
//   text; "- " and "1. " start list lines, "### " a heading, **bold**
//   {menu:Edit/Fill} = where the command is now (click = opens the menu), {keys:Edit/Fill} = its shortcut,
//   {tool:Brush Tool} = link to the tool's page, {key:Brush Tool} = " (its key is B)" when it has one,
//   {panel:Layers} = opens the panel, {topic:id} = link to a page, {lesson:id} = starts a lesson
// Pages about tools, shortcuts and single commands are not in the file: HelpWindow makes them from the program itself.
namespace Help {

struct Topic {
    QString id, section, title, keywords, body;
};

const QList<Topic>& topics();
const Topic* find(const QString& id);

} // namespace Help
