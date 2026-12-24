#pragma once

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QString>

#include <vector>

// QR codes (ISO/IEC 18004, model 2, all 40 sizes), written from the standard.
namespace Qr {

struct Code {
    int size = 0;                 // modules on a side; 0 = the text is too long
    std::vector<bool> dark;       // row by row
    bool at(int x, int y) const { return x >= 0 && y >= 0 && x < size && y < size && dark[size_t(y) * size_t(size) + size_t(x)]; }
};
// `safety`: 0 L (7 % may be damaged), 1 M (15 %), 2 Q (25 %), 3 H (30 %).
Code encode(const QByteArray& utf8, int safety);

// What a QR code says for a kind of content. Fields: kind (0 text or link, 1 Wi-Fi, 2 contact, 3 email, 4 phone,
// 5 text message), text, network, password, hidden, name, company, phone, email, web, subject, message.
QByteArray content(const QJsonObject& fields);

// Draws it. Looks: dark, light ("#rrggbb"), clear (no background), style (0 squares, 1 dots, 2 rounded), logo (PNG, base64), border
// (white modules around it). `px`: the size of the whole picture.
QImage draw(const Code& code, const QJsonObject& looks, int px);

} // namespace Qr
