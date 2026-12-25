#include "Inflate.h"

#include "../../third_party/assimp/contrib/zlib/zlib.h"

#include <algorithm>

QByteArray Gz::unpack(const QByteArray& packed)
{
    z_stream s = {};
    if (inflateInit2(&s, 15 + 32) != Z_OK)
        return QByteArray();
    QByteArray out, buffer(1 << 20, Qt::Uninitialized);
    qint64 fed = 0;
    int r = Z_OK;
    while (r == Z_OK || r == Z_BUF_ERROR) {
        if (s.avail_in == 0) {
            const qint64 n = std::min<qint64>(packed.size() - fed, 1 << 28);
            if (n <= 0)
                break;
            s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(packed.constData() + fed));
            s.avail_in = uInt(n);
            fed += n;
        }
        s.next_out = reinterpret_cast<Bytef*>(buffer.data());
        s.avail_out = uInt(buffer.size());
        r = inflate(&s, Z_NO_FLUSH);
        const qint64 made = buffer.size() - qint64(s.avail_out);
        out.append(buffer.constData(), made);
        if (out.size() > (qint64(8) << 30))
            break;
        if (r == Z_STREAM_END && s.avail_in > 0) { // several packs in a row
            if (inflateReset(&s) != Z_OK)
                break;
            r = Z_OK;
        }
    }
    inflateEnd(&s);
    return out;
}
