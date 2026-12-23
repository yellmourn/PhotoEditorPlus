#include "MyPaintPicker.h"

#include "MyPaint.h"
#include "ToolSettings.h"
#include "Tools.h"

#include <QApplication>
#include <QComboBox>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

MyPaintPicker::MyPaintPicker(ToolSettings* s, QWidget* parent) : QToolButton(parent), m_settings(s)
{
    setFocusPolicy(Qt::NoFocus);
    setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    setPopupMode(QToolButton::InstantPopup);
    setIconSize({30, 30});
    setAutoRaise(true);
    setToolTip("Choose a MyPaint brush");
    connect(this, &QToolButton::clicked, this, &MyPaintPicker::open);
    refresh();
}

void MyPaintPicker::refresh()
{
    const MyPaint::Preset& p = MyPaint::preset(m_settings->myPaintBrush);
    setIcon(QIcon(QPixmap::fromImage(p.preview)));
    setText(p.name + "  ▾");
}

void MyPaintPicker::choose(const QString& id)
{
    const MyPaint::Preset& p = MyPaint::preset(id);
    m_settings->myPaintBrush = p.id();
    m_settings->brushFor(int(ToolId::MyPaint)).size = std::clamp(int(std::lround(p.size())), 1, 2500);
    refresh();
    emit picked();
}

void MyPaintPicker::fill()
{
    const QString group = m_group->currentData().toString();
    m_list->clear();
    for (const MyPaint::Preset& p : MyPaint::presets()) {
        if (!group.isEmpty() && p.group != group)
            continue;
        auto* i = new QListWidgetItem(QIcon(QPixmap::fromImage(p.preview)), p.name, m_list);
        i->setData(Qt::UserRole, p.id());
        i->setToolTip(p.name + " (" + p.group + ")");
        if (p.id() == MyPaint::preset(m_settings->myPaintBrush).id())
            m_list->setCurrentItem(i);
    }
    m_list->scrollToItem(m_list->currentItem());
}

void MyPaintPicker::open()
{
    if (!m_panel) {
        m_panel = new QFrame(this, Qt::Popup);
        m_panel->setFrameShape(QFrame::StyledPanel);
        auto* lay = new QVBoxLayout(m_panel);
        auto* row = new QHBoxLayout;
        m_group = new QComboBox(m_panel);
        row->addWidget(m_group, 1);
        auto* add = new QPushButton("Import…", m_panel);
        add->setToolTip("Adds brushes from .myb files (MyPaint, Krita and GIMP users share them)");
        auto* del = new QPushButton("Delete", m_panel);
        del->setToolTip("Deletes one of your own brushes");
        row->addWidget(add);
        row->addWidget(del);
        lay->addLayout(row);
        m_list = new QListWidget(m_panel);
        m_list->setViewMode(QListView::IconMode);
        m_list->setResizeMode(QListView::Adjust);
        m_list->setMovement(QListView::Static);
        m_list->setIconSize({72, 72});
        m_list->setGridSize({92, 100});
        m_list->setTextElideMode(Qt::ElideRight);
        m_list->setUniformItemSizes(true);
        m_list->setFixedSize(92 * 6 + 24, 420);
        lay->addWidget(m_list);
        connect(m_group, &QComboBox::activated, this, [this] { fill(); });
        connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* i) {
            choose(i->data(Qt::UserRole).toString());
            m_panel->hide();
        });
        connect(add, &QPushButton::clicked, this, [this] {
            m_panel->hide();
            const QStringList files = QFileDialog::getOpenFileNames(window(), "Import MyPaint Brushes",
                QStandardPaths::writableLocation(QStandardPaths::DownloadLocation), "MyPaint brushes (*.myb)");
            if (files.isEmpty())
                return;
            QString why;
            const int n = MyPaint::import(files, &why);
            if (n)
                choose(MyPaint::presets().back().id());
            if (!why.isEmpty())
                QMessageBox::warning(window(), "Import MyPaint Brushes", why.trimmed());
        });
        connect(del, &QPushButton::clicked, this, [this] {
            QListWidgetItem* i = m_list->currentItem();
            if (i && MyPaint::remove(i->data(Qt::UserRole).toString())) {
                refresh();
                open();
            }
        });
        connect(m_list, &QListWidget::currentItemChanged, this, [del](QListWidgetItem* i) {
            del->setEnabled(i && i->data(Qt::UserRole).toString().startsWith("My Brushes/"));
        });
        del->setEnabled(false);
    }
    const QString now = m_group->currentData().toString();
    m_group->clear();
    m_group->addItem("All Brushes", "");
    for (const MyPaint::Preset& p : MyPaint::presets())
        if (m_group->findData(p.group) < 0)
            m_group->addItem(p.group, p.group);
    m_group->setCurrentIndex(std::max(0, m_group->findData(now)));
    fill();
    m_panel->adjustSize();
    QPoint at = mapToGlobal(QPoint(0, height() + 2));
    if (const QScreen* s = screen())
        at.setX(std::clamp(at.x(), s->availableGeometry().left(), std::max(s->availableGeometry().left(), s->availableGeometry().right() - m_panel->width())));
    m_panel->move(at);
    m_panel->show();
}
