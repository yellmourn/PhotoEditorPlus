// Lens Correction (and other correction filters that sit at the top of the Filter menu).
#include "FilterUtil.h"
#include "Cage.h"
#include "Liquify.h"
#include "Puppet.h"

#include <algorithm>
#include <cmath>

namespace Filters {

using namespace util;

void addCorrectionFilters(std::vector<Def>& v)
{
    Def d;
    d.menu = "Top";
    d.id = "lensCorrection";
    d.name = "Lens Correction…";
    d.shortcut = "Shift+Ctrl+R";
    d.params = {P("distortion", "Remove Distortion", -100, 100, 0, "", 2),
                P("caRed", "Fix Red/Cyan Fringe", -100, 100, 0, "", 2),
                P("caBlue", "Fix Blue/Yellow Fringe", -100, 100, 0, "", 2),
                P("vignette", "Vignette Amount", -100, 100, 0),
                P("midpoint", "Vignette Midpoint", 0, 100, 50),
                P("vertical", "Vertical Perspective", -100, 100, 0),
                P("horizontal", "Horizontal Perspective", -100, 100, 0),
                P("angle", "Angle", -180, 180, 0, "°", 2),
                P("scale", "Scale", 50, 150, 100, " %"),
                C("edge", "Edge", {"Transparency", "Edge Extension", "Black", "White"})};
    d.run = [](QImage& img, const QJsonObject& p, const Context& c) {
        const double k = -num(p, "distortion") / 100.0 * 0.5;
        const double caR = num(p, "caRed") / 100.0 * 0.01, caB = num(p, "caBlue") / 100.0 * 0.01;
        const double vig = num(p, "vignette") / 100.0, mid = num(p, "midpoint", 50) / 100.0;
        const double pv = num(p, "vertical") / 100.0 * 0.5, ph = num(p, "horizontal") / 100.0 * 0.5;
        const double ang = num(p, "angle") * kPi / 180.0, scale = num(p, "scale", 100) / 100.0;
        const int edge = int(num(p, "edge"));
        // The lens centre is the middle of the document; distances are relative to its half diagonal.
        const double cx = c.docSize.width() / 2.0 - c.offset.x(), cy = c.docSize.height() / 2.0 - c.offset.y();
        const double R = std::hypot(c.docSize.width(), c.docSize.height()) / 2.0;
        const double ca = std::cos(-ang), sa = std::sin(-ang);
        const FImg src = toF(img);
        FImg dst = src;
        parallelRows(src.h, [&](int y) {
            for (int x = 0; x < src.w; ++x) {
                double u = (x + 0.5 - cx) / R, w = (y + 0.5 - cy) / R;
                u /= scale;
                w /= scale;
                const double ru = u * ca - w * sa, rw = u * sa + w * ca;
                const double den = 1 + pv * rw + ph * ru;
                u = ru / den;
                w = rw / den;
                const double r2 = u * u + w * w;
                const double f = 1 + k * r2;
                float out[4], tmp[4];
                auto at = [&](double m, float* o) { sampleF(src, cx + u * f * m * R, cy + w * f * m * R, o, edge == 1 ? 1 : 0); };
                at(1.0, out);
                if (caR != 0 || caB != 0) {
                    at(1 + caR * std::sqrt(r2) * 4, tmp);
                    out[0] = tmp[0];
                    at(1 + caB * std::sqrt(r2) * 4, tmp);
                    out[2] = tmp[2];
                    out[0] = std::min(out[0], out[3]);
                    out[2] = std::min(out[2], out[3]);
                }
                if (vig != 0) {
                    const double rr = std::sqrt(r2) / 0.9;
                    const double t = std::clamp((rr - mid * 0.8) / (1.2 - mid * 0.8), 0.0, 1.0);
                    const float kk = float(1 + vig * t * t * (3 - 2 * t));
                    for (int ch = 0; ch < 3; ++ch)
                        out[ch] = std::clamp(out[ch] * kk, 0.f, out[3]);
                }
                if ((edge == 2 || edge == 3) && out[3] < 1) {
                    const float bgv = edge == 3 ? 1.f : 0.f, a = out[3];
                    for (int ch = 0; ch < 3; ++ch)
                        out[ch] = out[ch] + bgv * (1 - a);
                    out[3] = 1;
                }
                std::copy(out, out + 4, dst.px(x, y));
            }
        });
        fromF(dst, img);
    };
    v.push_back(d);

    // Liquify result (the dialog makes the field; this redraws it, also as a smart filter).
    Def lq;
    lq.menu = "Hidden";
    lq.id = "liquify";
    lq.name = "Liquify…";
    lq.run = [](QImage& img, const QJsonObject& p, const Context& c) {
        const LiquifyField f = LiquifyField::fromJson(p.value("field").toObject());
        if (f.isEmpty())
            return;
        const QImage src = img.copy();
        Liquify::render(src, c.offset, f, img, QRect(c.offset, img.size()));
    };
    v.push_back(lq);

    // Puppet Warp result (pins in document coordinates).
    Def pw;
    pw.menu = "Hidden";
    pw.id = "puppetWarp";
    pw.name = "Puppet Warp";
    pw.run = [](QImage& img, const QJsonObject& p, const Context& c) {
        const std::vector<Puppet::Pin> pins = Puppet::pinsFromJson(p);
        if (pins.empty())
            return;
        Puppet::Mesh m = Puppet::build(img, c.offset, int(num(p, "density", 1)), int(num(p, "expansion", 2)));
        Puppet::deform(m, pins, Puppet::Mode(int(num(p, "mode", 0))));
        QImage out;
        Puppet::render(img, c.offset, m, out);
        img = out;
    };
    v.push_back(pw);

    // Cage Warp result (cage corners before/after, document coordinates).
    Def cw;
    cw.menu = "Hidden";
    cw.id = "cageWarp";
    cw.name = "Cage Warp";
    cw.run = [](QImage& img, const QJsonObject& p, const Context& c) {
        QPolygonF cage, moved;
        bool clear = false;
        Cage::fromJson(p, &cage, &moved, &clear);
        if (cage.size() < 3)
            return;
        img = Cage::render(img, c.offset, cage, moved, clear, 3);
    };
    v.push_back(cw);
}

} // namespace Filters
