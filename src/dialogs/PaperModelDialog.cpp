#include "dialogs/PaperModelDialog.h"

#include "CraftPattern.h"
#include "SafeFile.h"
#include "dialogs/Background.h"
#include "dialogs/MaskCanvas.h"

#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QToolButton>

#include <algorithm>
#include <cmath>
#include <utility>

using namespace PaperModel;

PaperModelDialog::PaperModelDialog(const SourcePtr& model, const QString& title, const QString& folder, QWidget* parent)
    : PreviewDialog("Paper Model", "paperModel", parent), m_model(model), m_title(title), m_folder(folder)
{
    choice("show", "Show", {"The pages", "The parts on the model", "The finished model"});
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
    m_hint = note({});
    m_handRow = section();
    button("Undo Last Change", "Takes back the last cut or join made by clicking", [this] {
        if (m_before.empty())
            return;
        m_hand = m_before.back();
        m_before.pop_back();
        again(0);
    });
    button("Back to Automatic Parts", "Forgets every cut and join made by clicking", [this] {
        m_hand = {};
        m_before.clear();
        again(0);
    });
    end();

    heading("Model");
    slider("size", "Longest Side", 40, 1000, 200, " mm", "Of the finished model. 25 mm are about 1 inch");
    slider("faces", "Most Faces", 12, 2000, 200, {}, "Fewer = quicker to build. More = closer to the 3D model");
    choice("part", "Parts", {"Few and large", "Medium", "Small and simple"}, 1, "Large parts need less glue, small ones are easier to fold");
    slider("small", "Leave Out Below", 0, 50, 8, " mm", "Loose pieces of the model smaller than this are too fiddly to build");
    check("hidden", "Leave out what is hidden inside", true);

    heading("Glue and Lines");
    check("tabs", "Glue tabs", true, "Off: the edges meet, and you tape them from behind");
    m_tab = section();
    slider("tab", "Tab Width", 3, 15, 6, " mm");
    end();
    choice("numbers", "Edge Numbers", {"On the parts, small", "Beside the parts", "None"}, 0,
           "Edges with the same number belong together. Beside the parts they are cut away, so write them on the back first");
    check("folds", "Fold lines", true);

    heading("Paper");
    QStringList names;
    for (const Craft::PaperSize& p : Craft::papers())
        names << p.name;
    choice("paper", "Paper", names, Craft::usualPaper());
    choice("lying", "Direction", {"Upright", "Lying"});
    slider("margin", "Margin", 5, 30, 10, " mm", "Most printers can't print the outer 4 to 6 mm");
    check("guide", "Add a page that shows how it goes together", true);
    m_state = note({});
    m_state->setTextInteractionFlags(Qt::TextSelectableByMouse);

    button(QString::fromUtf8("Save as PDF…"), "All pages in one file, in their real size. This window stays open", [this] {
        const QString path = QFileDialog::getSaveFileName(this, "Save as PDF", QDir(m_folder).filePath(m_title + " paper model.pdf"), "PDF (*.pdf)");
        if (!path.isEmpty())
            savePdf(path);
    });
    button(QString::fromUtf8("Save for a Cutting Machine…"), "Cut lines and fold lines of every page, without the paint: for colored card stock", [this] {
        const QString path = QFileDialog::getSaveFileName(this, "Save for a Cutting Machine", QDir(m_folder).filePath(m_title + ".svg"), "SVG (*.svg);;DXF (*.dxf)");
        if (path.isEmpty())
            return;
        QString why;
        const QStringList made = saveCuts(path, &why);
        if (!why.isEmpty())
            QMessageBox::warning(this, "Save for a Cutting Machine", why);
        else if (!made.isEmpty())
            m_state->setText(made.size() == 1 ? "Saved " + made[0] : QString("Saved %1 files, one for each page: %2 to %3").arg(made.size()).arg(made.first(), made.last()));
    });
    button(QString::fromUtf8("Print…"), "Puts the pages into a document and opens the print window", [this] {
        m_print = true;
        accept();
    });

    set("page", 0);
    auto fit = [this] { m_tab->setVisible(on("tabs")); };
    fit();
    changed = [this, fit](const QString& key) {
        fit();
        m_notice.clear();
        if (key.isEmpty()) { // Reset
            m_hand = {};
            m_before.clear();
        }
        m_edge = -1;
    };

    connect(canvas(), &MaskCanvas::pressed, this, [this](QPointF at) {
        m_pressed = m_moved = canvas()->toWidget(at);
        m_drag = false;
    });
    connect(canvas(), &MaskCanvas::dragged, this, [this](QPointF at) {
        const QPointF now = canvas()->toWidget(at), by = now - m_moved;
        if (!m_drag && std::hypot(now.x() - m_pressed.x(), now.y() - m_pressed.y()) < 5)
            return;
        m_drag = true;
        m_moved = now;
        if (pagesShown()) {
            canvas()->pan(by);
            return;
        }
        m_yaw -= by.x() * 0.4;
        m_pitch = std::clamp(m_pitch + by.y() * 0.4, -89., 89.);
        again(0);
    });
    connect(canvas(), &MaskCanvas::released, this, [this](QPointF at) {
        if (!m_drag && pagesShown())
            change(onPaper(at));
        if (std::exchange(m_drag, false) && !pagesShown())
            again(0);
    });
    connect(canvas(), &MaskCanvas::hovered, this, [this](QPointF at) {
        const PlanPtr p = plan();
        const int edge = p && pagesShown() ? p->edgeAt(int(num("page")), onPaper(at), 6 * p->paper.width() / std::max(1., canvas()->picture().width() * canvas()->zoom())) : -1;
        if (edge != m_edge) {
            m_edge = edge;
            canvas()->update();
        }
    });
    connect(canvas(), &MaskCanvas::left, this, [this] {
        m_edge = -1;
        canvas()->update();
    });
    // The edge under the pointer lights up, and so does the one it belongs to.
    canvas()->setPainter([this](QPainter& g) {
        const PlanPtr p = plan();
        if (m_edge < 0 || !p || !pagesShown())
            return;
        const double k = canvas()->picture().width() / p->paper.width();
        g.setRenderHint(QPainter::Antialiasing);
        g.setPen(QPen(p->isOpen(m_edge) ? QColor(140, 140, 140) : p->isFold(m_edge) ? QColor(230, 60, 40) : QColor(20, 140, 230), 3.5, Qt::SolidLine, Qt::RoundCap));
        for (const QLineF& l : p->edgeOn(int(num("page")), m_edge))
            g.drawLine(canvas()->toWidget(l.p1() * k), canvas()->toWidget(l.p2() * k));
    });

    connect(this, &PreviewDialog::aboutToRender, this, [this] {
        render = [last = m_last, model = m_model, settings = recipe(values()), yaw = m_yaw, pitch = m_pitch, turning = m_drag](const QJsonObject& v) {
            PlanPtr p;
            {
                const std::lock_guard<std::mutex> hold(last->lock);
                if (last->plan && last->settings == settings)
                    p = last->plan;
            }
            if (!p) {
                p = make(model, settings);
                const std::lock_guard<std::mutex> hold(last->lock);
                last->settings = settings;
                last->plan = p;
            }
            if (!p)
                return QImage();
            const QSize size(1300, 1000);
            if (const int show = v.value("show").toInt(); show == 1)
                return p->picture(Plan::Parts, yaw, pitch, size);
            else if (show == 2) // (coarse while it is turned)
                return turning ? p->picture(Plan::Finished, yaw, pitch, size / 2).scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : p->picture(Plan::Finished, yaw, pitch, size);
            return p->render(std::clamp(v.value("page").toInt(), 0, p->pages - 1), 1700 * 25.4 / std::max(p->paper.width(), p->paper.height()));
        };
    });
    rendered = [this](const QImage& img) {
        if (!img.isNull())
            showPicture(img);
        describe();
    };
    finish("Open as Document");
}

QJsonObject PaperModelDialog::recipe(const QJsonObject& values) const
{
    QJsonObject r = values;
    r.remove("show");
    r.remove("page");
    r["partFaces"] = QList<int>{0, 14, 6}.value(r.take("part").toInt());
    r["title"] = m_title;
    for (auto it = m_hand.begin(); it != m_hand.end(); ++it)
        r[it.key()] = it.value();
    return r;
}

PlanPtr PaperModelDialog::plan() const
{
    const std::lock_guard<std::mutex> hold(m_last->lock);
    return m_last->plan;
}

QPointF PaperModelDialog::onPaper(const QPointF& at) const
{
    const PlanPtr p = plan();
    return p ? at * (p->paper.width() / std::max(1, canvas()->picture().width())) : QPointF();
}

void PaperModelDialog::change(const QPointF& at)
{
    const PlanPtr p = plan();
    if (!p)
        return;
    const int edge = p->edgeAt(int(num("page")), at, 6 * p->paper.width() / std::max(1., canvas()->picture().width() * canvas()->zoom()));
    if (edge < 0 || p->isOpen(edge))
        return;
    m_tried = true;
    m_notice.clear();
    m_before.push_back(m_hand);
    m_hand = p->changed(edge);
    m_edge = -1;
    again(0);
}

void PaperModelDialog::showPage(int page)
{
    const PlanPtr p = plan();
    m_edge = -1;
    set("page", std::clamp(page, 0, p ? p->pages - 1 : 0));
    set("show", 0);
    again(0);
}

void PaperModelDialog::describe()
{
    const PlanPtr p = plan();
    okButton()->setEnabled(p != nullptr);
    m_pager->setVisible(p && pagesShown());
    m_handRow->setVisible(changedByHand());
    if (!p) {
        m_state->setText("There is nothing in this model to make parts from.");
        m_hint->clear();
        return;
    }
    // A click that doesn't work is taken back right away.
    if (std::exchange(m_tried, false) && p->refused > m_refused && !m_before.empty()) {
        m_hand = m_before.back();
        m_before.pop_back();
        m_notice = "These two can't be joined there: they would lie over each other, or be too large for the paper.";
        again(0);
        return;
    }
    m_refused = p->refused;
    if (changedByHand() && quint64(m_hand.value("shape").toDouble()) != p->shape) {
        // Other faces: what was cut by hand is no longer there.
        m_hand = {};
        m_before.clear();
        m_handRow->hide();
    }
    if (num("page") >= p->pages)
        set("page", p->pages - 1);
    const int page = int(num("page"));
    m_pageLabel->setText(QString("Page %1 of %2").arg(page + 1).arg(p->pages));
    if (!pagesShown())
        m_hint->setText("Drag the picture to turn the model.");
    else if (p->isGuide(page))
        m_hint->setText("This page shows where every part goes.");
    else
        m_hint->setText(!m_notice.isEmpty() ? m_notice : "Click a fold line to cut the part there, or a cut edge to join the two parts. Drag to move the page, the wheel zooms.");
    const QLocale l;
    const bool inch = Craft::inches();
    auto measure = [&](double mm) { return l.toString(mm / (inch ? 25.4 : 10), 'f', 1); };
    QString t = QString::fromUtf8("<b>%1 parts</b> on %2, %3 faces, %4 edges to %5. Finished: %6 × %7 × %8 %9.")
                    .arg(l.toString(p->parts), p->sheets() == 1 ? QString("1 page") : QString("%1 pages").arg(p->sheets()), l.toString(p->faces), l.toString(p->glued), on("tabs") ? "glue" : "tape")
                    .arg(measure(p->size[0]), measure(p->size[1]), measure(p->size[2]), inch ? "in" : "cm");
    if (p->reduced)
        t += QString(" The 3D model has %1 faces and was made simpler. Raise Most Faces to get closer to it.").arg(l.toString(p->modelFaces));
    if (p->reduced && p->pieces > 8)
        t += QString(" It consists of %1 loose pieces. Such a model needs more faces to look right.").arg(l.toString(p->pieces));
    if (p->inside)
        t += p->inside == 1 ? " One hidden piece was left out." : QString(" %1 hidden pieces were left out.").arg(p->inside);
    if (p->tooSmall)
        t += p->tooSmall == 1 ? " One tiny piece was left out." : QString(" %1 tiny pieces were left out.").arg(p->tooSmall);
    if (p->parts > 80)
        t += " That is a lot of work: fewer faces or a smaller model make it easier.";
    m_state->setText(t);
}

bool PaperModelDialog::savePdf(const QString& path)
{
    waitForTest(); // (what was changed last belongs into the file)
    const PlanPtr p = plan();
    if (!p)
        return false;
    struct Out {
        bool ok = false;
        QString why;
    };
    const auto out = std::make_shared<Out>();
    if (!Background::run(this, QString::fromUtf8("Saving the pages…"), [p, path, out](const std::shared_ptr<Background::Progress>& g) {
            out->ok = p->writePdf(path, &out->why, [g](int v) {
                g->value = v;
                return !g->stop;
            });
        }))
        return false;
    if (!out->ok) {
        QMessageBox::warning(this, "Save as PDF", out->why.isEmpty() ? QString("The PDF could not be saved.") : out->why);
        return false;
    }
    m_folder = QFileInfo(path).absolutePath();
    m_state->setText("Saved " + QFileInfo(path).fileName());
    return true;
}

QStringList PaperModelDialog::saveCuts(const QString& path, QString* why)
{
    waitForTest();
    const PlanPtr p = plan();
    QStringList made;
    if (!p)
        return made;
    const QFileInfo f(path);
    const QString ending = f.suffix().toLower() == "dxf" ? "dxf" : "svg", stem = f.suffix().toLower() == ending ? f.completeBaseName() : f.fileName();
    QStringList files;
    for (int i = 0; i < p->sheets(); ++i)
        files << f.absoluteDir().filePath(p->sheets() == 1 ? stem + "." + ending : QString("%1-%2.%3").arg(stem).arg(i + 1).arg(ending));
    // (The file window only asked about the name that was typed.)
    QStringList there;
    for (const QString& file : files)
        if (QFileInfo(file) != f && QFileInfo::exists(file))
            there << QFileInfo(file).fileName();
    if (!there.isEmpty()
        && QMessageBox::question(this, "Save for a Cutting Machine", QString("%1 already in this folder. Replace?").arg(there.size() == 1 ? there[0] + " is" : QString("%1 files with these names are").arg(there.size())))
               != QMessageBox::Yes)
        return made;
    for (int i = 0; i < files.size(); ++i) {
        if (!SafeFile::write(files[i], p->cutFile(i, ending), why))
            return made;
        made << QFileInfo(files[i]).fileName();
    }
    m_folder = f.absolutePath();
    return made;
}
