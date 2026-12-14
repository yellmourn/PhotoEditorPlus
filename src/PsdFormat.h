#pragma once

#include <QString>

class Document;
class QObject;

// Reading and writing Photoshop-format (.psd / .psb) files.
namespace Psd {

Document* read(const QString& path, QString* errorMessage, QObject* parent = nullptr);
bool write(const Document& doc, const QString& path, QString* errorMessage);

} // namespace Psd
