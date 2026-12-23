// Self-checks for the Color Picker: it must show colours and react as soon as it opens, also on
// black, white and greys (which have no hue of their own).
#include "dialogs/ColorPickerDialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QImage>
#include <QMouseEvent>
#include <QRadioButton>
#include <QTextStream>

#include <cstdlib>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL PickerChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

QWidget* bySize(QWidget& d, const QSize& s)
{
    for (QWidget* w : d.findChildren<QWidget*>())
        if (w->size() == s)
            return w;
    return nullptr;
}

void click(QWidget* w, const QPointF& p)
{
    QMouseEvent e(QEvent::MouseButtonPress, p, w->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(w, &e);
}

bool isClose(QRgb a, QRgb b, int tol = 3)
{
    return std::abs(qRed(a) - qRed(b)) <= tol && std::abs(qGreen(a) - qGreen(b)) <= tol && std::abs(qBlue(a) - qBlue(b)) <= tol;
}
} // namespace

int runPickerChecks()
{
    for (const QColor& start : {QColor(Qt::black), QColor(Qt::white), QColor(128, 128, 128), QColor()}) {
        ColorPickerDialog d(start, "Color Picker");
        d.show();
        QApplication::processEvents();
        QWidget* field = bySize(d, {256, 256});
        QWidget* strip = bySize(d, {26, 256});
        CHECK(field && strip);
        if (!field || !strip)
            continue;
        const QColor first = start.isValid() ? start : QColor(Qt::black);
        CHECK(d.color() == first);
        // The field is drawn before anything is clicked: red at the top right, grey halfway down the left edge.
        QImage img = field->grab().toImage();
        CHECK(isClose(img.pixel(240, 2), QColor::fromHsvF(0, 240 / 255.0, 253 / 255.0).rgb()));
        CHECK(isClose(img.pixel(1, 100), qRgb(155, 154, 154)));
        // The hue strip works right away: the field turns blue and the colour itself stays.
        click(strip, {13, 85});
        CHECK(d.color() == first);
        img = field->grab().toImage();
        CHECK(isClose(img.pixel(240, 2), QColor::fromHsvF(170 / 255.0, 240 / 255.0, 253 / 255.0).rgb()));
        // ...and a click in the field picks that blue.
        click(field, {255, 0});
        CHECK(isClose(d.color().rgb(), qRgb(0, 0, 255), 6));
        // Going to black keeps the hue.
        click(field, {255, 255});
        CHECK(d.color() == QColor(Qt::black));
        img = field->grab().toImage();
        CHECK(isClose(img.pixel(240, 2), QColor::fromHsvF(170 / 255.0, 240 / 255.0, 253 / 255.0).rgb()));
        // Every other way of building the field is drawn too (from a mid blue; at black some are truly all black).
        click(field, {200, 60});
        for (QRadioButton* r : d.findChildren<QRadioButton*>()) {
            r->setChecked(true);
            img = field->grab().toImage();
            CHECK(img.pixel(20, 20) != img.pixel(235, 20) || img.pixel(20, 20) != img.pixel(20, 235));
        }
    }
    {
        // Only Web Colors: hues that snap to black still move the strip.
        ColorPickerDialog d(Qt::black, "Color Picker");
        d.show();
        d.findChild<QCheckBox*>()->setChecked(true);
        click(bySize(d, {26, 256}), {13, 85});
        click(bySize(d, {256, 256}), {255, 0});
        CHECK(d.color() == QColor(0, 0, 255));
    }
    QTextStream(stdout) << (failures ? "PickerChecks: " + QString::number(failures) + " failed\n" : QString("PickerChecks OK\n"));
    return failures;
}
