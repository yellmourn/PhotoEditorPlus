#pragma once

class Document;
class QWidget;

// View > New Guide Layout: columns, rows, gutters and margins as guides (previewed live).
namespace GuideLayoutDialog {
bool run(Document* doc, QWidget* parent);
}
