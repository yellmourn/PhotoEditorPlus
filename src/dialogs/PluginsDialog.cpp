#include "dialogs/PluginsDialog.h"

#include "dialogs/FilterDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

using PyPlugins::Catalog;
using PyPlugins::Item;
using PyPlugins::Plugin;

namespace {

QString esc(const QString& s) { return s.toHtmlEscaped().replace('\n', "<br>"); }

QString wants(const QStringList& needs)
{
    QStringList out;
    for (const QString& n : needs)
        out << (n == "internet" ? "use the internet" : n == "files" ? "write files anywhere on this PC" : "start other programs");
    if (out.size() > 1) {
        const QString last = out.takeLast();
        return out.join(", ") + " and " + last;
    }
    return out.join(QString());
}

QString missing()
{
    return "The part of PhotoEditorPlus that runs plug-ins isn't here. Install PhotoEditorPlus again to get it back.";
}

} // namespace

// ------------------------------------------------------------------ asking

bool PluginsDialog::allow(Plugin& p, QWidget* parent)
{
    const bool changed = p.state == Plugin::Changed;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool fine = Catalog::get().peek(p);
    QApplication::restoreOverrideCursor();
    if (!fine) {
        showProblem(p, {{"error", p.error}, {"details", p.details}, {"line", p.line}}, parent);
        return false;
    }
    QMessageBox box(QMessageBox::Question, "Plug-in", changed ? QString("The plug-in “%1” was changed. Use the new version?").arg(p.name)
                                                             : QString("Turn on the plug-in “%1”?").arg(p.name), QMessageBox::NoButton, parent);
    QString text;
    if (!p.about.isEmpty())
        text += p.about.section("\n\n", 0, 0).left(500) + "\n\n";
    if (!p.needs.isEmpty())
        text += "It asks to " + wants(p.needs) + ".\n\n";
    text += "A plug-in is a program and runs with your own rights on this PC. Only turn on plug-ins from someone you trust, or ones you had made yourself.";
    box.setInformativeText(text);
    QPushButton* yes = box.addButton(changed ? "Use New Version" : "Turn On", QMessageBox::AcceptRole);
    QPushButton* no = box.addButton("Not Now", QMessageBox::RejectRole);
    box.setDefaultButton(p.needs.isEmpty() ? yes : no);
    box.setEscapeButton(no);
    box.exec();
    return box.clickedButton() == yes;
}

QString PluginsDialog::fixRequest(const Plugin& p, const QVariantMap& a)
{
    QString t = QString("My plug-in “%1” for the image editor PhotoEditorPlus doesn't work. Please find the mistake and send me the whole corrected "
                        "file in one code block, so that I can paste it into the program.\n\nWhat the program says:\n%2\n")
                    .arg(p.name, PyPlugins::problemText(a));
    const QString details = a.value("details").toString().trimmed(), printed = a.value("printed").toString().trimmed();
    if (!details.isEmpty())
        t += "\n```\n" + details + "\n```\n";
    if (!printed.isEmpty() && printed != details)
        t += "\nIt printed:\n```\n" + printed + "\n```\n";
    QFile f(QFileInfo(p.path).isDir() ? p.path + "/__init__.py" : p.path);
    if (f.open(QIODevice::ReadOnly))
        t += "\nThe plug-in:\n```python\n" + QString::fromUtf8(f.readAll()) + "\n```\n";
    return t + "\nHow plug-ins are written:\n\n" + PyPlugins::guide();
}

void PluginsDialog::showProblem(const Plugin& p, const QVariantMap& a, QWidget* parent)
{
    const bool said = a.value("plain").toBool(); // the plug-in itself says why: nothing to repair
    QMessageBox box(QMessageBox::Information, "Plug-in", QString("“%1” could not finish.").arg(p.name), QMessageBox::Ok, parent);
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(PyPlugins::problemText(a) + (said ? QString() : QString("\n\nYour picture was not changed.")));
    QPushButton* copy = said ? nullptr : box.addButton("Copy Problem for Claude", QMessageBox::ActionRole);
    box.setEscapeButton(QMessageBox::Ok);
    if (copy)
        copy->setToolTip("Copies the message and the plug-in. Paste it into a chat with Claude to get it repaired.");
    box.exec();
    if (copy && box.clickedButton() == copy)
        QApplication::clipboard()->setText(fixRequest(p, a));
}

// ------------------------------------------------------------------ manager

PluginsDialog::PluginsDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Plug-in Manager");
    resize(760, 480);
    auto* lay = new QVBoxLayout(this);
    if (!PyPlugins::available()) {
        auto* l = new QLabel(missing(), this);
        l->setWordWrap(true);
        lay->addWidget(l);
    }
    auto* row = new QHBoxLayout;
    lay->addLayout(row, 1);
    m_list = new QListWidget(this);
    m_list->setMinimumWidth(250);
    row->addWidget(m_list, 2);
    auto* side = new QVBoxLayout;
    row->addLayout(side, 3);
    m_text = new QLabel(this);
    m_text->setWordWrap(true);
    m_text->setTextFormat(Qt::RichText);
    m_text->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_text->setMargin(8);
    m_text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(m_text);
    side->addWidget(scroll, 1);
    auto* own = new QHBoxLayout;
    side->addLayout(own);
    m_problem = new QPushButton("Copy Problem for Claude", this);
    m_remove = new QPushButton("Remove", this);
    own->addWidget(m_problem);
    own->addStretch();
    own->addWidget(m_remove);
    auto* bottom = new QHBoxLayout;
    lay->addLayout(bottom);
    auto* make = new QPushButton("Make a Plug-in…", this);
    auto* add = new QPushButton("Add File…", this);
    auto* folder = new QPushButton("Open Folder", this);
    auto* close = new QPushButton("Close", this);
    for (QPushButton* b : {make, add, folder})
        bottom->addWidget(b);
    bottom->addStretch();
    bottom->addWidget(close);
    close->setDefault(true);
    for (QPushButton* b : {make, add, folder})
        b->setEnabled(PyPlugins::available());

    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    connect(make, &QPushButton::clicked, this, &PluginsDialog::makeRequested);
    connect(folder, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl::fromLocalFile(PyPlugins::userFolder())); });
    connect(add, &QPushButton::clicked, this, [this] {
        for (const QString& f : QFileDialog::getOpenFileNames(this, "Add Plug-in", QString(), "Plug-ins (*.py)")) {
            QString why;
            const QString key = Catalog::get().add(f, &why);
            const Plugin* p = Catalog::get().find(key);
            if (!p) {
                QMessageBox::warning(this, "Add Plug-in", why);
                continue;
            }
            Plugin copy = *p;
            if (p->state != Plugin::On && allow(copy, this))
                Catalog::get().setOn(key, true);
        }
    });
    connect(m_remove, &QPushButton::clicked, this, [this] {
        const Plugin* p = Catalog::get().find(currentKey());
        if (!p || QMessageBox::question(this, "Remove Plug-in", QString("Remove “%1”? Its file goes to the Recycle Bin.").arg(p->name)) != QMessageBox::Yes)
            return;
        QString why;
        if (!Catalog::get().remove(QString(p->key), &why) && !why.isEmpty())
            QMessageBox::warning(this, "Remove Plug-in", why);
    });
    connect(m_problem, &QPushButton::clicked, this, [this] {
        if (const Plugin* p = Catalog::get().find(currentKey()))
            QApplication::clipboard()->setText(fixRequest(*p, {{"error", p->error}, {"details", p->details}, {"line", p->line}}));
    });
    connect(m_list, &QListWidget::currentRowChanged, this, [this] { showCurrent(); });
    connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem* i) {
        if (m_filling)
            return;
        const QString key = i->data(Qt::UserRole).toString();
        const bool on = i->checkState() == Qt::Checked;
        QTimer::singleShot(0, this, [this, key, on] { // (the list is filled anew: not from inside its own signal)
            const Plugin* p = Catalog::get().find(key);
            if (!p)
                return;
            Plugin copy = *p;
            // What was allowed before doesn't need to be asked again.
            const bool known = p->builtIn || QSettings().value("plugins/on/" + key).toString() == p->hash;
            if (on && !known && !allow(copy, this)) {
                fill();
                return;
            }
            QApplication::setOverrideCursor(Qt::WaitCursor);
            Catalog::get().setOn(key, on);
            QApplication::restoreOverrideCursor();
        });
    });
    connect(&Catalog::get(), &Catalog::changed, this, &PluginsDialog::fill);
    fill();
}

QString PluginsDialog::currentKey() const
{
    const QListWidgetItem* i = m_list->currentItem();
    return i ? i->data(Qt::UserRole).toString() : QString();
}

void PluginsDialog::fill()
{
    const QString had = currentKey();
    m_filling = true;
    m_list->clear();
    for (const bool builtIn : {false, true})
        for (const Plugin& p : Catalog::get().plugins()) {
            if (p.builtIn != builtIn)
                continue;
            const char* note = p.state == Plugin::Broken ? "  (doesn't work)" : p.state == Plugin::Changed ? "  (changed)" : p.state == Plugin::New ? "  (new)" : "";
            auto* i = new QListWidgetItem(p.name + note, m_list);
            i->setData(Qt::UserRole, p.key);
            i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            i->setCheckState(p.state == Plugin::On || p.state == Plugin::Broken ? Qt::Checked : Qt::Unchecked);
            if (p.state == Plugin::Broken)
                i->setForeground(QColor("#ffb36b"));
            if (p.key == had)
                m_list->setCurrentItem(i);
        }
    if (!m_list->currentItem() && m_list->count())
        m_list->setCurrentRow(0);
    m_filling = false;
    showCurrent();
}

void PluginsDialog::showCurrent()
{
    const Plugin* p = Catalog::get().find(currentKey());
    m_remove->setVisible(p && !p->builtIn);
    m_problem->setVisible(p && p->state == Plugin::Broken);
    if (!p) {
        m_text->setText(PyPlugins::available() ? "No plug-ins yet." : QString());
        return;
    }
    QString t = QString("<h3>%1</h3>").arg(esc(p->name));
    QStringList small;
    if (p->builtIn)
        small << "Comes with PhotoEditorPlus";
    else if (!p->author.isEmpty())
        small << "By " + esc(p->author);
    if (!p->version.isEmpty() && !p->builtIn)
        small << "Version " + esc(p->version);
    if (!p->builtIn)
        small << esc(QFileInfo(p->path).fileName());
    t += "<p style='color:#9a9a9a'>" + small.join(" · ") + "</p>";
    if (p->state == Plugin::Broken)
        t += "<p style='color:#ffb36b'><b>It doesn't work.</b><br>" + esc(p->error) + (p->line ? QString(" (line %1)").arg(p->line) : QString()) + "</p>";
    if (p->state == Plugin::New || p->state == Plugin::Changed)
        t += "<p>Tick it to turn it on.</p>";
    if (!p->about.isEmpty())
        t += "<p>" + esc(p->about) + "</p>";
    if (!p->needs.isEmpty())
        t += "<p><b>It may " + wants(p->needs) + ".</b></p>";
    const char* kinds[] = {"Filter", "Command", "Tool"};
    if (!p->items.empty())
        t += "<p><b>What it adds</b></p>";
    for (const Item& i : p->items)
        t += QString("<p>%1: <b>%2</b>%3</p>").arg(kinds[i.kind], esc(i.name), i.about.isEmpty() || i.about == p->about ? QString() : "<br>" + esc(i.about));
    m_text->setText(t);
}

// ------------------------------------------------------------------ make one

QString MakePluginDialog::request(const QString& wish)
{
    return "Please write a plug-in for the image editor PhotoEditorPlus. What I want:\n\n" + wish.trimmed()
           + "\n\nI don't write code myself: send me the finished plug-in as one Python file in a single code block, so that I can copy it and paste it into "
             "the program, and tell me in one or two plain sentences how to use it. This is how plug-ins are written:\n\n"
           + PyPlugins::guide();
}

MakePluginDialog::MakePluginDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Make a Plug-in");
    setMinimumWidth(560);
    auto* lay = new QVBoxLayout(this);
    lay->setSpacing(10);
    auto label = [&](const QString& text) {
        auto* l = new QLabel(text, this);
        l->setWordWrap(true);
        lay->addWidget(l);
        return l;
    };
    label("<b>1. Say what you want</b><br>A filter, a command or a tool, in your own words. Which settings should it have?");
    m_wish = new QPlainTextEdit(this);
    m_wish->setPlaceholderText("For example: a filter that turns the picture into colored glass tiles, with sliders for the size of the tiles and the width of the lines.");
    m_wish->setMinimumHeight(110);
    m_wish->setTabChangesFocus(true);
    m_wish->setPlainText(QSettings().value("plugins/wish").toString());
    lay->addWidget(m_wish);
    label("<b>2. Give it to Claude</b><br>Copy the request and paste it into a chat with Claude (or another AI). It holds your words and everything there is to "
          "know about plug-ins.");
    auto* copyRow = new QHBoxLayout;
    lay->addLayout(copyRow);
    auto* copy = new QPushButton("Copy Request", this);
    auto* copied = new QLabel(this);
    copyRow->addWidget(copy);
    copyRow->addWidget(copied, 1);
    label("<b>3. Bring the answer back</b><br>Copy the whole answer, or just the code in it. Then:");
    auto* pasteRow = new QHBoxLayout;
    lay->addLayout(pasteRow);
    auto* paste = new QPushButton("Paste Plug-in", this);
    m_fix = new QPushButton("Copy Problem for Claude", this);
    m_fix->hide();
    pasteRow->addWidget(paste);
    pasteRow->addWidget(m_fix);
    pasteRow->addStretch();
    m_state = label(QString());
    m_state->setTextFormat(Qt::PlainText);
    m_state->hide();
    auto* box = new QDialogButtonBox(QDialogButtonBox::Close, this);
    lay->addWidget(box);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    if (!PyPlugins::available()) {
        m_state->setText(missing());
        m_state->show();
        paste->setEnabled(false);
    }
    auto wished = [this, copy, copied] {
        copy->setEnabled(!m_wish->toPlainText().trimmed().isEmpty());
        copied->clear();
    };
    connect(m_wish, &QPlainTextEdit::textChanged, this, wished);
    wished();
    connect(copy, &QPushButton::clicked, this, [this, copied] {
        QSettings().setValue("plugins/wish", m_wish->toPlainText());
        QApplication::clipboard()->setText(request(m_wish->toPlainText()));
        copied->setText("Copied. Now paste it into a chat.");
    });
    connect(paste, &QPushButton::clicked, this, [this] { take(QApplication::clipboard()->text()); });
    connect(m_fix, &QPushButton::clicked, this, [this] {
        if (const Plugin* p = Catalog::get().find(m_key)) {
            QApplication::clipboard()->setText(PluginsDialog::fixRequest(*p, {{"error", p->error}, {"details", p->details}, {"line", p->line}}));
            m_state->setText("Copied. Paste it into the same chat, then bring the new answer back here.");
        }
    });
}

void MakePluginDialog::take(const QString& text)
{
    auto say = [this](const QString& s) {
        m_state->setText(s);
        m_state->show();
    };
    m_fix->hide();
    if (text.trimmed().isEmpty())
        return say("There is no text on the clipboard. Copy the answer first.");
    QString why;
    const QString key = Catalog::get().addText(text, QString(), &why);
    if (key.isEmpty())
        return say(why);
    const Plugin* p = Catalog::get().find(key);
    if (!p)
        return say("The plug-in could not be saved.");
    if (p->state != Plugin::On) {
        Plugin copy = *p;
        // A mistake that shows without running it is told here, not in a window of its own.
        if (Catalog::get().peek(copy) && !PluginsDialog::allow(copy, this)) {
            Catalog::get().setSeen(key);
            return say(QString("“%1” is saved but turned off. You can turn it on in the Plug-in Manager.").arg(copy.name));
        }
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    Catalog::get().setOn(key, true);
    QApplication::restoreOverrideCursor();
    p = Catalog::get().find(key);
    if (!p)
        return;
    m_key = key;
    if (p->state == Plugin::Broken) {
        m_fix->show();
        return say("It doesn't work yet: " + p->error);
    }
    QStringList names;
    for (const Item& i : p->items)
        names << "Plug-ins › " + QString(i.kind == Item::Filter ? "Filters" : i.kind == Item::Command ? "Commands" : "Tools") + " › " + i.name;
    say("Ready. You find it here:\n" + names.join('\n'));
    QSettings().remove("plugins/wish");
}

// ------------------------------------------------------------------ settings of a command

PluginSettingsDialog::PluginSettingsDialog(const Item& item, const QJsonObject& start, QWidget* parent)
    : QDialog(parent), m_def(PyPlugins::settingsDef(item))
{
    setWindowTitle(item.name);
    auto* lay = new QVBoxLayout(this);
    if (!item.about.isEmpty()) {
        auto* l = new QLabel(item.about, this);
        l->setTextFormat(Qt::PlainText);
        l->setWordWrap(true);
        l->setMaximumWidth(440);
        lay->addWidget(l);
    }
    m_panel = new FilterParamPanel(m_def, start, this);
    lay->addWidget(m_panel);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    box->button(QDialogButtonBox::Ok)->setText("Run");
    QPushButton* reset = box->addButton("Reset", QDialogButtonBox::ResetRole);
    lay->addWidget(box);
    connect(reset, &QPushButton::clicked, this, [this] { m_panel->reset(); });
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

QJsonObject PluginSettingsDialog::settings() const { return m_panel->params(); }
