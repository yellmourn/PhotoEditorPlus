#include "OptionsBar.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>

OptionsBar::OptionsBar(QWidget* parent)
    : QToolBar("Options", parent)
{
    setObjectName("OptionsBar");
    setMovable(false);
    setFloatable(false);

    m_toolIcon = new QLabel(this);
    m_toolIcon->setFixedSize(26, 26);
    m_toolIcon->setAlignment(Qt::AlignCenter);
    addWidget(m_toolIcon);

    m_toolName = new QLabel(this);
    m_toolName->setStyleSheet("color: #e8e8e8; font-weight: 600; padding-right: 10px;");
    addWidget(m_toolName);
    addSeparator();

    m_stack = new QStackedWidget(this);
    m_zoomPage = buildZoomPage();
    m_eyedropperPage = buildEyedropperPage();
    m_placeholderPage = buildPlaceholderPage();
    m_stack->addWidget(m_zoomPage);
    m_stack->addWidget(m_eyedropperPage);
    m_stack->addWidget(m_placeholderPage);
    addWidget(m_stack);

    setTool(ToolId::Hand);
}

static QPushButton* smallButton(const QString& text, QWidget* parent)
{
    auto* b = new QPushButton(text, parent);
    b->setFocusPolicy(Qt::NoFocus);
    b->setStyleSheet("padding: 2px 10px;");
    return b;
}

QWidget* OptionsBar::buildZoomPage()
{
    auto* w = new QWidget(this);
    auto* lay = new QHBoxLayout(w);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(6);
    auto* actual = smallButton("100%", w);
    auto* fit = smallButton("Fit Screen", w);
    auto* fill = smallButton("Fill Screen", w);
    connect(actual, &QPushButton::clicked, this, &OptionsBar::actualPixelsRequested);
    connect(fit, &QPushButton::clicked, this, &OptionsBar::fitScreenRequested);
    connect(fill, &QPushButton::clicked, this, &OptionsBar::fillScreenRequested);
    lay->addWidget(actual);
    lay->addWidget(fit);
    lay->addWidget(fill);
    auto* hint = new QLabel(w);
    hint->setObjectName("hint");
    hint->setStyleSheet("color: #8c8c8c; padding-left: 12px;");
    lay->addWidget(hint);
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildEyedropperPage()
{
    auto* w = new QWidget(this);
    auto* lay = new QHBoxLayout(w);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(6);
    lay->addWidget(new QLabel("Sample Size:", w));
    auto* combo = new QComboBox(w);
    combo->setFocusPolicy(Qt::NoFocus);
    combo->addItem("Point Sample", 0);
    combo->addItem("3 by 3 Average", 1);
    combo->addItem("5 by 5 Average", 2);
    combo->addItem("11 by 11 Average", 5);
    combo->addItem("31 by 31 Average", 15);
    connect(combo, &QComboBox::currentIndexChanged, this, [this, combo](int) {
        emit eyedropperRadiusChanged(combo->currentData().toInt());
    });
    lay->addWidget(combo);
    auto* hint = new QLabel("Click to set the foreground colour, Alt+click for the background colour", w);
    hint->setStyleSheet("color: #8c8c8c; padding-left: 12px;");
    lay->addWidget(hint);
    lay->addStretch();
    return w;
}

QWidget* OptionsBar::buildPlaceholderPage()
{
    auto* w = new QWidget(this);
    auto* lay = new QHBoxLayout(w);
    lay->setContentsMargins(0, 0, 0, 0);
    m_placeholderLabel = new QLabel(w);
    m_placeholderLabel->setStyleSheet("color: #8c8c8c;");
    lay->addWidget(m_placeholderLabel);
    lay->addStretch();
    return w;
}

void OptionsBar::setTool(ToolId id)
{
    const ToolInfo& info = toolInfo(id);
    m_toolIcon->setPixmap(QIcon(info.iconPath).pixmap(QSize(22, 22), devicePixelRatioF()));
    m_toolName->setText(info.name);

    if (id == ToolId::Hand || id == ToolId::Zoom) {
        if (auto* hint = m_zoomPage->findChild<QLabel*>("hint")) {
            hint->setText(id == ToolId::Zoom
                ? "Click to zoom in, Alt+click to zoom out. Ctrl+scroll zooms with any tool."
                : "Drag to move around. Hold Space to use the Hand tool at any time.");
        }
        m_stack->setCurrentWidget(m_zoomPage);
    } else if (id == ToolId::Eyedropper) {
        m_stack->setCurrentWidget(m_eyedropperPage);
    } else {
        m_placeholderLabel->setText(QString("The %1 is coming in a later step of the build plan.").arg(info.name));
        m_stack->setCurrentWidget(m_placeholderPage);
    }
}
