#pragma once

#include <QDialog>

namespace AiCatalog {
struct Pack;
}

// Shows the license of an AI model that has one of its own (Pack::terms) and asks to agree to it before anything is installed.
class ModelTermsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ModelTermsDialog(const AiCatalog::Pack& pack, QWidget* parent = nullptr);

    // True when the pack has no such license, or it was agreed to, now or earlier.
    static bool ask(const AiCatalog::Pack& pack, QWidget* parent);
};
