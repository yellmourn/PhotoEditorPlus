#include "dialogs/TextSearchDialogs.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "Spell.h"
#include "tools/TextTool.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>

// ------------------------------------------------------------------ searching

namespace {
QChar fold(QChar c, const TextSearch::Options& o)
{
    if (o.ignoreAccents) {
        const QString d = c.decomposition();
        if (!d.isEmpty() && c.decompositionTag() == QChar::Canonical)
            c = d.at(0);
    }
    return o.matchCase ? c : c.toCaseFolded();
}

bool wordChar(const QString& t, int i) { return i >= 0 && i < t.size() && (t[i].isLetterOrNumber() || t[i] == '_'); }
} // namespace

int TextSearch::find(const QString& text, const QString& what, int from, bool forward, const Options& o)
{
    const int n = int(what.size()), last = int(text.size()) - n;
    if (n == 0 || last < 0)
        return -1;
    for (int i = forward ? std::max(0, from) : std::min(last, from - 1); forward ? i <= last : i >= 0; i += forward ? 1 : -1) {
        int k = 0;
        while (k < n && fold(text[i + k], o) == fold(what[k], o))
            ++k;
        if (k < n)
            continue;
        if (o.wholeWord && (wordChar(text, i - 1) || wordChar(text, i + n)))
            continue;
        return i;
    }
    return -1;
}

Document* TextSearch::document() const
{
    CanvasView* v = view ? view() : nullptr;
    return v ? v->document() : nullptr;
}

QVector<quint64> TextSearch::layers(bool all) const
{
    QVector<quint64> out;
    Document* d = document();
    if (!d)
        return out;
    std::function<void(Layer*, bool)> walk = [&](Layer* g, bool shown) {
        for (const auto& c : g->children) {
            const bool vis = shown && c->visible;
            if (c->text && vis && !c->isLocked(Layer::LockPixels) && (all || c.get() == d->activeLayer()))
                out << c->id();
            if (c->isGroup)
                walk(c.get(), vis);
        }
    };
    walk(d->root(), true);
    return out;
}

TextData TextSearch::data(quint64 id) const
{
    CanvasView* v = view();
    if (v && v->textTool()->isEditing() && v->textTool()->editingLayer() == id)
        return v->textTool()->data();
    Layer* l = v ? v->document()->findLayer(id) : nullptr;
    return l && l->text ? TextTool::currentData(l) : TextData();
}

int TextSearch::cursor(quint64 id) const
{
    CanvasView* v = view();
    return v && v->textTool()->isEditing() && v->textTool()->editingLayer() == id ? v->textTool()->cursorPos() : 0;
}

void TextSearch::select(quint64 id, int start, int length)
{
    CanvasView* v = view();
    if (!v)
        return;
    if (pickTypeTool)
        pickTypeTool();
    TextTool* t = v->textTool();
    if (!t->isEditing() || t->editingLayer() != id) {
        Layer* l = v->document()->findLayer(id);
        if (!l)
            return;
        t->startEditing(l, start);
    }
    t->selectRange(start, start + length);
}

void TextSearch::replace(quint64 id, int start, int length, const QString& with)
{
    select(id, start, length);
    CanvasView* v = view();
    if (v && v->textTool()->isEditing()) {
        v->textTool()->modifyData([=](TextData& d) { d.replace(start, length, with); });
        v->textTool()->selectRange(start, start + int(with.size()));
    }
}

void TextSearch::finishTyping()
{
    if (CanvasView* v = view ? view() : nullptr; v && v->textTool()->isEditing())
        v->textTool()->commit();
}

// ------------------------------------------------------------------ Find and Replace Text

FindReplaceDialog::FindReplaceDialog(const TextSearch& search, QWidget* parent) : QDialog(parent), m_search(search)
{
    setWindowTitle("Find And Replace Text");
    m_find = new QLineEdit(this);
    m_change = new QLineEdit(this);
    m_all = new QCheckBox("Search All Layers", this);
    m_forward = new QCheckBox("Forward", this);
    m_case = new QCheckBox("Case Sensitive", this);
    m_word = new QCheckBox("Whole Word Only", this);
    m_accents = new QCheckBox("Ignore Accents", this);
    m_status = new QLabel(this);
    m_status->setStyleSheet("color: #a8a8a8;");
    QSettings s;
    m_all->setChecked(s.value("findText/all", true).toBool());
    m_forward->setChecked(true);
    m_case->setChecked(s.value("findText/case", false).toBool());
    m_word->setChecked(s.value("findText/word", false).toBool());
    m_accents->setChecked(s.value("findText/accents", true).toBool());
    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignLeft);
    form->addRow("Find What:", m_find);
    form->addRow("Change To:", m_change);
    auto* checks = new QHBoxLayout;
    auto* c1 = new QVBoxLayout;
    auto* c2 = new QVBoxLayout;
    c1->addWidget(m_all);
    c1->addWidget(m_forward);
    c1->addWidget(m_case);
    c2->addWidget(m_word);
    c2->addWidget(m_accents);
    c2->addStretch();
    checks->addLayout(c1);
    checks->addLayout(c2);
    auto* left = new QVBoxLayout;
    left->addLayout(form);
    left->addLayout(checks);
    left->addWidget(m_status);
    left->addStretch();
    auto* right = new QVBoxLayout;
    auto button = [&](const QString& text) {
        auto* b = new QPushButton(text, this);
        b->setAutoDefault(false);
        right->addWidget(b);
        return b;
    };
    auto* done = button("Done");
    m_next = button("Find Next");
    m_changeBtn = button("Change");
    m_changeAll = button("Change All");
    m_changeFind = button("Change/Find");
    m_next->setDefault(true);
    right->addStretch();
    auto* lay = new QHBoxLayout(this);
    lay->addLayout(left, 1);
    lay->addLayout(right);
    resize(520, sizeHint().height());

    connect(done, &QPushButton::clicked, this, &QDialog::accept);
    connect(m_next, &QPushButton::clicked, this, [this] { findNext(); });
    connect(m_changeBtn, &QPushButton::clicked, this, &FindReplaceDialog::change);
    connect(m_changeFind, &QPushButton::clicked, this, [this] {
        change();
        findNext();
    });
    connect(m_changeAll, &QPushButton::clicked, this, &FindReplaceDialog::changeEverywhere);
    connect(m_find, &QLineEdit::textChanged, this, [this] {
        m_start = -1;
        m_status->clear();
        syncButtons();
    });
    connect(this, &QDialog::finished, this, [this] {
        QSettings s;
        s.setValue("findText/all", m_all->isChecked());
        s.setValue("findText/case", m_case->isChecked());
        s.setValue("findText/word", m_word->isChecked());
        s.setValue("findText/accents", m_accents->isChecked());
        m_search.finishTyping();
    });
    syncButtons();
}

TextSearch::Options FindReplaceDialog::options() const
{
    return {m_case->isChecked(), m_word->isChecked(), m_accents->isChecked()};
}

void FindReplaceDialog::syncButtons()
{
    const bool any = !m_find->text().isEmpty();
    m_next->setEnabled(any);
    m_changeAll->setEnabled(any);
    m_changeBtn->setEnabled(any && m_start >= 0);
    m_changeFind->setEnabled(any && m_start >= 0);
}

bool FindReplaceDialog::findNext()
{
    const QString what = m_find->text();
    const QVector<quint64> layers = m_search.layers(m_all->isChecked());
    if (what.isEmpty())
        return false;
    if (layers.isEmpty()) {
        m_status->setText(m_all->isChecked() ? "This document has no type layers to search." : "Select a type layer first.");
        return false;
    }
    const bool forward = m_forward->isChecked();
    const int n = int(layers.size());
    // Start after the match shown now, else where the cursor is, else at the active layer.
    int at = int(layers.indexOf(m_layer));
    int from = 0;
    if (at >= 0 && m_start >= 0) {
        from = forward ? m_start + std::max(1, m_length) : m_start;
    } else {
        Layer* active = m_search.document()->activeLayer();
        at = std::max(0, int(layers.indexOf(active ? active->id() : 0)));
        from = m_search.cursor(layers[at]);
        if (!forward && from == 0)
            from = int(m_search.data(layers[at]).text.size()) + 1;
    }
    // Once around every layer, ending with the rest of the first one.
    for (int step = 0; step <= n; ++step) {
        const quint64 id = layers[((at + (forward ? step : -step)) % n + n) % n];
        const QString text = m_search.data(id).text;
        const int begin = step == 0 ? from : forward ? 0 : int(text.size()) + 1;
        const int pos = TextSearch::find(text, what, begin, forward, options());
        if (pos >= 0) {
            m_layer = id;
            m_start = pos;
            m_length = int(what.size());
            m_search.select(id, pos, m_length);
            m_status->clear();
            syncButtons();
            return true;
        }
    }
    m_start = -1;
    m_status->setText("\"" + what + "\" was not found.");
    syncButtons();
    return false;
}

void FindReplaceDialog::change()
{
    if (m_start < 0 || !m_search.document() || !m_search.document()->findLayer(m_layer))
        return;
    if (TextSearch::find(m_search.data(m_layer).text.mid(m_start, m_length), m_find->text(), 0, true,
                         {m_case->isChecked(), false, m_accents->isChecked()}) != 0)
        return; // the text was edited meanwhile
    m_search.replace(m_layer, m_start, m_length, m_change->text());
    m_length = int(m_change->text().size());
    if (!m_forward->isChecked())
        m_length = 0;
    m_changeBtn->setEnabled(false);
    m_changeFind->setEnabled(false);
}

int FindReplaceDialog::changeAll(Document* doc, const QVector<quint64>& layers, const QString& what, const QString& with,
                                 const TextSearch::Options& o)
{
    int count = 0;
    for (quint64 id : layers) {
        Layer* l = doc->findLayer(id);
        if (!l || !l->text)
            continue;
        TextData d = TextTool::currentData(l);
        const QString autoName = d.layerName();
        int here = 0;
        for (int pos = TextSearch::find(d.text, what, 0, true, o); pos >= 0;
             pos = TextSearch::find(d.text, what, pos + int(with.size()), true, o)) {
            d.replace(pos, int(what.size()), with);
            ++here;
        }
        if (!here)
            continue;
        d.normalize();
        TextTool::renderInto(doc, l, d);
        if (l->name == autoName)
            l->name = d.layerName();
        l->text = std::make_shared<TextData>(d);
        count += here;
    }
    if (count)
        doc->commit("Find and Replace Text");
    return count;
}

void FindReplaceDialog::changeEverywhere()
{
    m_search.finishTyping();
    Document* d = m_search.document();
    const int n = d ? changeAll(d, m_search.layers(m_all->isChecked()), m_find->text(), m_change->text(), options()) : 0;
    m_start = -1;
    m_status->setText(n ? QString("%1 replacement%2 made.").arg(n).arg(n == 1 ? "" : "s")
                        : "\"" + m_find->text() + "\" was not found.");
    syncButtons();
}

// ------------------------------------------------------------------ Check Spelling

SpellDialog::SpellDialog(const TextSearch& search, QWidget* parent) : QDialog(parent), m_search(search)
{
    setWindowTitle("Check Spelling");
    m_word = new QLabel(this);
    m_word->setTextFormat(Qt::PlainText);
    m_word->setStyleSheet("font-weight: bold;");
    m_changeTo = new QLineEdit(this);
    m_list = new QListWidget(this);
    m_language = new QComboBox(this);
    for (const QString& code : Spell::languages())
        m_language->addItem(Spell::languageName(code), code);
    m_all = new QCheckBox("Check All Layers", this);
    m_all->setChecked(QSettings().value("spell/allLayers", true).toBool());
    m_status = new QLabel(this);
    m_status->setStyleSheet("color: #a8a8a8;");
    m_status->setWordWrap(true);

    auto* left = new QVBoxLayout;
    left->addWidget(new QLabel("Not in Dictionary:", this));
    left->addWidget(m_word);
    left->addWidget(new QLabel("Change To:", this));
    left->addWidget(m_changeTo);
    left->addWidget(new QLabel("Suggestions:", this));
    left->addWidget(m_list, 1);
    auto* lang = new QHBoxLayout;
    lang->addWidget(new QLabel("Language:", this));
    lang->addWidget(m_language, 1);
    left->addLayout(lang);
    left->addWidget(m_all);
    left->addWidget(m_status);
    auto* right = new QVBoxLayout;
    auto button = [&](const QString& text, const std::function<void()>& fn, bool needsWord) {
        auto* b = new QPushButton(text, this);
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, fn);
        right->addWidget(b);
        if (needsWord)
            m_buttons << b;
        return b;
    };
    auto current = [this] { return m_word->text(); };
    button("Done", [this] { accept(); }, false);
    button("Ignore", [this] { next(m_start + m_length); }, true);
    button("Ignore All", [this, current] {
        Spell::ignore(current());
        next(m_start + m_length);
    }, true);
    button("Change", [this] { applyChange(false); }, true)->setDefault(true);
    button("Change All", [this] { applyChange(true); }, true);
    button("Add", [this, current] {
        Spell::learn(current());
        next(m_start + m_length);
    }, true)->setToolTip("Add the word to the dictionary, so it's never marked again");
    right->addStretch();
    auto* lay = new QHBoxLayout(this);
    lay->addLayout(left, 1);
    lay->addLayout(right);
    resize(460, 380);

    connect(m_list, &QListWidget::currentTextChanged, this, [this](const QString& t) {
        if (!t.isEmpty())
            m_changeTo->setText(t);
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this] { applyChange(false); });
    connect(m_language, qOverload<int>(&QComboBox::activated), this, [this] {
        Spell::setDefaultLanguage(m_language->currentData().toString());
        restart();
    });
    connect(m_all, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("spell/allLayers", on);
        restart();
    });
    connect(this, &QDialog::finished, this, [this] { m_search.finishTyping(); });
}

void SpellDialog::start()
{
    // The text's own language, when it has one.
    QString lang = Spell::defaultLanguage();
    if (Document* d = m_search.document(); d && d->activeLayer() && d->activeLayer()->text && !d->activeLayer()->text->language.isEmpty())
        lang = d->activeLayer()->text->language;
    m_language->setCurrentIndex(std::max(0, m_language->findData(lang)));
    restart();
}

void SpellDialog::restart()
{
    m_layers = m_search.layers(m_all->isChecked());
    m_at = 0;
    m_changed = 0;
    m_status->clear();
    next(0);
}

void SpellDialog::next(int from)
{
    const QString lang = m_language->currentData().toString();
    for (; m_at < int(m_layers.size()); ++m_at, from = 0) {
        const QString text = m_search.data(m_layers[m_at]).text;
        const Spell::Word w = Spell::findMistake(text, from, lang);
        if (w.length == 0)
            continue;
        m_start = w.start;
        m_length = w.length;
        const QString word = text.mid(w.start, w.length);
        m_word->setText(word);
        m_search.select(m_layers[m_at], w.start, w.length);
        const QStringList s = Spell::suggest(word, lang);
        m_list->clear();
        m_list->addItems(s);
        m_changeTo->setText(s.isEmpty() ? word : s.first());
        if (!s.isEmpty())
            m_list->setCurrentRow(0);
        m_status->setText(s.isEmpty() ? "No suggestions." : QString());
        for (QPushButton* b : m_buttons)
            b->setEnabled(true);
        return;
    }
    m_word->setText(QString());
    m_changeTo->clear();
    m_list->clear();
    for (QPushButton* b : m_buttons)
        b->setEnabled(false);
    m_status->setText(m_layers.isEmpty() ? QString(m_all->isChecked() ? "This document has no type layers to check."
                                                                      : "Select a type layer first.")
                                         : QString("Spell check complete.") + (m_changed ? QString(" %1 changed.").arg(m_changed) : QString()));
}

void SpellDialog::applyChange(bool all)
{
    if (m_at >= int(m_layers.size()) || m_length == 0)
        return;
    const QString word = m_word->text(), with = m_changeTo->text();
    if (m_search.data(m_layers[m_at]).text.mid(m_start, m_length) != word) {
        next(0); // the text was edited meanwhile
        return;
    }
    if (with.isEmpty() || with == word) {
        next(m_start + m_length);
        return;
    }
    if (!all) {
        m_search.replace(m_layers[m_at], m_start, m_length, with);
        ++m_changed;
        next(m_start + int(with.size()));
        return;
    }
    m_search.finishTyping();
    m_changed += FindReplaceDialog::changeAll(m_search.document(), m_layers, word, with, {true, true, false});
    next(m_start + int(with.size()));
}
