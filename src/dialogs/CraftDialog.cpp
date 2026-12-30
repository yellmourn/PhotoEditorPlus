#include "dialogs/CraftDialog.h"

#include "dialogs/MaskCanvas.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QToolButton>

CraftDialog::CraftDialog(const QImage& picture, const QString& title, const QString& folder, QWidget* parent)
    : PreviewDialog("Craft Pattern", "craftPattern", parent), m_picture(picture), m_title(title), m_folder(folder)
{
    choice("kind", "Make a", {"Paint by Number", "Coloring Page", "Cross-Stitch Chart"});

    m_paint = section();
    slider("colors", "Colors", 4, 48, 20, {}, "How many paints you need");
    slider("smallest", "Smallest Area", 2, 20, 5, " mm", "Smaller ones join their neighbors. Higher = easier to paint, fewer details");
    slider("smooth", "Smoothness", 0, 100, 40, " %", "Evens out texture and rounds off the shapes");
    slider("gray", "Line Darkness", 15, 100, 55, " %", "Lighter lines and numbers are easier to cover with paint");
    choice("key", "List of Colors", {"Below the picture", "On its own page", "None"});
    end();

    m_color = section();
    choice("style", "Drawn as", {"Lines, like a drawing", "Simple shapes"}, 0, "Simple shapes are easier for small children");
    slider("detail", "Detail", 0, 100, 50, " %");
    slider("thick", "Line Thickness", 2, 25, 6, {}, "In tenths of a millimeter");
    end();

    m_stitch = section();
    slider("stitches", "Stitches Across", 20, 300, 100, {}, "More = finer, larger and more work");
    slider("threads", "Thread Colors", 2, Craft::kMostThreads, 25, {}, "The colors are chosen from the real DMC thread numbers");
    QStringList fabrics;
    for (const Craft::Fabric& f : Craft::fabrics())
        fabrics << f.name;
    choice("fabric", "Fabric", fabrics, 1, "Stitches per inch. Decides how large the finished work is");
    choice("tidy", "Single Stitches", {"Keep all", "Fewer", "As few as possible"}, 1, "Lone stitches of a color are slow to sew. They take a color from next to them");
    choice("look", "Chart Shows", {"Colors and symbols", "Symbols only", "Colors only"}, 0, "Symbols only saves ink and works on a black and white printer");
    choice("squares", "Square Size", {"Small (2 mm)", "Usual (3 mm)", "Large (4 mm)", "Very large (5 mm)"}, 1, "Of one stitch on the printed chart. Larger = easier to read, more pages");
    end();

    heading("Paper");
    QStringList names;
    for (const Craft::PaperSize& p : Craft::papers())
        names << p.name;
    choice("paper", "Paper", names, Craft::usualPaper());
    choice("lying", "Direction", {"Like the picture", "Upright", "Lying"});
    slider("margin", "Margin", 5, 30, 10, " mm", "Most printers can't print the outer 4 to 6 mm");

    heading("Preview");
    m_view = section();
    choice("show", "Show", {"The pages", "The finished work"});
    end();
    m_pager = new QWidget(this);
    auto* row = new QHBoxLayout(m_pager);
    row->setContentsMargins(0, 0, 0, 0);
    auto arrow = [&](const QString& text, const QString& tip, int step) {
        auto* b = new QToolButton(m_pager);
        b->setText(text);
        b->setToolTip(tip);
        connect(b, &QToolButton::clicked, this, [this, step] { showPage(int(num("page")) + step); });
        return b;
    };
    m_pageLabel = new QLabel(m_pager);
    m_pageLabel->setAlignment(Qt::AlignCenter);
    row->addWidget(arrow("<", "Previous page", -1));
    row->addWidget(m_pageLabel, 1);
    row->addWidget(arrow(">", "Next page", 1));
    widget(m_pager);
    m_state = note({});
    note("Tip: select something first, for example with Select > Subject, and only that gets into the pattern.");
    button("Save as PDF…", "All pages in one file, sharp at every size. This window stays open", [this] {
        const QString path = QFileDialog::getSaveFileName(this, "Save as PDF", QDir(m_folder).filePath((m_title.isEmpty() ? QString() : m_title + " ") + kindName().toLower() + ".pdf"), "PDF (*.pdf)");
        if (!path.isEmpty())
            savePdf(path);
    });
    button("Print…", "Puts the pages into a document and opens the print window", [this] {
        m_print = true;
        accept();
    });

    set("page", 0);
    showSections();
    changed = [this](const QString& key) {
        showSections();
        if (key == "kind")
            set("page", 0);
    };
    render = [last = m_last, picture, title](const QJsonObject& v) {
        const Craft::PatternPtr p = patternFor(last, picture, recipe(v, title));
        if (!p)
            return QImage();
        if (v.value("show").toInt() == 1)
            if (const QImage img = p->finished(1600); !img.isNull())
                return img;
        return p->render(std::clamp(v.value("page").toInt(), 0, p->pages - 1), 1700 * 25.4 / std::max(p->paper.width(), p->paper.height()));
    };
    rendered = [this](const QImage& img) {
        if (!img.isNull())
            showPicture(img);
        describe();
    };
    finish("Make Pattern");
}

QString CraftDialog::kindName() const { return QStringList{"Paint by Number", "Coloring Page", "Cross-Stitch"}.value(int(num("kind"))); }

void CraftDialog::showSections()
{
    const int kind = int(num("kind"));
    m_paint->setVisible(kind == Craft::PaintByNumber);
    m_color->setVisible(kind == Craft::ColoringPage);
    m_stitch->setVisible(kind == Craft::CrossStitch);
    m_view->setVisible(kind != Craft::ColoringPage);
}

QJsonObject CraftDialog::recipe(const QJsonObject& values, const QString& title)
{
    QJsonObject r = values;
    r.remove("show");
    r.remove("page");
    r["square"] = 20 + 10 * r.take("squares").toInt();
    r["title"] = title;
    return r;
}

Craft::PatternPtr CraftDialog::patternFor(const std::shared_ptr<Last>& last, const QImage& picture, const QJsonObject& recipe)
{
    {
        const std::lock_guard<std::mutex> hold(last->lock);
        if (last->pattern && last->settings == recipe)
            return last->pattern;
    }
    const Craft::PatternPtr p = Craft::make(picture, recipe, true);
    const std::lock_guard<std::mutex> hold(last->lock);
    last->settings = recipe;
    last->pattern = p;
    return p;
}

Craft::PatternPtr CraftDialog::pattern(bool quick) const
{
    const QJsonObject r = recipe(values(), m_title);
    // Only drawn lines are made of dots; everything else is the same either way.
    const bool dots = num("kind") == Craft::ColoringPage && num("style") == 0;
    return quick || !dots ? patternFor(m_last, m_picture, r) : Craft::make(m_picture, r);
}

void CraftDialog::showPage(int page)
{
    Craft::PatternPtr p;
    {
        const std::lock_guard<std::mutex> hold(m_last->lock);
        p = m_last->pattern;
    }
    set("page", std::clamp(page, 0, p ? p->pages - 1 : 0));
    set("show", 0);
    again(0);
}

void CraftDialog::describe()
{
    Craft::PatternPtr p;
    {
        const std::lock_guard<std::mutex> hold(m_last->lock);
        p = m_last->pattern;
    }
    okButton()->setEnabled(p != nullptr);
    m_pager->setVisible(p && p->pages > 1);
    if (!p) {
        m_state->setText("There is nothing in this picture to make a pattern from.");
        return;
    }
    if (num("page") >= p->pages)
        set("page", p->pages - 1);
    m_pageLabel->setText(QString("Page %1 of %2").arg(int(num("page")) + 1).arg(p->pages));
    const QLocale l;
    QString t;
    switch (int(num("kind"))) {
    case Craft::PaintByNumber:
        t = QString("%1 areas to paint in %2 colors.").arg(l.toString(p->areas)).arg(p->inks.size());
        break;
    case Craft::CrossStitch: {
        int n = 0;
        for (const Craft::Ink& i : p->inks)
            n += i.stitches;
        const double k = Craft::inches() ? 25.4 : 10;
        t = QString("%1 stitches in %2 colors, about %3 skeins of thread. Finished: %4 x %5 %6.")
                .arg(l.toString(n)).arg(p->inks.size()).arg(p->skeins).arg(l.toString(p->finishedMm.width() / k, 'f', 1), l.toString(p->finishedMm.height() / k, 'f', 1), Craft::inches() ? "in" : "cm");
        break;
    }
    default:
        t = num("style") == 0 ? QString() : QString("%1 areas to color.").arg(l.toString(p->areas));
    }
    m_state->setText(t);
    m_state->setVisible(!t.isEmpty());
}

bool CraftDialog::savePdf(const QString& path)
{
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString why;
    const Craft::PatternPtr p = pattern();
    const bool ok = p && p->writePdf(path, &why);
    QApplication::restoreOverrideCursor();
    if (!ok)
        QMessageBox::warning(this, "Save as PDF", why.isEmpty() ? QString("The PDF could not be saved.") : why);
    else {
        m_folder = QFileInfo(path).absolutePath();
        m_state->setText("Saved " + QFileInfo(path).fileName());
        m_state->show();
    }
    return ok;
}
