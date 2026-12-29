#include "SetupWindow.h"

#include "ai/AiCatalog.h"
#include "ai/AiPacks.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <QAbstractButton>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QSlider>
#include <QStackedWidget>
#include <QTextBrowser>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace Setup {

namespace {

const QColor kBg(0x1c, 0x1d, 0x21), kSide(0x15, 0x16, 0x1a), kCard(0x25, 0x26, 0x2b), kBorder(0x36, 0x37, 0x3d);
const QColor kText(0xe8, 0xe8, 0xea), kDim(0x9a, 0x9b, 0xa3), kAccent(0x2f, 0x7c, 0xf6);
const QColor kOk(0x3e, 0xcf, 0x72), kWarn(0xf0, 0xb4, 0x29), kBad(0xef, 0x53, 0x50);

QLabel* label(const QString& text, int px = 13, bool bold = false, const QColor& c = kText)
{
    auto* l = new QLabel(text);
    l->setWordWrap(true);
    l->setStyleSheet(QString("color:%1; font-size:%2px; %3 background:transparent;")
                         .arg(c.name())
                         .arg(px)
                         .arg(bold ? "font-weight:600;" : ""));
    return l;
}

QString mb(qint64 v)
{
    if (v < 0)
        return QStringLiteral("unknown");
    if (v >= 1024)
        return QString::number(v / 1024.0, 'f', v >= 10 * 1024 ? 0 : 1) + " GB";
    return QString::number(v) + " MB";
}

// A big selectable card: title, a few lines of text and an optional badge. Without text it is one compact line.
class Card : public QAbstractButton
{
public:
    Card(const QString& title, const QString& text, const QString& badge = {}, QWidget* parent = nullptr)
        : QAbstractButton(parent)
        , m_title(title)
        , m_text(text)
        , m_badge(badge)
    {
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setMinimumHeight(78);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    void setBadge(const QString& b, const QColor& c)
    {
        m_badge = b;
        m_badgeColor = c;
        update();
    }
    QSize sizeHint() const override { return {260, 84}; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = QRectF(rect()).adjusted(1, 1, -1, -1);
        const bool on = isChecked(), en = isEnabled();
        p.setPen(QPen(on ? kAccent : (underMouse() && en ? kDim : kBorder), on ? 2 : 1));
        p.setBrush(on ? QColor(0x23, 0x2c, 0x3d) : kCard);
        p.drawRoundedRect(r, 8, 8);
        // Radio dot.
        const qreal line = m_text.isEmpty() ? r.center().y() : r.top() + 23; // middle of the title line
        const QRectF dot(r.left() + 14, line - 8, 16, 16);
        p.setPen(QPen(on ? kAccent : kDim, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(dot);
        if (on) {
            p.setBrush(kAccent);
            p.setPen(Qt::NoPen);
            p.drawEllipse(dot.adjusted(4, 4, -4, -4));
        }
        const QColor t = en ? kText : kDim;
        QFont f = font();
        f.setPixelSize(14);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.setPen(t);
        const QRectF tr(r.left() + 42, line - 11, r.width() - 56, 22);
        p.drawText(tr, Qt::AlignLeft | Qt::AlignVCenter, m_title);
        if (!m_badge.isEmpty()) {
            QFont bf = font();
            bf.setPixelSize(11);
            bf.setWeight(QFont::DemiBold);
            p.setFont(bf);
            const int w = QFontMetrics(bf).horizontalAdvance(m_badge) + 16;
            const QRectF br(r.right() - w - 12, line - 10, w, 20);
            QColor bg = m_badgeColor;
            bg.setAlpha(40);
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(br, 10, 10);
            p.setPen(m_badgeColor);
            p.drawText(br, Qt::AlignCenter, m_badge);
        }
        if (m_text.isEmpty())
            return;
        QFont sf = font();
        sf.setPixelSize(12);
        p.setFont(sf);
        p.setPen(en ? kDim : kDim.darker(130));
        p.drawText(QRectF(r.left() + 42, r.top() + 36, r.width() - 56, r.height() - 40), Qt::TextWordWrap, m_text);
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }

private:
    QString m_title, m_text, m_badge;
    QColor m_badgeColor = kAccent;
};

// A coloured status mark: ok / warning / missing.
class Mark : public QWidget
{
public:
    enum Kind { Ok, Warn, Bad, Wait };
    explicit Mark(Kind k)
        : m_k(k)
    {
        setFixedSize(20, 20);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor c = m_k == Ok ? kOk : m_k == Warn ? kWarn : m_k == Bad ? kBad : kDim;
        p.setPen(Qt::NoPen);
        QColor bg = c;
        bg.setAlpha(45);
        p.setBrush(bg);
        p.drawEllipse(QRectF(1, 1, 18, 18));
        p.setPen(QPen(c, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        if (m_k == Ok) {
            p.drawPolyline(QPolygonF({QPointF(6, 10.5), QPointF(9, 13.5), QPointF(14.5, 7)}));
        } else if (m_k == Warn) {
            p.drawLine(QPointF(10, 5.5), QPointF(10, 11.5));
            p.drawPoint(QPointF(10, 14.5));
        } else if (m_k == Bad) {
            p.drawLine(QPointF(7, 7), QPointF(13, 13));
            p.drawLine(QPointF(13, 7), QPointF(7, 13));
        } else {
            p.drawPoint(QPointF(10, 10));
        }
    }

private:
    Kind m_k;
};

QWidget* row(Mark::Kind k, const QString& name, const QString& value, QLabel** valueOut = nullptr)
{
    auto* w = new QWidget;
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 5, 0, 5);
    h->setSpacing(12);
    h->addWidget(new Mark(k));
    if (!name.isEmpty()) {
        auto* n = label(name, 13, false, kDim);
        n->setFixedWidth(150);
        n->setWordWrap(false);
        h->addWidget(n);
    }
    auto* v = label(value, 13);
    h->addWidget(v, 1);
    if (valueOut)
        *valueOut = v;
    return w;
}

QWidget* page(const QString& title, const QString& intro, QVBoxLayout** body)
{
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(40, 28, 40, 16);
    v->setSpacing(10);
    v->addWidget(label(title, 24, true));
    if (!intro.isEmpty()) {
        auto* i = label(intro, 13, false, kDim);
        v->addWidget(i);
    }
    v->addSpacing(8);
    *body = v;
    return w;
}

QString setupStyle()
{
    return QString(R"(
        QWidget { color: %1; font-size: 13px; }
        QPushButton { background: %2; border: 1px solid %3; border-radius: 6px; padding: 7px 18px; color: %1; }
        QPushButton:hover { border-color: %4; }
        QPushButton:disabled { color: %4; }
        QPushButton#primary { background: %5; border-color: %5; color: white; font-weight: 600; }
        QPushButton#primary:hover { background: %6; }
        QPushButton#primary:disabled { background: %3; border-color: %3; color: %4; }
        QPushButton#caption { background: transparent; border: none; border-radius: 0; padding: 0; font-size: 15px; }
        QPushButton#caption:hover { background: #2c2d33; }
        QPushButton#close:hover { background: #c42b1c; }
        QLineEdit, QComboBox { background: %2; border: 1px solid %3; border-radius: 6px; padding: 6px 8px; }
        QComboBox QAbstractItemView { background: %2; border: 1px solid %3; selection-background-color: %5; }
        QCheckBox { spacing: 8px; }
        QProgressBar { background: %2; border: none; border-radius: 4px; height: 8px; }
        QProgressBar::chunk { background: %5; border-radius: 4px; }
        QSlider::groove:horizontal { height: 4px; background: %3; border-radius: 2px; }
        QSlider::sub-page:horizontal { background: %5; border-radius: 2px; }
        QSlider::handle:horizontal { background: white; width: 14px; height: 14px; margin: -5px 0; border-radius: 7px; }
        QMessageBox { background: %7; }
        QToolTip { background: %2; color: %1; border: 1px solid %3; }
    )")
        .arg(kText.name(), kCard.name(), kBorder.name(), kDim.name(), kAccent.name(), kAccent.lighter(115).name(),
             kBg.name());
}

QMessageBox::StandardButton ask(QWidget* parent, const QString& title, const QString& text,
                                QMessageBox::StandardButtons buttons, QMessageBox::Icon icon = QMessageBox::Question)
{
    QMessageBox m(icon, title, text, buttons, parent);
    return QMessageBox::StandardButton(m.exec());
}

} // namespace

// Is this setup the one inside the install folder? It can remove that copy, but has no fresh files to put there.
static bool runsFrom(const QString& dir)
{
    return QDir(sourceDir()) == QDir(dir);
}

SetupWindow::SetupWindow(Mode mode, const Existing& existing, QWidget* parent)
    : QWidget(parent)
    , m_mode(mode)
    , m_uninstallDir(mode == Mode::Uninstall ? existing.dir : QString())
{
    setWindowFlags(Qt::FramelessWindowHint | Qt::Window);
    setWindowTitle(mode == Mode::Install ? "PhotoEditorPlus Setup" : "Remove PhotoEditorPlus");
    setWindowIcon(QIcon(":/setup/app.png"));
    setAttribute(Qt::WA_TranslucentBackground, false);
    setStyleSheet(setupStyle());
    setFixedSize(980, 640);
    if (mode == Mode::Install) {
        m_existing = existing;
        m_found = compare(m_existing, setupVersion());
        if (m_existing.found && m_found != Found::Newer && !writable(m_existing.dir)) {
            // Installed for all users (Program Files): this setup works without administrator rights,
            // so it installs a new copy in your own folder instead.
            m_allUsersCopy = m_existing.dir;
            m_existing = {};
            m_found = Found::Nothing;
        }
    }

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(1, 1, 1, 1);
    outer->setSpacing(0);
    outer->setSizeConstraint(QLayout::SetNoConstraint); // (the pages never resize the window)
    outer->addWidget(titleBar());
    auto* mid = new QHBoxLayout;
    mid->setSpacing(0);
    mid->addWidget(sidebar());
    auto* right = new QVBoxLayout;
    right->setContentsMargins(0, 0, 0, 0);
    m_stack = new QStackedWidget;
    if (mode == Mode::Install) {
        m_stack->addWidget(m_existing.found ? pageInstalled() : pageWelcome());
        m_stack->addWidget(pageAgreement());
        m_stack->addWidget(pageCheck());
        m_stack->addWidget(pageOptions());
        m_stack->addWidget(pageAi());
        m_stack->addWidget(pageStyle());
    } else {
        m_stack->addWidget(pageUninstall());
    }
    m_stack->addWidget(pageProgress());
    m_stack->addWidget(pageDone());
    right->addWidget(m_stack, 1);

    auto* buttons = new QHBoxLayout;
    buttons->setContentsMargins(40, 12, 40, 24);
    buttons->setSpacing(10);
    m_cancel = new QPushButton("Cancel");
    m_back = new QPushButton("Back");
    m_next = new QPushButton("Next");
    m_next->setObjectName("primary");
    m_next->setDefault(true);
    m_next->setMinimumWidth(120);
    buttons->addWidget(m_cancel);
    buttons->addStretch();
    buttons->addWidget(m_back);
    buttons->addWidget(m_next);
    right->addLayout(buttons);
    mid->addLayout(right, 1);
    outer->addLayout(mid, 1);

    connect(m_cancel, &QPushButton::clicked, this, &QWidget::close);
    connect(m_back, &QPushButton::clicked, this, [this] { back(); });
    connect(m_next, &QPushButton::clicked, this, [this] { next(); });
    if (m_existing.found && m_found != Found::Newer)
        pick(m_found == Found::Older ? Action::Update : runsFrom(m_existing.dir) ? Action::Remove : Action::Repair);
    go(0);
    if (QScreen* s = QGuiApplication::primaryScreen())
        move(s->availableGeometry().center() - rect().center());
}

QWidget* SetupWindow::titleBar()
{
    auto* bar = new QWidget;
    bar->setFixedHeight(36);
    bar->setAttribute(Qt::WA_TransparentForMouseEvents, false);
    auto* h = new QHBoxLayout(bar);
    h->setContentsMargins(12, 0, 0, 0);
    h->setSpacing(8);
    auto* icon = new QLabel;
    icon->setPixmap(QIcon(":/setup/app.png").pixmap(18, 18));
    h->addWidget(icon);
    auto* title = label(windowTitle(), 12, false, kDim);
    title->setWordWrap(false);
    h->addWidget(title);
    h->addStretch();
    auto* minimize = new QPushButton(QString::fromUtf8("\u2013"));
    minimize->setObjectName("caption");
    minimize->setFixedSize(46, 36);
    connect(minimize, &QPushButton::clicked, this, &QWidget::showMinimized);
    auto* close = new QPushButton(QString::fromUtf8("\u2715"));
    close->setObjectName("caption");
    close->setProperty("class", "close");
    close->setStyleSheet("QPushButton:hover { background: #c42b1c; color: white; }");
    close->setFixedSize(46, 36);
    connect(close, &QPushButton::clicked, this, &QWidget::close);
    h->addWidget(minimize);
    h->addWidget(close);
    return bar;
}

QWidget* SetupWindow::sidebar()
{
    auto* side = new QWidget;
    side->setFixedWidth(230);
    side->setAutoFillBackground(true);
    QPalette pal = side->palette();
    pal.setColor(QPalette::Window, kSide);
    side->setPalette(pal);
    auto* v = new QVBoxLayout(side);
    v->setContentsMargins(26, 24, 20, 24);
    v->setSpacing(6);
    auto* icon = new QLabel;
    icon->setPixmap(QIcon(":/setup/app.png").pixmap(56, 56));
    v->addWidget(icon);
    v->addSpacing(6);
    v->addWidget(label("PhotoEditorPlus", 17, true));
    v->addWidget(label("Version " + setupVersion(), 12, false, kDim));
    v->addSpacing(26);
    m_stepNames = m_mode == Mode::Install
                      ? QStringList{"Welcome", "Agreement", "System check", "Options", "AI tools", "Workspace style", "Installing", "Finish"}
                      : QStringList{"Remove", "Removing", "Finish"};
    for (const QString& n : std::as_const(m_stepNames)) {
        auto* l = label(n, 13);
        l->setWordWrap(false);
        l->setFixedHeight(28);
        m_steps << l;
        v->addWidget(l);
    }
    v->addStretch();
    v->addWidget(label("Free software under the GNU GPL 3.0 license.", 11, false, kDim));
    return side;
}

QWidget* SetupWindow::pageWelcome()
{
    QVBoxLayout* v;
    QWidget* w = page("Welcome to PhotoEditorPlus",
                      "A photo and image editor with layers, brushes, filters, Camera Raw and more.", &v);
    if (!m_allUsersCopy.isEmpty())
        v->addWidget(label("A copy installed for all users is in " + QDir::toNativeSeparators(m_allUsersCopy) +
                               ". Setup installs a new copy for you; remove the old one in Windows Settings > Apps.",
                           13, false, kWarn));
    v->addSpacing(12);
    v->addWidget(label("Setup will:", 13, true));
    for (const QString& s : {QString("Show you the user agreement (for adults, 18 or older)"),
                             QString("Check your PC and recommend settings for it"),
                             QString("Let you pick the graphics card option, AI tools and workspace style"),
                             QString("Install the program and add shortcuts")})
        v->addWidget(row(Mark::Ok, "", s));
    v->addStretch();
    return w;
}

// The first page when a copy is already on this PC.
QWidget* SetupWindow::pageInstalled()
{
    QVBoxLayout* v;
    const QString mine = setupVersion(), theirs = m_existing.version.isEmpty() ? QString("An earlier version") : "Version " + m_existing.version;
    QWidget* w = page(m_found == Found::Newer ? "A newer version is already installed"
                      : m_found == Found::Same ? "PhotoEditorPlus is already installed" : "Update PhotoEditorPlus", QString(), &v);
    v->addWidget(label(QString("%1 is installed in %2.").arg(theirs, QDir::toNativeSeparators(m_existing.dir)), 14));
    if (m_found == Found::Newer) {
        v->addWidget(label(QString("This installer has version %1, which is older, so nothing is changed.").arg(mine), 14));
        v->addSpacing(8);
        v->addWidget(label("To go back to the older version, first remove PhotoEditorPlus in Windows Settings > Apps, then run this installer again.",
                           13, false, kDim));
        v->addStretch();
        return w;
    }
    v->addWidget(label(m_found == Found::Same ? QString("This installer has the same version. What would you like to do?")
                                              : QString("This installer has version %1. What would you like to do?").arg(mine), 14));
    v->addSpacing(12);
    m_actionGroup = new QButtonGroup(this);
    auto add = [&](Action a, const QString& title, const QString& text) {
        auto* c = new Card(title, text);
        c->setMinimumHeight(84);
        m_actionGroup->addButton(c, int(a));
        v->addWidget(c);
        v->addSpacing(2);
        return c;
    };
    if (m_found == Found::Older)
        add(Action::Update, "Update to version " + mine, "Starts right away. Your settings, AI tools, brushes, presets and workspace style stay as they are.");
    else
        add(Action::Repair, "Repair", "Installs all program files again. Your settings, AI tools, brushes, presets and workspace style stay as they are.");
    add(Action::Change, "Change AI tools and options", QString("Goes through the setup pages again, with your current choices filled in%1.")
                                                           .arg(m_found == Found::Older ? ", and updates the program" : ""));
    add(Action::Remove, "Uninstall", "Removes PhotoEditorPlus from this PC. The next page asks what to do with your settings.");
    if (runsFrom(m_existing.dir)) {
        for (Action a : {Action::Update, Action::Repair, Action::Change})
            if (QAbstractButton* c = m_actionGroup->button(int(a)))
                c->setEnabled(false);
        v->addWidget(label("To repair or change it, run the installer you downloaded.", 12, false, kDim));
    }
    connect(m_actionGroup, &QButtonGroup::idClicked, this, [this](int id) {
        pick(Action(id));
        go(0);
    });
    v->addStretch();
    return w;
}

// Which steps the list on the left shows, and what the working step is called.
void SetupWindow::pick(Action a)
{
    m_action = a;
    if (m_actionGroup && m_actionGroup->button(int(a)))
        m_actionGroup->button(int(a))->setChecked(true);
    const bool update = m_found == Found::Older;
    m_stepNames[PProgress] = a == Action::Remove ? "Removing" : a == Action::Repair ? "Repairing" : update ? "Updating" : "Installing";
    m_progressHead->setText(m_stepNames[PProgress] + " PhotoEditorPlus");
    for (int i = PCheck; i <= PStyle; ++i)
        m_steps[i]->setVisible(a == Action::Change);
    m_steps[PAgreement]->setVisible(a != Action::Remove && needsAgreement());
}

// A new install always asks. A copy on this PC whose owner agreed already is updated or repaired without asking again.
bool SetupWindow::needsAgreement() const
{
    return !m_existing.found || !agreedBefore();
}

bool SetupWindow::agreed() const
{
    return m_agree->isChecked() && m_adult->isChecked();
}

QWidget* SetupWindow::pageAgreement()
{
    QVBoxLayout* v;
    QWidget* w = page("User agreement", "Please read this. Setup installs nothing until you have agreed.", &v);
    // The first line is the title (the page has its own), lines like "1. ..." are headings, lines with "- " a list.
    QString html;
    for (const QString& line : agreementText().split('\n', Qt::SkipEmptyParts).mid(1)) {
        const QString t = line.toHtmlEscaped();
        if (line[0].isDigit() && line.mid(1, 2) == ". ")
            html += "<p style='margin:12px 0 3px 0; font-weight:600'>" + t + "</p>";
        else if (line.startsWith("- "))
            html += "<p style='margin:0 0 3px 14px'>&bull; " + t.mid(2) + "</p>";
        else
            html += "<p style='margin:0 0 6px 0'>" + t + "</p>";
    }
    auto* text = new QTextBrowser;
    text->setStyleSheet(QString("QTextBrowser { background:%1; border:1px solid %2; border-radius:6px; padding:4px 2px 4px 10px; }"
                                "QScrollBar:vertical { background:transparent; width:12px; margin:0; }"
                                "QScrollBar::handle:vertical { background:%3; border-radius:4px; min-height:30px; margin:2px; }"
                                "QScrollBar::handle:vertical:hover { background:%4; }"
                                "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }"
                                "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background:none; }")
                            .arg(kCard.name(), kBorder.name(), kDim.darker(150).name(), kDim.name()));
    text->setHtml(html);
    v->addWidget(text, 1);
    v->addSpacing(4);
    m_agree = new QCheckBox("I have read this agreement and I agree to it. I am responsible for how I use the program.");
    m_adult = new QCheckBox("I am at least 18 years old.");
    for (QCheckBox* b : {m_agree, m_adult}) {
        v->addWidget(b);
        connect(b, &QCheckBox::toggled, this, [this] {
            if (m_stack->currentIndex() == PAgreement)
                m_next->setEnabled(agreed());
        });
    }
    return w;
}

QWidget* SetupWindow::pageCheck()
{
    QVBoxLayout* v;
    QWidget* w = page("System check", "What setup found on this PC, and what it recommends.", &v);
    auto* box = new QWidget;
    m_checkRows = new QVBoxLayout(box);
    m_checkRows->setContentsMargins(0, 0, 0, 0);
    m_checkRows->setSpacing(0);
    m_checkRows->addWidget(label("Checking your PC…", 13, false, kDim));
    v->addWidget(box);
    v->addSpacing(6);
    m_checkVerdict = label("", 13, true);
    v->addWidget(m_checkVerdict);
    m_recommend = label("", 13, false, kDim);
    v->addWidget(m_recommend);
    v->addStretch();
    return w;
}

QWidget* SetupWindow::pageOptions()
{
    QVBoxLayout* v;
    QWidget* w = page("Options", "Where to install, and the settings recommended for this PC.", &v);
    v->addWidget(label("Install folder", 13, true));
    auto* h = new QHBoxLayout;
    m_dir = new QLineEdit(QDir::toNativeSeparators(m_existing.found ? m_existing.dir : defaultInstallDir()));
    auto* browse = new QPushButton("Browse…");
    h->addWidget(m_dir, 1);
    h->addWidget(browse);
    v->addLayout(h);
    m_dirNote = label("", 12, false, kDim);
    v->addWidget(m_dirNote);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, "Install folder", m_dir->text());
        if (!d.isEmpty())
            m_dir->setText(QDir::toNativeSeparators(d.endsWith("PhotoEditorPlus") ? d : d + "/PhotoEditorPlus"));
    });
    connect(m_dir, &QLineEdit::textChanged, this, [this] { updateDiskRow(); });
    if (m_existing.found) {
        m_dir->setEnabled(false);
        browse->setEnabled(false);
    }

    m_desktop = new QCheckBox("Add a desktop shortcut");
    m_desktop->setChecked(!m_existing.found || hasDesktopShortcut());
    m_openWith = new QCheckBox("Add PhotoEditorPlus to \"Open with\" for pictures (PNG, JPEG, PSD, TIFF…)");
    m_openWith->setChecked(!m_existing.found || hasOpenWith());
    v->addSpacing(6);
    v->addWidget(m_desktop);
    v->addWidget(m_openWith);

    v->addSpacing(14);
    v->addWidget(label("Graphics card", 13, true));
    m_graphics = new QComboBox;
    m_graphics->addItems({"Automatic", "DirectX 11", "DirectX 12", "Vulkan", "OpenGL", "Off (processor only)"});
    m_graphics->setFixedWidth(320);
    v->addWidget(m_graphics);
    m_graphicsNote = label("", 12, false, kDim);
    v->addWidget(m_graphicsNote);

    v->addSpacing(10);
    v->addWidget(label("Memory PhotoEditorPlus may use", 13, true));
    auto* mh = new QHBoxLayout;
    m_memory = new QSlider(Qt::Horizontal);
    m_memory->setRange(30, 90);
    m_memory->setFixedWidth(320);
    m_memoryValue = label("", 13);
    m_memoryValue->setWordWrap(false);
    mh->addWidget(m_memory);
    mh->addSpacing(10);
    mh->addWidget(m_memoryValue, 1);
    v->addLayout(mh);
    connect(m_memory, &QSlider::valueChanged, this, [this](int pct) {
        m_memoryValue->setText(QString("%1%  (%2 of %3)").arg(pct).arg(mb(m_info.ramMB * pct / 100), mb(m_info.ramMB)));
    });
    connect(m_memory, &QSlider::sliderMoved, this, [this] { m_settingsTouched = true; });
    connect(m_graphics, qOverload<int>(&QComboBox::activated), this, [this] { m_settingsTouched = true; });
    v->addStretch();
    return w;
}

// The CUDA engine's download, without the parts that are here already.
static qint64 cudaMB()
{
    return AiPackInstaller().bytesToDownload({"cuda"}) / (1024 * 1024);
}

QWidget* SetupWindow::pageAi()
{
    QVBoxLayout* v;
    QWidget* w = page("AI tools (optional)",
                      "These tools run on this PC only; nothing you edit is sent anywhere. Setup downloads the models for the "
                      "tier you pick. You can add or change them later.",
                      &v);
    // The choices on the left, what the picked one gives and needs on the right.
    auto* cols = new QHBoxLayout;
    cols->setSpacing(16);
    auto* list = new QVBoxLayout;
    list->setSpacing(8);
    m_aiGroup = new QButtonGroup(this);
    auto add = [&](const QString& title, int id) {
        auto* c = new Card(title, QString());
        c->setFixedSize(280, 46);
        m_aiGroup->addButton(c, id);
        list->addWidget(c);
        m_aiCards << c;
    };
    add("No AI tools", 0);
    const QList<AiTier>& tiers = aiTiers();
    for (int i = 0; i < tiers.size(); ++i)
        add(QString("Tier %1 · %2").arg(i).arg(tiers[i].name), i + 1);
    m_aiGroup->button(0)->setChecked(true);
    list->addStretch();
    cols->addLayout(list);
    m_aiDetail = label("", 13);
    m_aiDetail->setTextFormat(Qt::RichText);
    m_aiDetail->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_aiDetail->setStyleSheet(QString("color:%1; font-size:13px; background:%2; border:1px solid %3; border-radius:8px; padding:12px 14px;")
                                  .arg(kText.name(), kCard.name(), kBorder.name()));
    m_aiDetail->setFixedWidth(372); // (its height: updateAiCards)
    cols->addWidget(m_aiDetail);
    v->addLayout(cols);
    v->addSpacing(4);
    connect(m_aiGroup, &QButtonGroup::idClicked, this, [this] {
        m_aiTouched = true;
        updateAiCards();
    });
    m_aiCuda = new QCheckBox(QString("Also install the CUDA engine for NVIDIA cards (%1)")
                                   .arg(cudaMB() > 0 ? mb(cudaMB()) + " download" : QString("already on this PC")));
    m_aiCuda->setVisible(false);
    connect(m_aiCuda, &QCheckBox::toggled, this, [this] { updateAiCards(); });
    connect(m_aiCuda, &QCheckBox::clicked, this, [this] { m_aiTouched = true; });
    v->addWidget(m_aiCuda);
    // One or several image models; the editor then lets the person choose for each job.
    m_aiImages = new QWidget;
    auto* images = new QHBoxLayout(m_aiImages);
    images->setContentsMargins(0, 0, 0, 0);
    images->setSpacing(18);
    images->addWidget(label("Image models:", 13));
    for (const AiCatalog::Pack& p : AiCatalog::packs()) {
        if (p.choice.isEmpty() || !p.terms.isEmpty() || std::any_of(m_aiImageBoxes.begin(), m_aiImageBoxes.end(), [&p](QCheckBox* b) { return b->property("choice") == p.choice; }))
            continue;
        auto* box = new QCheckBox(p.choice);
        box->setProperty("choice", p.choice);
        box->setToolTip(p.description);
        box->setChecked(!p.extra);
        connect(box, &QCheckBox::toggled, this, [this] { updateAiCards(); });
        connect(box, &QCheckBox::clicked, this, [this] { m_aiImagesTouched = true; });
        images->addWidget(box);
        m_aiImageBoxes << box;
    }
    images->addStretch();
    m_aiImages->setVisible(false);
    v->addWidget(m_aiImages);
    m_aiShowAll = new QCheckBox("Show tiers this PC isn't strong enough for");
    v->addWidget(m_aiShowAll);
    m_aiNote = label("", 12, false, kDim);
    m_aiNote->setWordWrap(true);
    v->addWidget(m_aiNote);
    connect(m_aiShowAll, &QCheckBox::toggled, this, [this](bool on) {
        if (on && ask(this, "Tiers above this PC",
                      "These tiers need more graphics memory or main memory than this PC has.\n\n"
                      "If you pick one, the AI tools may run very slowly, run out of memory or make the app "
                      "unstable. Show them anyway?",
                      QMessageBox::Yes | QMessageBox::No, QMessageBox::Warning) != QMessageBox::Yes) {
            QSignalBlocker b(m_aiShowAll);
            m_aiShowAll->setChecked(false);
        }
        updateAiCards();
    });
    v->addStretch();
    return w;
}

QWidget* SetupWindow::pageStyle()
{
    QVBoxLayout* v;
    QWidget* w = page("Workspace style",
                      "How the window, panels and shortcuts are laid out. You can change it later in Preferences.", &v);
    m_styleGroup = new QButtonGroup(this);
    auto* grid = new QGridLayout;
    grid->setSpacing(12);
    struct S { const char* name; const char* text; };
    const S styles[] = {{"Standard", "Today's PhotoEditorPlus layout and shortcuts."},
                        {"GIMP style", "GIMP-like layout, menus and shortcuts."},
                        {"Krita style", "Krita-like dockers, pop-up palette and shortcuts."},
                        {"Affinity style", "Affinity Photo-like studio panels and shortcuts."},
                        {"Paint.NET style", "Paint.NET's simpler layout with floating windows."}};
    // An update keeps the style chosen before.
    const QSettings app(QSettings::NativeFormat, QSettings::UserScope, "PhotoEditorPlus", "PhotoEditorPlus");
    const int current = std::clamp(app.value("prefs/uiStyle", app.value("setup/uiStyle", 0)).toInt(), 0, 4);
    for (int i = 0; i < 5; ++i) {
        auto* c = new Card(styles[i].name, styles[i].text);
        if (i == 0)
            c->setBadge("Default", kAccent);
        else if (i == current)
            c->setBadge("Current", kDim);
        c->setChecked(i == current);
        m_styleGroup->addButton(c, i);
        grid->addWidget(c, i / 2, i % 2);
    }
    connect(m_styleGroup, &QButtonGroup::idClicked, this, [this] { m_styleTouched = true; });
    v->addLayout(grid);
    v->addStretch();
    return w;
}

QWidget* SetupWindow::pageProgress()
{
    QVBoxLayout* v;
    QWidget* w = page(m_mode == Mode::Uninstall ? "Removing PhotoEditorPlus" : "Installing PhotoEditorPlus", "", &v);
    m_progressHead = qobject_cast<QLabel*>(v->itemAt(0)->widget());
    m_progressTitle = label("Preparing…", 13, false, kDim);
    m_bar = new QProgressBar;
    m_bar->setTextVisible(false);
    m_bar->setRange(0, 100);
    m_bar->setFixedHeight(8);
    m_progressFile = label("", 12, false, kDim);
    m_progressFile->setWordWrap(false);
    m_progressFile->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); // (long file names never widen the page)
    v->addSpacing(30);
    v->addWidget(m_progressTitle);
    v->addWidget(m_bar);
    v->addWidget(m_progressFile);
    v->addStretch();
    return w;
}

QWidget* SetupWindow::pageDone()
{
    QVBoxLayout* v;
    QWidget* w = page("", "", &v);
    m_doneTitle = qobject_cast<QLabel*>(v->itemAt(0)->widget());
    m_doneText = label("", 14);
    v->addWidget(m_doneText);
    v->addSpacing(10);
    m_launch = new QCheckBox("Start PhotoEditorPlus now");
    m_launch->setChecked(true);
    m_launch->setVisible(m_mode == Mode::Install);
    v->addWidget(m_launch);
    v->addStretch();
    return w;
}

QWidget* SetupWindow::pageUninstall()
{
    QVBoxLayout* v;
    QWidget* w = page("Remove PhotoEditorPlus", "", &v);
    v->addWidget(label("PhotoEditorPlus will be removed from " + QDir::toNativeSeparators(m_uninstallDir) +
                           ", with its shortcuts and \"Open with\" entries. Your pictures and documents are not touched.",
                       14));
    v->addSpacing(12);
    m_removeSettings = new QCheckBox("Also remove my settings, presets, workspaces and recovery files");
    v->addWidget(m_removeSettings);
    v->addWidget(label("Leave this off to keep them for a later install.", 12, false, kDim));
    const qint64 ai = aiDataSize();
    if (ai > 0) {
        v->addSpacing(8);
        m_removeModels = new QCheckBox(QString("Also remove the downloaded AI models and engines (%1)").arg(mb(ai / (1024 * 1024))));
        v->addWidget(m_removeModels);
        v->addWidget(label("Leave this off to keep them: a later install with AI tools won't download them again.", 12, false, kDim));
    }
    v->addStretch();
    return w;
}

void SetupWindow::go(int index)
{
    m_stack->setCurrentIndex(index);
    m_visited << index;
    for (int i = 0; i < m_steps.size(); ++i) {
        const bool cur = i == index, past = i < index;
        m_steps[i]->setText((past ? QString::fromUtf8("\u2713  ") : cur ? QString::fromUtf8("\u25CF  ") : QString("     ")) +
                            m_stepNames[i]);
        m_steps[i]->setStyleSheet(QString("color:%1; font-size:13px; %2 background:transparent;")
                                      .arg((cur ? kText : past ? kOk : kDim).name(), cur ? "font-weight:600;" : ""));
    }
    const int last = m_stack->count() - 1;
    const bool progress = index == last - 1;
    m_back->setVisible(index > 0 && !progress && index != last);
    m_cancel->setVisible(index != last);
    m_cancel->setEnabled(!progress);
    m_next->setEnabled(!progress);
    if (m_mode == Mode::Uninstall) {
        m_next->setText(index == 0 ? "Remove" : "Close");
        return;
    }
    switch (index) {
    case PWelcome:
        m_next->setText(!m_existing.found             ? "Start"
                        : m_found == Found::Newer     ? "Finish"
                        : m_action == Action::Update  ? "Update"
                        : m_action == Action::Repair  ? "Repair"
                        : m_action == Action::Remove  ? "Uninstall"
                                                      : "Next");
        if (m_found == Found::Newer) { // nothing to do but close
            m_cancel->setVisible(false);
            for (int i = PAgreement; i < m_steps.size(); ++i)
                m_steps[i]->setVisible(false);
        }
        break;
    case PAgreement:
        m_next->setText(m_action == Action::Update ? "Agree and Update" : m_action == Action::Repair ? "Agree and Repair" : "Agree and Continue");
        m_next->setEnabled(agreed());
        break;
    case PStyle: m_next->setText(m_found == Found::Older ? "Update" : "Install"); break;
    case PDone: m_next->setText("Finish"); break;
    default: m_next->setText("Next"); break;
    }
    if (index == PCheck && !m_checked)
        QTimer::singleShot(60, this, [this] { runCheck(); });
}

void SetupWindow::next()
{
    const int i = m_stack->currentIndex(), last = m_stack->count() - 1;
    if (i == last) {
        if (m_mode == Mode::Install && m_launch->isChecked())
            QProcess::startDetached(options().dir + "/PhotoEditorPlus.exe", {}, options().dir);
        m_finished = true;
        close();
        return;
    }
    if (m_mode == Mode::Uninstall) {
        startUninstall();
        return;
    }
    if (i == PWelcome && m_existing.found) {
        if (m_found == Found::Newer) {
            m_finished = true;
            close();
            return;
        }
        if (m_action == Action::Remove) {
            startRemove();
            return;
        }
        if (m_action != Action::Change) {
            startDirect(m_action);
            return;
        }
        if (!needsAgreement()) {
            go(PCheck);
            return;
        }
    }
    if (i == PAgreement) {
        if (!agreed())
            return;
        if (m_action == Action::Update || m_action == Action::Repair) {
            startDirect(m_action);
            return;
        }
    }
    if (i == PCheck && !m_checked)
        return;
    if (i == POptions) {
        const QString dir = QDir::fromNativeSeparators(m_dir->text().trimmed());
        if (dir.isEmpty() || !QDir::isAbsolutePath(dir)) {
            ask(this, "Install folder", "Please choose a full folder path.", QMessageBox::Ok, QMessageBox::Warning);
            return;
        }
        if (!folderFine(dir))
            return;
    }
    if (i == PStyle) {
        startInstall();
        return;
    }
    go(i + 1);
}

// Can setup write to this folder, and does everything fit on its drive? (Says what's wrong.)
bool SetupWindow::folderFine(const QString& dir)
{
    if (!writable(dir)) {
        ask(this, "Install folder",
            "Setup can't write to " + QDir::toNativeSeparators(dir) +
                " without administrator rights. Please pick a folder in your own user folder (the suggested one works).",
            QMessageBox::Ok, QMessageBox::Warning);
        return false;
    }
    const qint64 need = sourceSize() / (1024 * 1024) + 50, free = diskFreeMB(dir);
    if (free >= 0 && free < need) {
        ask(this, "Not enough space",
            QString("This needs %1 and the drive has %2 free.").arg(mb(need), mb(free)), QMessageBox::Ok,
            QMessageBox::Warning);
        return false;
    }
    return true;
}

// Update or repair without questions: everything stays the way this copy was set up.
void SetupWindow::startDirect(Action a)
{
    if (needsAgreement() && !agreed()) {
        pick(a);
        go(PAgreement);
        return;
    }
    if (!folderFine(m_existing.dir))
        return;
    pick(a);
    Options o;
    o.dir = m_existing.dir;
    o.desktopShortcut = hasDesktopShortcut();
    o.openWith = hasOpenWith();
    o.writeSettings = false;
    o.aiTier = installedAiTier(o.dir);
    if (o.aiTier > 0) {
        // No new downloads, only what the AI tools on this PC need to go on working: packs with some of their files
        // missing (a new version can need another file).
        for (const AiCatalog::Pack& p : AiCatalog::packs()) {
            if (p.isEngine() || p.bundled || p.old || AiCatalog::packInstalled(p.id))
                continue;
            const QString dir = AiCatalog::packDir(p.id);
            if (std::any_of(p.files.begin(), p.files.end(), [&dir](const AiCatalog::PackFile& f) { return QFile::exists(dir + "/" + f.name); }))
                o.aiPacks << p.id;
        }
        o.aiCuda = AiCatalog::engineIncomplete("cuda");
    }
    m_direct = o;
    startInstall();
}

void SetupWindow::updateNow()
{
    if (m_found != Found::Older || runsFrom(m_existing.dir))
        return;
    m_waitForApp = 15; // the editor is closing right now
    startDirect(Action::Update);
}

void SetupWindow::startRemove()
{
    if (runsFrom(m_existing.dir)) {
        // A program can't delete its own folder: go on from a temporary one.
        if (!relaunchForUninstall(m_existing.dir)) {
            ask(this, "Remove PhotoEditorPlus", "Setup couldn't prepare the uninstall (temporary folder).", QMessageBox::Ok, QMessageBox::Warning);
            return;
        }
    } else {
        auto* w = new SetupWindow(Mode::Uninstall, m_existing);
        w->setAttribute(Qt::WA_DeleteOnClose);
        w->move(pos());
        w->show();
    }
    m_finished = true;
    close();
}

void SetupWindow::back()
{
    const int i = m_stack->currentIndex();
    if (i > 0)
        go(i == PCheck && !needsAgreement() ? int(PWelcome) : i - 1);
}

void SetupWindow::runCheck()
{
    m_next->setEnabled(false);
    m_back->setEnabled(false);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QApplication::processEvents();
    m_info = check();
    QApplication::restoreOverrideCursor();
    m_checked = true;
    m_back->setEnabled(true);
    m_next->setEnabled(true);
    showCheck();

    // Recommended settings on the Options page (or the ones already saved, when updating).
    const int rg = recommendedGraphics(m_info);
    for (int i = 0; i < m_graphics->count(); ++i)
        m_graphics->setItemText(i, m_graphics->itemText(i).remove("  (recommended)") + (i == rg ? "  (recommended)" : ""));
    const int savedG = savedSetting("prefs/gpuApi"), savedM = savedSetting("prefs/memoryPercent");
    m_graphics->setCurrentIndex(m_existing.found && savedG >= 0 ? savedG : rg);
    m_memory->setValue(m_existing.found && savedM > 0 ? savedM : recommendedMemoryPercent(m_info));
    m_graphicsNote->setText(graphicsReason(m_info) +
                            (m_existing.found && savedG >= 0 ? " Your current choice is kept unless you change it." : ""));
#ifdef Q_OS_WIN
    auto* model = m_graphics;
    const bool ok[6] = {true, m_info.d3d11, m_info.d3d12, m_info.vulkan, m_info.opengl, true};
    for (int i = 0; i < 6; ++i)
        if (!ok[i] && i != m_graphics->currentIndex())
            model->setItemData(i, 0, Qt::UserRole - 1); // (greyed out: not available on this PC)
#endif
    const int savedAi = m_existing.found ? installedAiTier(m_existing.dir) : savedSetting("setup/aiTier");
    if (!m_aiTouched && savedAi > 0 && m_aiGroup->button(savedAi))
        m_aiGroup->button(savedAi)->setChecked(true);
    // Updating a PC that has CUDA, also one that has only some of its parts: setup then completes it.
    if (!m_aiTouched && m_existing.found && (AiCatalog::engineInstalled("cuda") || AiCatalog::engineIncomplete("cuda")))
        m_aiCuda->setChecked(true);
    // An update starts from the image models that are on this PC.
    QStringList have;
    for (const AiCatalog::Pack& p : AiCatalog::packs())
        if (!p.choice.isEmpty() && AiCatalog::packInstalled(p.id))
            have << p.choice;
    if (!m_aiImagesTouched && m_existing.found && !have.isEmpty())
        for (QCheckBox* b : std::as_const(m_aiImageBoxes))
            b->setChecked(have.contains(b->property("choice").toString()));
    updateAiCards();
    updateDiskRow();
}

void SetupWindow::showCheck()
{
    while (QLayoutItem* it = m_checkRows->takeAt(0)) {
        delete it->widget();
        delete it;
    }
    const SystemInfo& s = m_info;
    using M = Mark;
    m_checkRows->addWidget(row(s.osOk ? M::Ok : M::Bad, "Windows", s.os + (s.osOk ? "" : "  (needs Windows 10 version 1809 or newer, 64-bit)")));
    m_checkRows->addWidget(row(s.threads >= 4 ? M::Ok : M::Warn, "Processor",
                               QString("%1  (%2 threads)").arg(s.cpu).arg(s.threads)));
    m_checkRows->addWidget(row(s.ramMB >= 8 * 1024 ? M::Ok : s.ramMB >= 4 * 1024 ? M::Warn : M::Bad, "Memory",
                               mb(s.ramMB) + (s.ramMB < 8 * 1024 ? "  (8 GB or more recommended for big photos)" : "")));
    m_checkRows->addWidget(row(s.softwareGpu || s.gpu == "not found" ? M::Warn : M::Ok, "Graphics card",
                               s.gpu + (s.softwareGpu ? "  (software only, no graphics card)" : "")));
    m_checkRows->addWidget(row(s.vramMB >= 2048 ? M::Ok : M::Warn, "Graphics memory",
                               s.vramMB > 0 ? mb(s.vramMB) : QString("shares main memory")));
    auto api = [&](bool on, const QString& n) {
        m_checkRows->addWidget(row(on ? M::Ok : M::Warn, n, on ? "Supported" : "Unsupported"));
    };
#ifdef Q_OS_WIN
    api(s.d3d11, "DirectX 11");
    api(s.d3d12, "DirectX 12");
#endif
    api(s.vulkan, "Vulkan");
    api(s.opengl, "OpenGL");
    QLabel* disk = nullptr;
    const qint64 free = diskFreeMB(QDir::fromNativeSeparators(m_dir->text().trimmed())), need = sourceSize() / (1024 * 1024) + 50;
    m_checkRows->addWidget(row(free < 0 ? M::Wait : free >= need ? M::Ok : M::Bad, "Free disk space", "", &disk));
    m_diskValue = disk;
    const bool blocker = !s.osOk || (s.ramMB > 0 && s.ramMB < 4 * 1024);
    m_checkVerdict->setText(blocker ? "This PC is below what PhotoEditorPlus needs; it may not run well."
                                    : "This PC can run PhotoEditorPlus.");
    m_checkVerdict->setStyleSheet(QString("color:%1; font-size:14px; font-weight:600;").arg((blocker ? kWarn : kOk).name()));
    m_recommend->setText(QString("Recommended: graphics card option \"%1\", memory use %2%. You can change both on the next page.")
                             .arg(m_graphics->itemText(recommendedGraphics(s)).remove("  (recommended)"))
                             .arg(recommendedMemoryPercent(s)));
}

void SetupWindow::updateDiskRow()
{
    if (!m_dir)
        return;
    const QString dir = QDir::fromNativeSeparators(m_dir->text().trimmed());
    const qint64 free = diskFreeMB(dir), need = sourceSize() / (1024 * 1024) + 50;
    const QString text = QString("%1 free, %2 needed").arg(mb(free), mb(need));
    if (m_diskValue)
        m_diskValue->setText(text);
    m_dirNote->setText(text + (m_existing.found ? "  ·  the installed copy is updated in place" : ""));
}

// What a tier gives and needs, for the box beside the list (null = no AI tools).
static QString aiDetail(const AiTier* t)
{
    auto section = [](const QString& title, const QStringList& points) {
        QString s = QString("<table cellspacing='0' cellpadding='0'><tr><td style='color:%1; padding:0 0 5px 0'>%2</td></tr></table>"
                            "<table cellspacing='0' cellpadding='0'>").arg(kDim.name(), title);
        for (const QString& p : points)
            s += QString("<tr><td style='color:%1; padding:0 8px 5px 0'>&bull;</td><td style='padding:0 0 5px 0'>%2</td></tr>")
                     .arg(kAccent.name(), p.toHtmlEscaped());
        return s + "</table>";
    };
    if (!t)
        return section("What you get", {"Just the editor: no AI helper, no AI engine and no models",
                                        "You can add AI tools later: run setup again and pick \"Change AI tools and options\""});
    const QString gap = "<p style='margin:0; font-size:6px'>&nbsp;</p>";
    return section("What you get", t->tools) + gap + section("What it needs", t->needs);
}

QStringList SetupWindow::aiPacks() const
{
    const int pick = m_aiGroup->checkedId();
    if (pick <= 0)
        return {};
    QStringList ids = AiCatalog::tierPacks(pick - 1);
    for (const QString& id : AiCatalog::imageModelPacks(pick - 1)) {
        const QString name = AiCatalog::findPack(id)->choice;
        for (const QCheckBox* b : m_aiImageBoxes)
            if (b->property("choice") == name) {
                ids.removeAll(id);
                if (b->isChecked())
                    ids << id;
            }
    }
    return ids;
}

void SetupWindow::updateAiCards()
{
    const bool all = m_aiShowAll->isChecked();
    const QList<AiTier>& tiers = aiTiers();
    int best = -1;
    for (int i = 0; i < tiers.size(); ++i)
        if (m_checked && tierFits(m_info, tiers[i]))
            best = i;
    for (int i = 0; i < tiers.size(); ++i) {
        auto* c = static_cast<Card*>(m_aiCards[i + 1]);
        const bool fits = m_checked && tierFits(m_info, tiers[i]);
        c->setBadge(!m_checked ? QString() : i == best ? QString("Recommended") : fits ? QString("Fits this PC") : QString("Too much for this PC"),
                    fits ? kOk : kWarn);
        c->setVisible(fits || all || c->isChecked());
    }
    const int pick = m_aiGroup->checkedId();
    // The box is as high as the longest tier needs, so nothing below it jumps when picking.
    int high = 0;
    for (const AiTier& t : tiers) {
        m_aiDetail->setText(aiDetail(&t));
        high = std::max(high, m_aiDetail->heightForWidth(m_aiDetail->width()));
    }
    m_aiDetail->setText(aiDetail(pick > 0 ? &tiers[pick - 1] : nullptr));
    m_aiDetail->setFixedHeight(high);
    const bool nvidia = m_checked && isNvidia(m_info) && !m_info.softwareGpu;
    m_aiCuda->setVisible(nvidia && pick >= 2); // GPU tiers only
    const QStringList images = pick > 0 ? AiCatalog::imageModelPacks(pick - 1) : QStringList();
    m_aiImages->setVisible(!images.isEmpty());
    for (QCheckBox* b : std::as_const(m_aiImageBoxes))
        for (const QString& id : images)
            if (const AiCatalog::Pack* p = AiCatalog::findPack(id); b->property("choice") == p->choice)
                b->setText(QString("%1 (%2)").arg(p->choice, mb(p->totalSize() / (1024 * 1024))));
    QString note;
    if (pick > 0) {
        const AiTier& t = tiers[pick - 1];
        const QStringList ids = aiPacks();
        qint64 size = 0;
        bool edits = false;
        QStringList big;
        for (const QString& id : ids) {
            const AiCatalog::Pack* p = AiCatalog::findPack(id);
            size += p->totalSize();
            if (images.contains(id) && m_checked && (m_info.ramMB < p->minRamMB - 512 || m_info.vramMB < p->minVramMB - 512))
                big << p->choice;
            for (const AiCatalog::Model& m : AiCatalog::models())
                edits = edits || (m.pack == id && m.task == AiCatalog::kEdit);
        }
        note = QString("Setup will download %1 after installing.").arg(mb(size / (1024 * 1024) + (wantsCuda() ? cudaMB() : 0)));
        if (!images.isEmpty() && !edits)
            note += " Describe a Change needs FLUX.2 or Qwen.";
        if (!big.isEmpty() && tierFits(m_info, t))
            note += QString(" %1 needs more memory than this PC has.").arg(big.join(" and "));
        if (m_existing.found && aiDataSize() > 0)
            note += " Packs already on this PC are kept and not downloaded again.";
        if (m_checked && !tierFits(m_info, t))
            note += " This tier is more than this PC has: AI tools may be slow or fail.";
    } else if (m_checked && best >= 0) {
        note = QString("This PC can run every tier up to Tier %1.").arg(best);
    }
    m_aiNote->setText(note);
}

QString SetupWindow::layoutProblem()
{
    // The fullest state of the pages: a strong NVIDIA PC, so every AI tier and the CUDA choice show.
    m_info.ramMB = 64 * 1024;
    m_info.vramMB = 24 * 1024;
    m_info.gpu = "NVIDIA GeForce RTX";
    m_info.softwareGpu = false;
    m_checked = true;
    showCheck();
    updateDiskRow();
    go(PAi);
    const QString shots = qEnvironmentVariable("PEP_SETUP_SHOTS"); // folder for a picture of every state
    auto shoot = [&](const QString& name) {
        QApplication::processEvents(); // new texts change the layout
        if (!shots.isEmpty() && QDir().mkpath(shots))
            grab().save(shots + "/" + name + ".png");
    };
    QStringList problems;
    for (QAbstractButton* b : m_aiGroup->buttons()) {
        b->setChecked(true);
        updateAiCards();
        layout()->activate();
        const int need = std::max(layout()->totalMinimumSize().height(), layout()->totalMinimumHeightForWidth(width()));
        if (m_aiDetail->heightForWidth(m_aiDetail->width()) > m_aiDetail->height())
            problems << QString("AI choice %1 is cut off").arg(m_aiGroup->id(b));
        if (m_aiImages->isVisible() && m_aiImages->sizeHint().width() > m_aiImages->width())
            problems << QString("the image models need %1 of %2 px").arg(m_aiImages->sizeHint().width()).arg(m_aiImages->width());
        if (need > height())
            problems << QString("AI choice %1 needs %2 of %3 px").arg(m_aiGroup->id(b)).arg(need).arg(height());
        shoot(QString("ai-%1").arg(m_aiGroup->id(b)));
    }
    m_aiCuda->setChecked(true);
    m_aiGroup->button(int(aiTiers().size()))->setChecked(true);
    for (QCheckBox* b : std::as_const(m_aiImageBoxes)) // each choice counts, alone and with the others
        for (const bool on : {false, true}) {
            b->setChecked(on);
            const QStringList ids = options().aiPacks;
            const bool there = std::any_of(ids.begin(), ids.end(), [b](const QString& id) { return AiCatalog::findPack(id)->choice == b->property("choice"); });
            if (there != on)
                problems << b->property("choice").toString() + " can't be chosen by itself";
        }
    updateAiCards();
    shoot("ai-all-images");
    for (int i = PAgreement; i <= PDone; ++i) {
        go(i);
        if (!options().aiCuda)
            problems << QString("the CUDA choice is lost on page %1").arg(i);
        shoot(QString("page-%1").arg(i));
    }
    return problems.join("; ");
}

QString SetupWindow::installedProblem(const QString& shot)
{
    QStringList problems;
    QApplication::processEvents();
    if (!shot.isEmpty())
        grab().save(shot);
    layout()->activate();
    const int need = std::max(layout()->totalMinimumSize().height(), layout()->totalMinimumHeightForWidth(width()));
    if (need > height())
        problems << QString("needs %1 of %2 px").arg(need).arg(height());
    auto offers = [this](Action a) { return m_actionGroup && m_actionGroup->button(int(a)); };
    const bool open = m_found == Found::Older || m_found == Found::Same;
    if (offers(Action::Update) != (m_found == Found::Older) || offers(Action::Repair) != (m_found == Found::Same) || offers(Action::Remove) != open)
        problems << "offers the wrong things";
    if (m_next->text() != (m_found == Found::Older ? "Update" : m_found == Found::Same ? "Repair" : "Finish"))
        problems << "the button says " + m_next->text();
    if (m_cancel->isVisible() != open)
        problems << "Cancel is wrong";
    return problems.join("; ");
}

QString SetupWindow::agreementProblem(const QString& shot)
{
    QStringList problems;
    if (agreementText().size() < 1000)
        problems << "the text is missing";
    if (m_existing.found) {
        next(); // Update or Repair
    } else {
        go(PWelcome);
        next();
    }
    QApplication::processEvents();
    if (!shot.isEmpty())
        grab().save(shot);
    auto held = [&](const QString& when) {
        if (m_stack->currentIndex() != PAgreement || m_next->isEnabled())
            problems << "it can be passed with " + when;
        next();
        startInstall();
        if (m_stack->currentIndex() != PAgreement || m_busy || agreedBefore())
            problems << "setup went on with " + when;
    };
    if (m_agree->isChecked() || m_adult->isChecked())
        problems << "a box is ticked from the start";
    held("no box ticked");
    m_agree->setChecked(true);
    held("only the agreement ticked");
    m_agree->setChecked(false);
    m_adult->setChecked(true);
    held("only the age ticked");
    m_agree->setChecked(true);
    if (!m_next->isEnabled())
        problems << "it can't be passed with both ticked";
    if (!shot.isEmpty())
        grab().save(QString(shot).replace(".png", "-ticked.png"));
    if (!m_existing.found) {
        next();
        if (m_stack->currentIndex() != PCheck)
            problems << "it doesn't lead to the system check";
    }
    return problems.join("; ");
}

bool SetupWindow::waitsForAgreement() const
{
    return m_stack->currentIndex() == PAgreement && !m_busy;
}

QString SetupWindow::tryAction(Action a, const QString& shot)
{
    const bool ask = needsAgreement();
    m_visited.clear();
    pick(a);
    next();
    if (ask) {
        m_agree->setChecked(true);
        m_adult->setChecked(true);
        next();
    }
    for (int i = 0; i < 3000 && m_stack->currentIndex() != PDone; ++i) { // (5 minutes)
        QApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(50);
    }
    QApplication::processEvents();
    if (!shot.isEmpty())
        grab().save(shot);
    if (m_visited != (ask ? QList<int>{PAgreement, PProgress, PDone} : QList<int>{PProgress, PDone}))
        return "went through other pages";
    return m_ok ? QString() : m_doneText->text();
}

// Not isVisible(): that is false as soon as another page is shown, and the choice was lost when the installing began.
bool SetupWindow::wantsCuda() const
{
    return !m_aiCuda->isHidden() && m_aiCuda->isChecked();
}

Options SetupWindow::options() const
{
    if (!m_direct.dir.isEmpty())
        return m_direct;
    Options o;
    o.dir = m_dir ? QDir::fromNativeSeparators(m_dir->text().trimmed()) : m_uninstallDir;
    if (m_mode == Mode::Install) {
        o.desktopShortcut = m_desktop->isChecked();
        o.openWith = m_openWith->isChecked();
        o.graphics = m_graphics->currentIndex();
        o.memoryPercent = m_memory->value();
        o.aiTier = m_aiGroup->checkedId();
        o.aiPacks = aiPacks();
        o.aiCuda = o.aiTier > 0 && wantsCuda();
        o.uiStyle = m_styleGroup->checkedId();
        // When updating, the app's settings stay unless something was changed here.
        o.writeSettings = !m_existing.found || m_settingsTouched || m_aiTouched || m_styleTouched || savedSetting("prefs/gpuApi") < 0;
        o.writeAiSettings = !m_existing.found || m_aiTouched;
    }
    return o;
}

void SetupWindow::startInstall()
{
    if (needsAgreement() && !agreed()) { // whatever led here: nothing is installed without it
        m_direct = {};
        go(PAgreement);
        return;
    }
    const Options o = options();
    if (m_waitForApp > 0 && appRunning(o.dir)) {
        --m_waitForApp;
        QTimer::singleShot(1000, this, [this] { startInstall(); });
        return;
    }
    while (appRunning(o.dir)) {
        if (ask(this, "PhotoEditorPlus is open",
                "Please close PhotoEditorPlus (save your work first), then press Retry.",
                QMessageBox::Retry | QMessageBox::Cancel, QMessageBox::Warning) != QMessageBox::Retry) {
            m_direct = {};
            return;
        }
    }
    if (agreed())
        rememberAgreed();
    go(PProgress);
    m_busy = true;
    m_progressTitle->setText("Copying files…");
    auto* job = new InstallJob(o);
    auto* thread = new QThread(this);
    job->moveToThread(thread);
    connect(job, &InstallJob::progress, this, [this](int pct, const QString& what) {
        m_bar->setValue(pct);
        m_progressFile->setText(what);
    });
    connect(job, &InstallJob::copied, this, [this, job, thread](bool ok) {
        thread->quit();
        thread->wait();
        job->moveToThread(QThread::currentThread());
        QString err = job->error();
        if (ok) {
            m_progressTitle->setText("Finishing…");
            ok = job->finish(&err);
        }
        job->deleteLater();
        thread->deleteLater();
        const Options o = options();
        const bool direct = !m_direct.dir.isEmpty();
        if (ok && o.aiTier > 0 && (!direct || !o.aiPacks.isEmpty() || o.aiCuda)) {
            downloadAi(o);
            return;
        }
        m_busy = false;
        showDone(ok, err, direct && o.aiTier > 0 ? QString("Your AI tools are kept. Look for more AI models in Edit > Preferences > Local Models.")
                                                 : QString());
    });
    connect(thread, &QThread::started, job, &InstallJob::copyFiles);
    thread->start();
}

void SetupWindow::showDone(bool ok, const QString& err, const QString& aiNote)
{
    m_busy = false;
    m_ok = ok;
    m_doneTitle->setText(ok ? (m_action == Action::Repair ? "PhotoEditorPlus was repaired"
                               : m_found == Found::Older  ? "PhotoEditorPlus is up to date"
                                                          : "PhotoEditorPlus is ready")
                            : "Setup couldn't finish");
    m_doneText->setText(ok ? QString("Version %1 is installed in %2. You'll find it in the Start menu%3.%4")
                                 .arg(setupVersion(), QDir::toNativeSeparators(options().dir),
                                      options().desktopShortcut ? " and on the desktop" : "", aiNote.isEmpty() ? QString() : "\n\n" + aiNote)
                           : err + "\n\nNothing was removed: run setup again after fixing this.");
    m_launch->setVisible(ok);
    m_launch->setChecked(ok);
    go(PDone);
}

// Offline AI: hardware profile (with what the installed AI helper can load), then the chosen packs.
void SetupWindow::downloadAi(const Options& o)
{
    m_progressTitle->setText("Checking the AI engines…");
    m_progressTitle->repaint();
    if (!m_checked) { // (an update or repair skips the system check)
        m_info = check();
        m_checked = true;
    }
    m_bar->setValue(0);
    m_progressFile->clear();
    auto probe = [this, dir = o.dir] {
        QJsonObject engines;
        QProcess p;
        p.start(dir + "/PhotoEditorPlus.AIWorker.exe", {"--probe"});
        if (p.waitForFinished(60000))
            engines = QJsonDocument::fromJson(p.readAllStandardOutput().trimmed()).object();
        AiCatalog::writeHardwareProfile(hardwareProfile(m_info, engines));
        return engines;
    };
    probe();
    QStringList ids = o.aiPacks;
    if (o.aiCuda)
        ids << "cuda";
    auto* inst = new AiPackInstaller(this);
    m_progressTitle->setText("Downloading AI model packs…");
    m_cancel->setEnabled(true);
    m_cancel->setText("Skip");
    connect(m_cancel, &QPushButton::clicked, inst, &AiPackInstaller::cancel);
    connect(inst, &AiPackInstaller::progress, this, [this](const QString&, const QString& file, qint64 done, qint64 total) {
        m_bar->setValue(total > 0 ? int(done * 100 / total) : 0);
        m_progressFile->setText(QString("%1 of %2  ·  %3").arg(mb(done / (1024 * 1024)), mb(total / (1024 * 1024)), file));
    });
    connect(inst, &AiPackInstaller::finished, this, [this, inst, probe, cuda = o.aiCuda](bool ok, const QString& error) {
        inst->deleteLater();
        bool cudaStarts = true;
        if (ok && cuda) { // now that it's there: does it work with this card and driver?
            m_progressTitle->setText("Checking the CUDA engine…");
            m_progressTitle->repaint();
            cudaStarts = probe().value("cuda").toObject().value("ok").toBool();
        }
        m_cancel->setText("Cancel");
        QString note;
        if (ok)
            note = "The offline AI tools are ready. Find them in the AI menu and in the Object Selection and Remove tools. "
                   "Manage them in Edit > Preferences > Local Models."
                   + QString(cudaStarts ? "" : " CUDA was downloaded but couldn't start on this PC, so DirectML is used. A newer NVIDIA driver often helps.");
        else if (error == "Cancelled.")
            note = "The AI downloads were skipped. Add the packs later in Edit > Preferences > Local Models.";
        else
            note = "The AI packs couldn't be downloaded (" + error + "). The editor is installed; try again later in Edit > "
                   "Preferences > Local Models.";
        showDone(true, QString(), note);
    });
    inst->install(ids);
}

void SetupWindow::startUninstall()
{
    while (appRunning(m_uninstallDir)) {
        if (ask(this, "PhotoEditorPlus is open", "Please close PhotoEditorPlus, then press Retry.",
                QMessageBox::Retry | QMessageBox::Cancel, QMessageBox::Warning) != QMessageBox::Retry)
            return;
    }
    go(1);
    m_busy = true;
    m_progressTitle->setText("Removing files…");
    auto* job = new UninstallJob(m_uninstallDir, m_removeSettings->isChecked(), m_removeModels && m_removeModels->isChecked());
    auto* thread = new QThread(this);
    job->moveToThread(thread);
    connect(job, &UninstallJob::progress, this, [this](int pct, const QString& what) {
        m_bar->setValue(pct);
        m_progressFile->setText(what);
    });
    connect(job, &UninstallJob::done, this, [this, job, thread](bool ok, const QString& err) {
        thread->quit();
        thread->wait();
        job->deleteLater();
        thread->deleteLater();
        m_busy = false;
        m_doneTitle->setText(ok ? "PhotoEditorPlus was removed" : "Removing didn't finish");
        m_doneText->setText(ok ? (err.isEmpty() ? QString("Thanks for using PhotoEditorPlus.") : err) : err);
        go(2);
    });
    connect(thread, &QThread::started, job, &UninstallJob::run);
    thread->start();
}

void SetupWindow::closeEvent(QCloseEvent* e)
{
    if (m_busy) {
        e->ignore();
        return;
    }
    const bool done = m_finished || m_stack->currentIndex() == m_stack->count() - 1
                      || (m_existing.found && m_stack->currentIndex() == PWelcome); // (nothing started yet)
    if (!done && ask(this, "Cancel", m_mode == Mode::Install ? (m_existing.found ? "Stop setup? Nothing has been changed yet." : "Stop setup? Nothing has been installed yet.")
                                                            : "Keep PhotoEditorPlus installed?",
                     QMessageBox::Yes | QMessageBox::No) != QMessageBox::Yes) {
        e->ignore();
        return;
    }
    if (m_mode == Mode::Uninstall)
        scheduleSelfCleanup();
    e->accept();
}

void SetupWindow::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton && e->position().y() < 36)
        m_drag = e->globalPosition().toPoint() - frameGeometry().topLeft();
    else
        m_drag = {};
}

void SetupWindow::mouseMoveEvent(QMouseEvent* e)
{
    if (!m_drag.isNull() && (e->buttons() & Qt::LeftButton))
        move(e->globalPosition().toPoint() - m_drag);
}

void SetupWindow::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.fillRect(rect(), kBg);
    p.setPen(kBorder);
    p.drawRect(rect().adjusted(0, 0, -1, -1));
}

} // namespace Setup
