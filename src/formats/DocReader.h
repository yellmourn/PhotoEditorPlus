#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QStringList>

class Document;
class QObject;

// The helper program docreader/ (docs/pepdocs next to this program): reads InDesign, Affinity, CorelDRAW, EPS and USD
// files. It runs on its own, so that a damaged file can only stop the helper. What it hands over is described in
// docreader/src/out.rs; here it becomes layers and pages.
namespace DocReader {

bool available(); // env PEP_DOCS_HOST = another helper

// Runs the helper: what it writes goes into `folder`. False with the reason in `why`.
bool run(const QString& command, const QString& path, const QString& folder, QString* why, QByteArray* answer = nullptr);

// Affinity, CorelDRAW, InDesign: layers with shapes, type and pictures, and pages. Null = could not be read.
Document* read(const QString& path, QString* error, QObject* parent = nullptr);
// The small picture inside the file; null when there is none.
QImage preview(const QString& path);
// EPS and PostScript: the first page as a picture on a clear background.
Document* readEps(const QString& path, QString* error, QObject* parent = nullptr);
// The same file as a PDF; empty = could not be drawn.
QByteArray epsAsPdf(const QString& path, QString* why, QStringList* notes = nullptr);

} // namespace DocReader
