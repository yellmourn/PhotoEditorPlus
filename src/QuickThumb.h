#pragma once

#include <QImage>

// A small preview of a big image, fast enough to make after every brush stroke: picks a grid of pixels
// first and smooths those, instead of averaging every pixel of the image.
inline QImage quickThumb(const QImage& img, const QSize& size)
{
    const QSize grid = size * 4;
    const bool big = img.width() > grid.width() * 2 && img.height() > grid.height() * 2;
    const QImage src = big ? img.scaled(grid, Qt::IgnoreAspectRatio, Qt::FastTransformation) : img;
    return src.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}
