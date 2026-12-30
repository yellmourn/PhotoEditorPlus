#pragma once

#include <QImage>
#include <QString>
#include <QVector>

#include <functional>

// Type > Match Font: compares lettering in a picture with the installed fonts.
namespace MatchFont {

struct Match {
    QString family, style;
    double score = 0;   // 0..100, higher is closer
};

// The letters of a crop as coverage (white = ink), trimmed to them. Works for dark on light and light on dark.
// Empty when nothing stands out.
QImage ink(const QImage& crop);

// The closest fonts for `ink` saying `text`, best first. `progress` gets 0..100; returning false stops the search.
// `squeezed`: the letters were photographed from the side, so how wide they are says little.
QVector<Match> find(const QImage& ink, const QString& text, int count, const std::function<bool(int)>& progress = {}, bool squeezed = false);

} // namespace MatchFont
