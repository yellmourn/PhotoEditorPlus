#include "dialogs/GmicDialog.h"

#include "looks/Icons.h"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QSlider>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>

namespace {
constexpr int kSteps = 1000;

QString number(double v) { return QString::number(v, 'g', 7); }

// Notes are written for G'MIC's own window: colors and sizes in them don't fit ours.
QString noteHtml(QString s)
{
    static const QRegularExpression span("</?(span|font|small|big|center)\\b[^>]*>", QRegularExpression::CaseInsensitiveOption);
    s.remove(span);
    return s.replace("\n", "<br>").trimmed();
}
} // namespace

// ------------------------------------------------------------------ settings

GmicSettings::GmicSettings(const Gmic::Filter& f, const QStringList& start, QWidget* parent)
    : QWidget(parent)
    , m_params(Gmic::params(f))
{
    m_values = Gmic::defaults(m_params);
    if (start.size() == m_values.size())
        for (int i = 0; i < start.size(); ++i)
            if (!start[i].isNull())
                m_values[i] = start[i];
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(8, 6, 8, 6);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(5);
    grid->setColumnStretch(1, 1);
    m_widgets.resize(m_params.size());
    m_sync.resize(m_params.size());
    int next = 0;
    for (size_t i = 0; i < m_params.size(); ++i) {
        // Buttons are pressed for one run only.
        if (m_params[i].type == Gmic::Param::Button)
            m_values[next] = "0";
        m_index.push_back(m_params[i].hasValue() ? next++ : -1);
        build(i, grid, int(i));
    }
    if (m_params.empty())
        grid->addWidget(new QLabel("This filter has no settings.", this), 0, 0, 1, 3);
    grid->setRowStretch(int(m_params.size()) + 1, 1);
    setVisibility({});
}

void GmicSettings::setValue(int index, const QString& v, bool redraw)
{
    if (index < 0 || index >= m_values.size() || m_values[index] == v)
        return;
    m_values[index] = v;
    for (size_t i = 0; i < m_params.size(); ++i)
        if (m_index[i] == index && m_sync[i])
            m_sync[i]();
    if (redraw)
        emit changed();
}

void GmicSettings::setValues(const QStringList& v)
{
    if (v.size() != m_values.size())
        return;
    for (size_t i = 0; i < m_params.size(); ++i) {
        const int n = m_index[i];
        if (n < 0 || v[n].isNull() || v[n] == m_values[n])
            continue;
        m_values[n] = v[n];
        if (m_sync[i])
            m_sync[i]();
    }
}

void GmicSettings::setVisibility(const QList<int>& given)
{
    const bool has = given.size() == m_values.size();
    std::vector<int> state(m_params.size(), -1);
    for (size_t i = 0; i < m_params.size(); ++i)
        if (m_index[i] >= 0)
            state[i] = has && given[m_index[i]] >= 0 ? given[m_index[i]] : m_params[i].visible;
    // Notes and lines between the settings can follow the setting before or after them.
    for (size_t i = 0; i < m_params.size(); ++i) {
        if (m_index[i] < 0 || !m_params[i].spread)
            continue;
        const int step = m_params[i].spread == 1 ? -1 : 1;
        for (qsizetype k = qsizetype(i) + step; k >= 0 && k < qsizetype(m_params.size()) && m_index[size_t(k)] < 0; k += step)
            state[size_t(k)] = state[i];
    }
    for (size_t i = 0; i < m_params.size(); ++i)
        for (QWidget* w : m_widgets[i]) {
            w->setVisible(state[i] != 0);
            w->setEnabled(state[i] != 1);
        }
}

void GmicSettings::build(size_t i, QGridLayout* grid, int row)
{
    using Param = Gmic::Param;
    const Param& p = m_params[i];
    const int index = m_index[i];
    auto& mine = m_widgets[i];
    const bool redraw = p.redraws;
    const auto label = [&] {
        auto* l = new QLabel(p.name + ":", this);
        l->setWordWrap(true);
        l->setMaximumWidth(140);
        l->setMinimumWidth(90);
        grid->addWidget(l, row, 0);
        mine << l;
    };
    const auto value = [this, index] { return m_values[index]; };
    const auto set = [this, index, redraw](const QString& v) {
        if (m_values[index] == v)
            return;
        m_values[index] = v;
        if (redraw)
            emit changed();
    };
    switch (p.type) {
    case Param::Int:
    case Param::Float: {
        label();
        const bool whole = p.type == Param::Int;
        const double min = p.min, max = p.max;
        auto* slider = new QSlider(Qt::Horizontal, this);
        const int steps = whole && max - min < kSteps ? std::max(1, int(max - min)) : kSteps;
        slider->setRange(0, steps);
        auto* spin = new QDoubleSpinBox(this);
        const double span = max - min;
        spin->setDecimals(whole ? 0 : span > 200 ? 1 : span > 2 ? 2 : 3);
        spin->setRange(min, max);
        spin->setSingleStep(whole ? 1 : span / 100);
        spin->setKeyboardTracking(false);
        spin->setMinimumWidth(84);
        slider->setMinimumWidth(80);
        m_sync[i] = [=] {
            const QSignalBlocker a(slider), b(spin);
            const double v = value().toDouble();
            spin->setValue(v);
            slider->setValue(span > 0 ? qRound((v - min) / span * steps) : 0);
        };
        m_sync[i]();
        connect(slider, &QSlider::valueChanged, this, [=](int s) {
            double v = min + span * s / steps;
            const double f = std::pow(10.0, spin->decimals());
            v = std::round(v * f) / f;
            const QSignalBlocker b(spin);
            spin->setValue(v);
            set(number(v));
        });
        connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [=](double v) {
            const QSignalBlocker b(slider);
            slider->setValue(span > 0 ? qRound((v - min) / span * steps) : 0);
            set(number(v));
        });
        grid->addWidget(slider, row, 1);
        grid->addWidget(spin, row, 2);
        mine << slider << spin;
        break;
    }
    case Param::Bool: {
        auto* box = new QCheckBox(p.name, this);
        m_sync[i] = [=] {
            const QSignalBlocker b(box);
            box->setChecked(value() == "1");
        };
        m_sync[i]();
        connect(box, &QCheckBox::toggled, this, [=](bool on) { set(on ? "1" : "0"); });
        grid->addWidget(box, row, 1, 1, 2);
        mine << box;
        break;
    }
    case Param::Choice: {
        label();
        auto* combo = new QComboBox(this);
        combo->addItems(p.choices);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->setMinimumContentsLength(12);
        m_sync[i] = [=] {
            const QSignalBlocker b(combo);
            combo->setCurrentIndex(std::clamp(value().toInt(), 0, combo->count() - 1));
        };
        m_sync[i]();
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this, [=](int n) { set(QString::number(n)); });
        grid->addWidget(combo, row, 1, 1, 2);
        mine << combo;
        break;
    }
    case Param::Color: {
        label();
        const bool alpha = p.alpha;
        const auto color = [=] {
            const QStringList n = value().split(',');
            return QColor(std::clamp(n.value(0).toInt(), 0, 255), std::clamp(n.value(1).toInt(), 0, 255), std::clamp(n.value(2).toInt(), 0, 255),
                          alpha && n.size() > 3 ? std::clamp(n[3].toInt(), 0, 255) : 255);
        };
        auto* b = new QPushButton(this);
        b->setFixedSize(56, 22);
        m_sync[i] = [=] {
            b->setStyleSheet(QString("/*color*/QPushButton { background: %1; border: 1px solid #777; }").arg(color().name()));
        };
        m_sync[i]();
        const QString name = p.name;
        connect(b, &QPushButton::clicked, this, [=] {
            const QColor c = QColorDialog::getColor(color(), this, name, alpha ? QColorDialog::ShowAlphaChannel : QColorDialog::ColorDialogOptions());
            if (!c.isValid())
                return;
            set(QString("%1,%2,%3").arg(c.red()).arg(c.green()).arg(c.blue()) + (alpha ? "," + QString::number(c.alpha()) : QString()));
            m_sync[i]();
        });
        grid->addWidget(b, row, 1, Qt::AlignLeft);
        mine << b;
        break;
    }
    case Param::Text: {
        label();
        if (p.lines) {
            auto* edit = new QPlainTextEdit(this);
            edit->setFixedHeight(70);
            m_sync[i] = [=] {
                const QSignalBlocker b(edit);
                if (edit->toPlainText() != value())
                    edit->setPlainText(value());
            };
            m_sync[i]();
            connect(edit, &QPlainTextEdit::textChanged, this, [=] { set(edit->toPlainText()); });
            grid->addWidget(edit, row, 1, 1, 2);
            mine << edit;
        } else {
            auto* edit = new QLineEdit(this);
            m_sync[i] = [=] {
                const QSignalBlocker b(edit);
                if (edit->text() != value())
                    edit->setText(value());
            };
            m_sync[i]();
            connect(edit, &QLineEdit::textEdited, this, [=](const QString& t) { set(t); });
            grid->addWidget(edit, row, 1, 1, 2);
            mine << edit;
        }
        break;
    }
    case Param::File:
    case Param::Folder: {
        label();
        auto* edit = new QLineEdit(this);
        edit->setReadOnly(true);
        edit->setPlaceholderText("None");
        auto* b = new QPushButton("Browse…", this);
        m_sync[i] = [=] {
            edit->setText(value());
            edit->setToolTip(value());
        };
        m_sync[i]();
        const bool folder = p.type == Param::Folder, save = p.save;
        const QString name = p.name;
        connect(b, &QPushButton::clicked, this, [=] {
            const QString path = folder ? QFileDialog::getExistingDirectory(this, name, value())
                : save                  ? QFileDialog::getSaveFileName(this, name, value())
                                        : QFileDialog::getOpenFileName(this, name, value());
            if (path.isEmpty())
                return;
            set(path);
            m_sync[i]();
        });
        grid->addWidget(edit, row, 1);
        grid->addWidget(b, row, 2);
        mine << edit << b;
        break;
    }
    case Param::Button: {
        auto* b = new QPushButton(p.name, this);
        connect(b, &QPushButton::clicked, this, [this, index] { emit pressed(index); });
        grid->addWidget(b, row, 1, 1, 2, Qt::AlignLeft);
        mine << b;
        break;
    }
    case Param::Point: {
        label();
        auto* l = new QLabel(this);
        const bool removable = p.removable;
        const QString back = p.def.startsWith("nan") ? QString("50,50") : p.def;
        QCheckBox* on = removable ? new QCheckBox("On", this) : nullptr;
        m_sync[i] = [=] {
            const QStringList n = value().split(',');
            const bool there = n.value(0) != "nan";
            l->setText(there ? QString("%1 %, %2 %").arg(n.value(0).toDouble(), 0, 'f', 1).arg(n.value(1).toDouble(), 0, 'f', 1) : QString("off"));
            if (on) {
                const QSignalBlocker b(on);
                on->setChecked(there);
            }
        };
        m_sync[i]();
        l->setToolTip("Drag the dot in the preview");
        grid->addWidget(l, row, 1);
        mine << l;
        if (on) {
            connect(on, &QCheckBox::toggled, this, [=](bool yes) { setValue(index, yes ? back : QString("nan,nan")); });
            grid->addWidget(on, row, 2);
            mine << on;
        }
        break;
    }
    case Param::Value:
        break; // kept by the filter for itself
    case Param::Note:
    case Param::Link: {
        const QString html = p.type == Param::Link ? QString("<a href=\"%1\">%2</a>").arg(p.url.toHtmlEscaped(), p.text.toHtmlEscaped())
                                                   : noteHtml(p.text);
        if (html.isEmpty())
            break;
        auto* l = new QLabel("<small>" + html + "</small>", this);
        l->setTextFormat(Qt::RichText);
        l->setWordWrap(true);
        l->setOpenExternalLinks(true);
        l->setMinimumWidth(120);
        grid->addWidget(l, row, 0, 1, 3);
        mine << l;
        break;
    }
    case Param::Separator: {
        auto* line = new QFrame(this);
        line->setFrameShape(QFrame::HLine);
        line->setFixedHeight(1);
        line->setStyleSheet("background: #555; border: none;");
        grid->addWidget(line, row, 0, 1, 3);
        mine << line;
        break;
    }
    }
}

// ------------------------------------------------------------------ preview

// Shows the result; the dots of a filter can be dragged, the rest of the picture moves when it is larger than the window.
class GmicPreview : public QWidget
{
public:
    struct Dot {
        int index;       // of the setting's value
        QPointF at;      // percent of the whole picture
        QColor color;
        double radius;
    };
    explicit GmicPreview(QWidget* parent) : QWidget(parent)
    {
        setMinimumSize(420, 320);
        setMouseTracking(true);
    }
    QImage image, original;      // result and what it was made from
    bool compare = false;        // shows the original
    QSizeF full;                 // the whole picture in screen pixels at this zoom
    QPointF centre{0.5, 0.5};    // of the part shown, 0..1
    QList<Dot> dots;
    bool busy = false;
    std::function<void()> moved;
    std::function<void(int, QPointF, bool)> dotMoved; // value index, percent, still dragging
    std::function<void(int)> zoomed;

    // The part of the picture that is visible, 0..1.
    QRectF part() const
    {
        const double w = std::min(1.0, width() / std::max(1.0, full.width())), h = std::min(1.0, height() / std::max(1.0, full.height()));
        const double x = std::clamp(centre.x() - w / 2, 0.0, 1 - w), y = std::clamp(centre.y() - h / 2, 0.0, 1 - h);
        return QRectF(x, y, w, h);
    }
    QRectF target() const // where that part lies in the window
    {
        const QRectF p = part();
        const QSizeF s(p.width() * full.width(), p.height() * full.height());
        return QRectF(std::floor((width() - s.width()) / 2), std::floor((height() - s.height()) / 2), std::round(s.width()), std::round(s.height()));
    }

protected:
    QPointF place(QPointF percent) const
    {
        const QRectF p = part(), t = target();
        return QPointF(t.left() + (percent.x() / 100 - p.left()) / p.width() * t.width(), t.top() + (percent.y() / 100 - p.top()) / p.height() * t.height());
    }
    QPointF percent(QPointF at) const
    {
        const QRectF p = part(), t = target();
        return QPointF(((at.x() - t.left()) / t.width() * p.width() + p.left()) * 100, ((at.y() - t.top()) / t.height() * p.height() + p.top()) * 100);
    }
    double radius(const Dot& d) const { return std::clamp(d.radius < 0 ? -d.radius / 100 * std::hypot(width(), height()) : d.radius, 4.0, 40.0); }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(40, 40, 40));
        const QRectF t = target();
        const QImage& img = compare || image.isNull() ? original : image;
        if (img.isNull())
            return;
        // A checkerboard behind see-through places.
        static const QPixmap board = [] {
            QPixmap b(16, 16);
            b.fill(QColor(204, 204, 204));
            QPainter q(&b);
            q.fillRect(0, 0, 8, 8, Qt::white);
            q.fillRect(8, 8, 8, 8, Qt::white);
            return b;
        }();
        QRectF r = t;
        // Filters that change the size (frames, enlarging) show their whole result.
        const double same = double(img.width()) / std::max(1, img.height()) / (t.width() / std::max(1.0, t.height()));
        if (std::abs(same - 1) > 0.02 || img.width() > t.width() * devicePixelRatioF() * 1.05) {
            QSizeF s = img.size();
            if (s.width() > width() || s.height() > height())
                s.scale(size(), Qt::KeepAspectRatio);
            r = QRectF((width() - s.width()) / 2, (height() - s.height()) / 2, s.width(), s.height());
        }
        if (img.hasAlphaChannel())
            p.drawTiledPixmap(r, board);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(r, img);
        p.setRenderHint(QPainter::Antialiasing);
        if (!compare)
            for (const Dot& d : dots) {
                const QPointF at = place(d.at);
                const double rad = radius(d);
                p.setPen(QPen(Qt::black, 3));
                p.setBrush(d.color);
                p.drawEllipse(at, rad, rad);
                p.setPen(QPen(Qt::white, 1.4));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(at, rad, rad);
            }
        if (busy) {
            const QRectF tag(width() - 92, 10, 82, 22);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 170));
            p.drawRoundedRect(tag, 5, 5);
            p.setPen(Qt::white);
            p.drawText(tag, Qt::AlignCenter, "Working…");
        }
    }
    int dotAt(QPointF at) const
    {
        for (int i = int(dots.size()) - 1; i >= 0; --i)
            if (QLineF(place(dots[i].at), at).length() <= std::max(9.0, radius(dots[i]) + 3))
                return i;
        return -1;
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        m_last = e->position();
        m_dot = e->button() == Qt::LeftButton ? dotAt(m_last) : -1;
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        const QPointF at = e->position();
        if (!(e->buttons() & (Qt::LeftButton | Qt::MiddleButton))) {
            const bool roomy = full.width() <= width() + 1 && full.height() <= height() + 1;
            setCursor(dotAt(at) >= 0 ? Qt::PointingHandCursor : roomy ? Qt::ArrowCursor : Qt::OpenHandCursor);
            return;
        }
        if (m_dot >= 0 && m_dot < dots.size()) {
            const QPointF to = percent(at);
            dots[m_dot].at = QPointF(std::clamp(to.x(), -200.0, 300.0), std::clamp(to.y(), -200.0, 300.0));
            update();
            if (dotMoved)
                dotMoved(dots[m_dot].index, dots[m_dot].at, true);
            return;
        }
        const QPointF by = at - m_last;
        m_last = at;
        const QRectF p = part();
        centre = p.center() - QPointF(by.x() / std::max(1.0, full.width()), by.y() / std::max(1.0, full.height()));
        if (part() != p && moved)
            moved();
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        if (m_dot >= 0 && m_dot < dots.size() && dotMoved)
            dotMoved(dots[m_dot].index, dots[m_dot].at, false);
        m_dot = -1;
    }
    void wheelEvent(QWheelEvent* e) override
    {
        if (zoomed && e->angleDelta().y())
            zoomed(e->angleDelta().y() > 0 ? 1 : -1);
        e->accept();
    }
    void resizeEvent(QResizeEvent*) override
    {
        if (moved)
            moved();
    }

private:
    QPointF m_last;
    int m_dot = -1;
};

// ------------------------------------------------------------------ window

QStringList GmicDialog::favorites() { return QSettings().value("gmic/favorites").toStringList(); }

GmicDialog::GmicDialog(const QString& id, const QJsonObject& params, Source source, bool layers, bool fixed, QWidget* parent)
    : QDialog(parent)
    , m_source(std::move(source))
    , m_layers(layers)
    , m_fixed(fixed)
{
    setWindowTitle("G'MIC Filters");
    setSizeGripEnabled(true);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &GmicDialog::startPreview);
    connect(&m_helper, &Gmic::Helper::finished, this, &GmicDialog::finished);

    // Filters
    auto* left = new QWidget(this);
    auto* ll = new QVBoxLayout(left);
    ll->setContentsMargins(0, 0, 0, 0);
    m_search = new QLineEdit(left);
    m_search->setPlaceholderText("Search filters");
    m_search->setClearButtonEnabled(true);
    connect(m_search, &QLineEdit::textChanged, this, &GmicDialog::filterTree);
    m_tree = new QTreeWidget(left);
    m_tree->setHeaderHidden(true);
    m_tree->setIndentation(12);
    m_tree->setMinimumWidth(220);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* it) {
        const QString to = it ? it->data(0, Qt::UserRole).toString() : QString();
        if (!to.isEmpty() && to != filterId())
            choose(to);
    });
    connect(m_tree, &QTreeWidget::itemClicked, this, [](QTreeWidgetItem* it) {
        if (it->childCount())
            it->setExpanded(!it->isExpanded());
    });
    ll->addWidget(m_search);
    ll->addWidget(m_tree, 1);
    left->setVisible(!fixed);

    // Preview
    auto* middle = new QWidget(this);
    auto* ml = new QVBoxLayout(middle);
    ml->setContentsMargins(0, 0, 0, 0);
    m_preview = new GmicPreview(middle);
    m_preview->moved = [this] { schedule(80); };
    m_preview->zoomed = [this](int by) { m_zoom->setCurrentIndex(std::clamp(m_zoom->currentIndex() + by, 0, m_zoom->count() - 1)); };
    m_preview->dotMoved = [this](int index, QPointF at, bool) {
        if (m_settings)
            m_settings->setValue(index, number(at.x()) + "," + number(at.y()));
    };
    ml->addWidget(m_preview, 1);
    auto* zl = new QHBoxLayout;
    m_zoom = new QComboBox(middle);
    m_zoom->addItem("Fit in View", 0.0);
    m_zoom->addItem("25%", 0.25);
    m_zoom->addItem("50%", 0.5);
    m_zoom->addItem("100%", 1.0);
    m_zoom->addItem("200%", 2.0);
    connect(m_zoom, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { schedule(0); });
    m_state = new QLabel(middle);
    m_state->setWordWrap(true);
    auto* before = new QToolButton(middle);
    before->setText("Before");
    before->setToolTip("Hold to see the picture without the filter");
    connect(before, &QToolButton::pressed, this, [this] { m_preview->compare = true; m_preview->update(); });
    connect(before, &QToolButton::released, this, [this] { m_preview->compare = false; m_preview->update(); });
    m_shuffle = new QToolButton(middle);
    m_shuffle->setText("New Random Pattern");
    m_shuffle->setToolTip("Filters with chance in them (spots, strokes, noise) come out differently");
    connect(m_shuffle, &QToolButton::clicked, this, [this] {
        m_seed = quint32(QRandomGenerator::global()->bounded(1, 1000000000));
        schedule(0);
    });
    zl->addWidget(new QLabel("Zoom:", middle));
    zl->addWidget(m_zoom);
    zl->addWidget(before);
    zl->addWidget(m_shuffle);
    zl->addWidget(m_state, 1);
    ml->addLayout(zl);

    // Settings
    auto* right = new QWidget(this);
    auto* rl = new QVBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    auto* tl = new QHBoxLayout;
    m_title = new QLabel(right);
    m_title->setStyleSheet("font-weight: bold;");
    m_title->setWordWrap(true);
    m_star = new QToolButton(right);
    m_star->setCheckable(true);
    m_star->setAutoRaise(true);
    m_star->setToolTip("Keep this filter under Favorites");
    connect(m_star, &QToolButton::clicked, this, &GmicDialog::toggleFavorite);
    tl->addWidget(m_title, 1);
    tl->addWidget(m_star);
    rl->addLayout(tl);
    m_scroll = new QScrollArea(right);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setMinimumWidth(340);
    rl->addWidget(m_scroll, 1);
    auto* form = new QGridLayout;
    form->setColumnStretch(1, 1);
    m_input = new QComboBox(right);
    m_input->addItem("This layer", OnlyThis);
    m_input->addItem("This layer and the one below", ThisAndBelow);
    m_input->addItem("This layer and the one above", ThisAndAbove);
    m_input->addItem("All visible layers", AllVisible);
    m_input->setToolTip("The layers the filter gets to work with");
    m_output = new QComboBox(right);
    m_output->addItem("Replace what is there", Replace);
    m_output->addItem("New layers", NewLayers);
    connect(m_input, qOverload<int>(&QComboBox::currentIndexChanged), this, [this] { schedule(0); });
    auto* il = new QLabel("Input:", right);
    auto* ol = new QLabel("Result:", right);
    form->addWidget(il, 0, 0);
    form->addWidget(m_input, 0, 1);
    form->addWidget(ol, 1, 0);
    form->addWidget(m_output, 1, 1);
    for (QWidget* w : {static_cast<QWidget*>(il), static_cast<QWidget*>(ol), static_cast<QWidget*>(m_input), static_cast<QWidget*>(m_output)})
        w->setVisible(layers);
    rl->addLayout(form);

    auto* reset = new QPushButton("Reset", this);
    reset->setAutoDefault(false);
    connect(reset, &QPushButton::clicked, this, [this] {
        if (m_filter)
            choose(m_filter->id, QJsonObject{{"values", QJsonArray()}, {"input", m_input->currentData().toInt()}});
    });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* bl = new QHBoxLayout;
    auto* thanks = new QLabel("<small>Filters by <a href=\"https://gmic.eu\">G'MIC</a></small>", this);
    thanks->setOpenExternalLinks(true);
    bl->addWidget(thanks);
    bl->addStretch();
    bl->addWidget(reset);
    bl->addWidget(buttons);

    auto* split = new QSplitter(this);
    split->addWidget(left);
    split->addWidget(middle);
    split->addWidget(right);
    split->setStretchFactor(1, 1);
    split->setChildrenCollapsible(false);
    auto* lay = new QVBoxLayout(this);
    lay->addWidget(split, 1);
    lay->addLayout(bl);

    const QSize room = parent && parent->screen() ? parent->screen()->availableSize() : QSize(1280, 800);
    resize(std::min(1220, room.width() - 60), std::min(780, room.height() - 80));
    const QByteArray geometry = QSettings().value("gmic/window").toByteArray();
    if (!geometry.isEmpty() && !fixed)
        restoreGeometry(geometry);
    fillTree();
    const Gmic::Filter* first = Gmic::find(id);
    if (!first)
        first = Gmic::find(QSettings().value("gmic/last").toString());
    if (!first && !Gmic::filters().empty()) {
        // Something to look at: a first look at an empty window helps nobody.
        first = &Gmic::filters().front();
        for (const Gmic::Filter& f : Gmic::filters())
            if (f.name == "Watercolor")
                first = &f;
    }
    if (first)
        choose(first->id, params);
    if (!fixed)
        m_search->setFocus();
}

GmicDialog::~GmicDialog() = default;

void GmicDialog::done(int result)
{
    if (!m_fixed)
        QSettings().setValue("gmic/window", saveGeometry());
    if (result == Accepted && m_filter)
        QSettings().setValue("gmic/last", m_filter->id);
    m_timer->stop();
    m_helper.disconnect(this);
    m_helper.cancel();
    QDialog::done(result);
}

void GmicDialog::keyPressEvent(QKeyEvent* e)
{
    // Enter in the search field picks the first filter found instead of closing the window.
    if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && m_search->hasFocus()) {
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            if (!(*it)->isHidden() && !(*it)->data(0, Qt::UserRole).toString().isEmpty()) {
                m_tree->setCurrentItem(*it);
                break;
            }
        return;
    }
    if (e->key() == Qt::Key_Down && m_search->hasFocus()) {
        m_tree->setFocus();
        return;
    }
    QDialog::keyPressEvent(e);
}

void GmicDialog::fillTree()
{
    const QSignalBlocker b(m_tree);
    m_tree->clear();
    const auto add = [this](QTreeWidgetItem* to, const Gmic::Filter& f) {
        auto* it = new QTreeWidgetItem(to, {f.name});
        it->setData(0, Qt::UserRole, f.id);
        it->setToolTip(0, f.name);
        return it;
    };
    const QStringList kept = favorites();
    if (!kept.isEmpty()) {
        auto* top = new QTreeWidgetItem(m_tree, {"Favorites"});
        top->setFlags(Qt::ItemIsEnabled);
        for (const QString& id : kept)
            if (const Gmic::Filter* f = Gmic::find(id))
                add(top, *f);
        top->setExpanded(true);
    }
    QTreeWidgetItem* here = nullptr;
    for (const QString& c : Gmic::categories()) {
        auto* top = new QTreeWidgetItem(m_tree, {c});
        top->setFlags(Qt::ItemIsEnabled);
        for (const Gmic::Filter& f : Gmic::filters())
            if (f.category == c) {
                QTreeWidgetItem* it = add(top, f);
                if (m_filter == &f)
                    here = it;
            }
    }
    if (here) {
        here->parent()->setExpanded(true);
        m_tree->setCurrentItem(here);
    }
    filterTree();
}

void GmicDialog::filterTree()
{
    const QStringList words = m_search->text().split(' ', Qt::SkipEmptyParts);
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* top = m_tree->topLevelItem(i);
        int shown = 0;
        for (int k = 0; k < top->childCount(); ++k) {
            const QString text = top->child(k)->text(0) + " " + top->text(0);
            const bool yes = std::all_of(words.begin(), words.end(), [&](const QString& w) { return text.contains(w, Qt::CaseInsensitive); });
            top->child(k)->setHidden(!yes);
            shown += yes;
        }
        top->setHidden(!shown);
        if (!words.isEmpty())
            top->setExpanded(true);
    }
    if (words.isEmpty() && m_tree->currentItem()) {
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
            m_tree->topLevelItem(i)->setExpanded(m_tree->topLevelItem(i) == m_tree->currentItem()->parent());
        m_tree->scrollToItem(m_tree->currentItem());
    }
}

void GmicDialog::setSearch(const QString& text) { m_search->setText(text); }

void GmicDialog::toggleFavorite()
{
    if (!m_filter)
        return;
    QStringList list = favorites();
    if (!list.removeOne(m_filter->id))
        list << m_filter->id;
    QSettings().setValue("gmic/favorites", list);
    m_star->setText(list.contains(m_filter->id) ? "\u2605" : "\u2606");
    fillTree();
}

void GmicDialog::choose(const QString& id, const QJsonObject& given)
{
    const Gmic::Filter* f = Gmic::find(id);
    if (!f)
        return;
    m_filter = f;
    // As it was used last.
    QJsonObject p = given;
    if (p.isEmpty())
        p = QJsonDocument::fromJson(QSettings().value("filters/" + id).toByteArray()).object();
    m_seed = quint32(p.value("seed").toDouble(1));
    m_memory.clear();
    m_button = -1;
    m_title->setText(f->name);
    m_star->setChecked(favorites().contains(id));
    m_star->setText(m_star->isChecked() ? "\u2605" : "\u2606");
    auto* settings = new GmicSettings(*f, Gmic::valuesOf(p), m_scroll);
    m_scroll->setWidget(settings); // (deletes the last one)
    m_settings = settings;
    connect(settings, &GmicSettings::changed, this, [this] { schedule(); });
    connect(settings, &GmicSettings::pressed, this, [this](int index) {
        m_button = index;
        schedule(0);
    });
    int in = p.value("input").toInt();
    if (!in)
        in = f->input == QChar('*') || f->input == QChar('v') ? AllVisible : f->input == QChar('+') ? ThisAndBelow : f->input == QChar('-') ? ThisAndAbove : OnlyThis;
    {
        const QSignalBlocker a(m_input), b(m_output), c(m_zoom);
        m_input->setCurrentIndex(std::max(0, m_input->findData(m_layers ? in : int(OnlyThis))));
        m_output->setCurrentIndex(std::max(0, m_output->findData(m_layers ? p.value("output").toInt() : int(Replace))));
        // Filters that work in pixels are only shown right at full size.
        m_zoom->setCurrentIndex(f->zoom == 0 ? 3 : 0);
    }
    if (!m_fixed) {
        QTreeWidgetItem* now = m_tree->currentItem();
        if (!now || now->data(0, Qt::UserRole).toString() != id) {
            const QSignalBlocker b(m_tree);
            QTreeWidgetItem* found = nullptr;
            for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
                if ((*it)->data(0, Qt::UserRole).toString() == id)
                    found = *it; // (the one in its category, not under Favorites)
            if (found) {
                found->parent()->setExpanded(true);
                m_tree->setCurrentItem(found);
                m_tree->scrollToItem(found);
            }
        }
    }
    m_preview->image = QImage();
    schedule(0);
}

QJsonObject GmicDialog::params() const
{
    QJsonArray values;
    if (m_settings)
        for (const QString& v : m_settings->values())
            values.append(v);
    QJsonObject p{{"values", values}, {"seed", double(m_seed)}};
    if (m_layers && input() != OnlyThis)
        p["input"] = input();
    if (m_layers && m_output->currentData().toInt() != Replace)
        p["output"] = m_output->currentData().toInt();
    return p;
}

int GmicDialog::input() const { return m_layers ? m_input->currentData().toInt() : int(OnlyThis); }

const std::vector<Gmic::Picture>& GmicDialog::pictures()
{
    if (m_have != input()) {
        m_pictures = m_source(input());
        m_have = input();
        m_smallKey.clear();
    }
    return m_pictures;
}

bool GmicDialog::showing() const { return !m_run && !m_timer->isActive() && !m_preview->image.isNull(); }
QImage GmicDialog::previewImage() const { return m_preview->image; }

void GmicDialog::showState(const QString& text, bool problem)
{
    m_state->setText(text);
    m_state->setStyleSheet(problem ? "color: #e08060;" : "");
}

void GmicDialog::schedule(int ms)
{
    // Moving a slider: a quick filter finishes each step, a slow one starts over with the newest value.
    if (m_run && QDateTime::currentMSecsSinceEpoch() - m_started < 500) {
        m_again = true;
        return;
    }
    if (!m_timer->isActive() || ms < m_timer->remainingTime())
        m_timer->start(ms);
}

QStringList GmicDialog::mapped(QStringList values, bool toPart) const
{
    const QRectF part = toPart ? m_part : m_runPart;
    const auto& ps = m_settings->params();
    for (size_t i = 0; i < ps.size(); ++i) {
        const int n = m_settings->valueIndex(i);
        if (ps[i].type != Gmic::Param::Point || n < 0 || n >= values.size() || values[n].isNull())
            continue;
        const QStringList xy = values[n].split(',');
        if (xy.size() != 2 || xy[0] == "nan")
            continue;
        const double x = xy[0].toDouble() / 100, y = xy[1].toDouble() / 100;
        values[n] = toPart ? number((x - part.x()) / part.width() * 100) + "," + number((y - part.y()) / part.height() * 100)
                           : number((x * part.width() + part.x()) * 100) + "," + number((y * part.height() + part.y()) * 100);
    }
    return values;
}

void GmicDialog::startPreview()
{
    if (!m_filter || !m_settings)
        return;
    if (m_run) {
        m_run = 0;
        m_helper.cancel();
    }
    m_again = false;
    const auto& all = pictures();
    if (all.empty()) {
        showState("There is nothing to filter here.", true);
        return;
    }
    const QSize size = all.front().image.size();
    const double dpr = devicePixelRatioF();
    double zoom = m_zoom->currentData().toDouble(); // picture pixels to real screen pixels
    if (zoom <= 0)
        zoom = std::min({1.0, m_preview->width() * dpr / size.width(), m_preview->height() * dpr / size.height()});
    m_preview->full = QSizeF(size) * zoom / dpr;
    m_part = m_preview->part();
    if (m_filter->wholePicture)
        m_part = QRectF(0, 0, 1, 1);
    // Cut out and scaled once, as long as the view stays the same.
    const double down = std::min(1.0, zoom);
    const QRect cut = QRectF(m_part.x() * size.width(), m_part.y() * size.height(), m_part.width() * size.width(), m_part.height() * size.height())
                          .toAlignedRect() & QRect(QPoint(), size);
    const QString key = QString("%1 %2 %3 %4 %5").arg(cut.x()).arg(cut.y()).arg(cut.width()).arg(cut.height()).arg(down);
    if (key != m_smallKey) {
        m_smallKey = key;
        m_small.clear();
        for (const Gmic::Picture& p : all) {
            Gmic::Picture s = p;
            s.image = p.image.copy(cut.translated(-p.pos + all.front().pos));
            if (down < 1)
                s.image = s.image.scaled(std::max(1, qRound(cut.width() * down)), std::max(1, qRound(cut.height() * down)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            s.pos = {};
            m_small.push_back(s);
        }
        m_preview->original = Gmic::premultiplied(m_small.front().image);
    }
    // The dots.
    m_preview->dots.clear();
    const auto& ps = m_settings->params();
    const QStringList now = m_settings->values();
    for (size_t i = 0; i < ps.size(); ++i) {
        const int n = m_settings->valueIndex(i);
        if (ps[i].type != Gmic::Param::Point)
            continue;
        const QStringList xy = now[n].split(',');
        if (xy.size() == 2 && xy[0] != "nan")
            m_preview->dots << GmicPreview::Dot{n, QPointF(xy[0].toDouble(), xy[1].toDouble()), ps[i].color, ps[i].radius};
    }
    if (m_filter->preview == "_none_") {
        m_preview->image = m_preview->original;
        m_preview->update();
        showState("This filter has no preview. Press OK to see what it does.");
        return;
    }
    QStringList values = mapped(now, true);
    if (m_button >= 0 && m_button < values.size())
        values[m_button] = "1";
    m_button = -1;
    Gmic::Request r;
    r.command = Gmic::commandLine(*m_filter, ps, values, true);
    const QSize part = m_small.front().image.size();
    r.variables = QString("_input_layers=%1 _output_mode=0 _output_messages=0 _preview_area_width=%2 _preview_area_height=%3 _preview_timeout=16 "
                          "_preview_enabled=1 _randomized=0 _preview_x0=0 _preview_y0=0 _preview_x1=%4 _preview_y1=%5 _preview_width=%6 _preview_height=%7")
                      .arg(input())
                      .arg(qRound(m_preview->width() * dpr))
                      .arg(qRound(m_preview->height() * dpr))
                      .arg(part.width() - 1)
                      .arg(part.height() - 1)
                      .arg(part.width())
                      .arg(part.height());
    r.memory = m_memory;
    r.seed = m_seed;
    r.pictures = m_small;
    m_runPart = m_part;
    m_started = QDateTime::currentMSecsSinceEpoch();
    m_run = m_helper.start(r);
    const quint32 id = m_run;
    QTimer::singleShot(250, this, [this, id] {
        if (m_run == id) {
            m_preview->busy = true;
            m_preview->update();
        }
    });
}

void GmicDialog::finished(quint32 id, const Gmic::Outcome& o)
{
    if (id != m_run)
        return;
    m_run = 0;
    m_preview->busy = false;
    if (o.ok && !o.pictures.empty()) {
        m_memory = o.memory;
        m_preview->image = Gmic::flatten(o.pictures, o.pictures.front().image.size());
        const bool dragging = QApplication::mouseButtons() & Qt::LeftButton;
        if (!m_again && !dragging)
            m_settings->setValues(mapped(o.values, false));
        m_settings->setVisibility(o.visible);
        if (!dragging)
            for (GmicPreview::Dot& d : m_preview->dots) {
                const QStringList xy = m_settings->values().value(d.index).split(',');
                if (xy.size() == 2 && xy[0] != "nan")
                    d.at = QPointF(xy[0].toDouble(), xy[1].toDouble());
            }
        const bool exact = m_filter->zoom != 0 || m_zoom->currentData().toDouble() >= 1;
        showState(exact ? QString() : QString("The effect looks different at this size. Choose 100% to see it as it will be."));
    } else if (!o.aborted) {
        m_preview->image = m_preview->original;
        showState(o.ok ? QString("The filter gave no picture back.") : o.error, true);
        m_state->setToolTip(o.details);
    } else {
        m_again = true; // it was in the way of another one
    }
    m_preview->update();
    if (m_again) {
        m_again = false;
        m_timer->start(0);
    }
}
