#pragma once

#include <QByteArray>

namespace Gz {
// Unpacks gzip or zlib data. What could be read when the end is damaged, empty when nothing could.
QByteArray unpack(const QByteArray& packed);
}
