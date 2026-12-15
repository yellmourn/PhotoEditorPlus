#pragma once

#include <QImage>
#include <QJsonObject>
#include <QString>

class Document;

// Layer comps: saved snapshots of which layers are visible, where they sit and how they look,
// so several layouts can live in one document. Stored in Document::meta()["comps"].
namespace LayerComps {

enum Flag { Visibility = 1, Position = 2, Appearance = 4 };

int count(const Document* doc);
QJsonObject at(const Document* doc, int index);
int create(Document* doc, const QString& name, const QString& comment, int flags);
void update(Document* doc, int index);           // re-capture with the same options
void setInfo(Document* doc, int index, const QString& name, const QString& comment, int flags);
void remove(Document* doc, int index);
bool apply(Document* doc, int index);            // one undo step
int lastApplied(const Document* doc);
QImage render(const Document* doc, int index);   // the comp's look, without changing the document

} // namespace LayerComps
