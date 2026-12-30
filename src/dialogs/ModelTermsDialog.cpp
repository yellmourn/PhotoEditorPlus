#include "dialogs/ModelTermsDialog.h"

#include "ai/AiCatalog.h"
#include "ai/AiPacks.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

ModelTermsDialog::ModelTermsDialog(const AiCatalog::Pack& pack, QWidget* parent) : QDialog(parent)
{
    const QString name = pack.terms == "sam-license.txt" ? QString("SAM 3") : pack.choice.isEmpty() ? pack.name : pack.choice;
    setWindowTitle("License of " + name);
    auto* v = new QVBoxLayout(this);
    auto label = [this, v](const QString& text) {
        auto* l = new QLabel(text, this);
        l->setWordWrap(true);
        v->addWidget(l);
    };
    if (pack.terms == "sam-license.txt") {
        label("<b>Select by Typing uses SAM 3, a model by Meta.</b>");
        label("It is free, also for paid work. But it belongs to Meta, and their license applies to you when you use it. In short:"
              "<ul style=\"margin-left: 14px; -qt-list-indent: 0;\">"
              "<li>Not for the military, weapons, nuclear industry or espionage, and not against trade sanctions.</li>"
              "<li>Follow the law, also about privacy and personal data.</li>"
              "<li>Whoever passes the model on adds this license to it. Don't try to take the model apart.</li>"
              "<li>Meta gives no warranty.</li></ul>"
              "Only the license itself counts, not this summary:");
    } else {
        label(QString("<b>Using %1 is allowed for non-commercial purposes only.</b>").arg(name.toHtmlEscaped()));
        label("PhotoEditorPlus is free, but this model belongs to Black Forest Labs, and their license applies to you when you use it. In short:"
              "<ul style=\"margin-left: 14px; -qt-list-indent: 0;\">"
              "<li><b>Using the model:</b> for personal projects, hobbies, study or to try it out. Not for paid work, or work for a business or employer.</li>"
              "<li><b>Finished pictures:</b> section 2d lets you use them for any purpose, also commercially, except where the license forbids it. "
              "You may not train a competing AI model with them, for example. Section 4a also forbids commercial use of \"any data produced by\" the model, "
              "so the license isn't fully clear here.</li>"
              "<li>Don't make anything unlawful with it, or anything that violates other people's rights.</li>"
              "<li>Look at the pictures before you share them, and say that AI was used where the law asks for that.</li></ul>"
              "To be safe, choose another image model for anything commercial, for example the smaller FLUX.2 klein. Only the license itself counts, not this summary:");
    }
    QFile f(":/licenses/" + pack.terms);
    const bool there = f.open(QIODevice::ReadOnly);
    auto* text = new QPlainTextEdit(there ? QString::fromUtf8(f.readAll()) : QString("The text of the license is missing."), this);
    text->setObjectName("license");
    text->setReadOnly(true);
    text->setMinimumHeight(220);
    v->addWidget(text, 1);
    auto* agree = new QCheckBox("I have read the license and agree to it", this);
    agree->setObjectName("agree");
    agree->setEnabled(there);
    v->addWidget(agree);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    auto* go = buttons->addButton("Agree and Continue", QDialogButtonBox::AcceptRole);
    go->setObjectName("continue");
    go->setEnabled(false);
    v->addWidget(buttons);
    connect(agree, &QCheckBox::toggled, go, &QPushButton::setEnabled);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this, pack] {
        AiPackInstaller::agreeToTerms(pack);
        accept();
    });
    resize(620, 600);
}

bool ModelTermsDialog::ask(const AiCatalog::Pack& pack, QWidget* parent)
{
    if (AiPackInstaller::termsAgreed(pack))
        return true;
    ModelTermsDialog dlg(pack, parent);
    return dlg.exec() == QDialog::Accepted;
}
