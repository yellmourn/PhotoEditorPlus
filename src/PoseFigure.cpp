#include "PoseFigure.h"

#include "FilterUtil.h"

#include <QJsonArray>

#include <cfloat>

namespace PoseFigure {

using namespace Render3d;

namespace {

const float kPi = float(Filters::util::kPi);

V3 rotated(const V3& v, const V3& axis, float a)
{
    const float c = std::cos(a), s = std::sin(a);
    return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1 - c));
}

// The turn that takes one direction to another, applied to others.
struct Turn {
    V3 axis{0, 1, 0};
    float angle = 0;
    Turn() = default;
    Turn(const V3& a, const V3& b)
    {
        const V3 u = normalize(a), v = normalize(b), c = cross(u, v);
        const float l = length(c);
        angle = std::atan2(l, dot(u, v));
        if (l > 1e-5f)
            axis = c * (1 / l);
        else
            axis = normalize(std::abs(u.x) < 0.8f ? cross(u, V3{1, 0, 0}) : cross(u, V3{0, 0, 1}));
    }
    V3 operator()(const V3& v) const { return rotated(v, axis, angle); }
    void operator()(Basis& b) const { b.turn(axis, angle); }
};

// From three angles in degrees: nod forward, turn to the figure's left, lean to its left.
Basis angles(float nod, float turn, float lean)
{
    Basis b;
    b.turn({0, 0, 1}, -lean * kPi / 180);
    b.turn({1, 0, 0}, nod * kPi / 180);
    b.turn({0, 1, 0}, turn * kPi / 180);
    return b;
}

// Along `y`, facing `z` as well as it can.
Basis along(const V3& y, const V3& z)
{
    Basis b;
    b.y = normalize(y);
    b.x = cross(b.y, z);
    if (length(b.x) < 1e-3f)
        b.x = cross(b.y, V3{0.3f, 0.2f, 1});
    b.x = normalize(b.x);
    b.z = cross(b.x, b.y);
    return b;
}

// Everything the drawing needs to know about where the parts are.
struct Body {
    float h = 7.5f, k = 1; // height, size of the parts compared with the average body
    V3 pelvis, waist, neck, skull; // skull = lower end of the head
    V3 shoulder[2], elbow[2], wrist[2], hip[2], knee[2], ankle[2], toe[2];
    float upper, fore, thigh, shin, foot, handSize, headSize = 1;
};

struct Lengths {
    float upper, fore, thigh, shin, spine, shoulders, hips, foot, ankle, hand, neck, limb;
};

Lengths lengths(const Build& b)
{
    const float body = b.heads - 1; // without the head
    Lengths l;
    l.thigh = 0.277f * body * b.limbs;
    l.shin = 0.262f * body * b.limbs;
    l.ankle = 0.046f * body;
    l.upper = 0.218f * body * b.limbs;
    l.fore = 0.180f * body * b.limbs;
    l.spine = 0.325f * body;
    l.shoulders = 0.143f * body * b.shoulders;
    l.hips = 0.070f * body * b.hips;
    l.foot = 0.150f * body;
    l.hand = 0.112f * body;
    l.neck = std::max(0.12f, 0.052f * body);
    l.limb = body / 6.5f * b.bulk;
    return l;
}

Body body(const Pose& p, const Build& b)
{
    const Lengths l = lengths(b);
    Body o;
    o.h = b.heads;
    o.k = l.limb;
    o.upper = l.upper;
    o.fore = l.fore;
    o.thigh = l.thigh;
    o.shin = l.shin;
    o.foot = l.foot;
    o.handSize = l.hand;
    o.pelvis = p.root;
    o.waist = p.root + p.pelvis.y * (l.spine * 0.34f);
    o.neck = o.waist + p.chest.y * (l.spine * 0.66f);
    o.skull = o.neck + normalize(p.chest.y + p.head.y) * l.neck;
    for (int i = 0; i < 2; ++i) {
        const float s = i ? -1.f : 1.f;
        o.shoulder[i] = o.neck + p.chest.x * (l.shoulders * s) - p.chest.y * (l.spine * 0.10f);
        // Raised arms take the shoulder along.
        o.shoulder[i] += p.chest.y * (std::max(0.f, dot(normalize(p.upper[i]), p.chest.y)) * l.spine * 0.09f);
        o.elbow[i] = o.shoulder[i] + normalize(p.upper[i]) * l.upper;
        o.wrist[i] = o.elbow[i] + normalize(p.fore[i]) * l.fore;
        o.hip[i] = o.pelvis + p.pelvis.x * (l.hips * s * 1.15f) - p.pelvis.y * (l.spine * 0.08f);
        o.knee[i] = o.hip[i] + normalize(p.thigh[i]) * l.thigh;
        o.ankle[i] = o.knee[i] + normalize(p.shin[i]) * l.shin;
        o.toe[i] = o.ankle[i] - p.foot[i].y * (l.ankle * 0.55f) + p.foot[i].z * (l.foot * 0.72f);
    }
    return o;
}

// ------------------------------------------------------------------ the surface

struct Prim {
    enum Kind { Limb, Ball, Box } kind = Limb;
    V3 a, b;          // limb: its ends; otherwise a = the middle
    float ra = 0, rb = 0;
    Basis turn;       // ball and box
    V3 half;
    float round = 0;
    float soft = 0.1f; // how softly it joins the ones before it

    float at(const V3& p) const
    {
        if (kind == Limb)
            return limb(p, a, b, ra, rb);
        const V3 d = p - a;
        const V3 q{dot(d, turn.x), dot(d, turn.y), dot(d, turn.z)};
        if (kind == Box)
            return Render3d::box(q, half, round);
        const V3 n{q.x / half.x, q.y / half.y, q.z / half.z}, m{n.x / half.x, n.y / half.y, n.z / half.z};
        const float k0 = length(n), k1 = length(m);
        return k0 < 1e-4f ? -std::min(half.x, std::min(half.y, half.z)) : k0 * (k0 - 1) / k1;
    }
    float reach() const { return kind == Limb ? std::max(ra, rb) : length(half); }
};

struct Part {
    std::vector<Prim> prims;
    V3 middle;
    float radius = 0;
    float join = 0;        // melts into the torso this softly ...
    V3 at;                 // ... around this place
    float joinReach = 0.6f;

    void add(const V3& a, const V3& b, float ra, float rb, float soft = 0.1f)
    {
        Prim p;
        p.a = a;
        p.b = b;
        p.ra = ra;
        p.rb = rb;
        p.soft = soft;
        prims.push_back(p);
    }
    void ball(const V3& c, const Basis& t, const V3& half, float soft = 0.1f)
    {
        Prim p;
        p.kind = Prim::Ball;
        p.a = p.b = c;
        p.turn = t;
        p.half = half;
        p.soft = soft;
        prims.push_back(p);
    }
    void box(const V3& c, const Basis& t, const V3& half, float round, float soft = 0.1f)
    {
        ball(c, t, half, soft);
        prims.back().kind = Prim::Box;
        prims.back().round = round;
    }
    void close()
    {
        V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        for (const Prim& p : prims)
            for (const V3& v : {p.a, p.b}) {
                lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)};
                hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
            }
        middle = (lo + hi) * 0.5f;
        for (const Prim& p : prims)
            radius = std::max(radius, std::max(length(p.a - middle), length(p.b - middle)) + p.reach());
    }
    float map(const V3& p) const
    {
        float d = 1e9f;
        for (const Prim& s : prims) {
            const float v = s.at(p);
            d = d > 1e8f ? v : smin(d, v, s.soft);
        }
        return d;
    }
};

// Lines to draw on the surface that show how it turns: planes through the parts.
struct Guide {
    V3 at, across; // the line lies where the plane through `at` with this normal cuts the surface
    V3 front;      // only on this side (length 0 = all around)
    float reach = 1;
    int part = -1;
};

class Figure : public Render3d::Scene
{
public:
    std::vector<Part> parts; // the first one is the torso
    std::vector<Guide> guides;

    float map(const V3& p, int* what) const override
    {
        float best = 1e9f, torso = 1e9f, raw = 1e9f;
        for (size_t i = 0; i < parts.size(); ++i) {
            const Part& a = parts[i];
            const float far = length(p - a.middle) - a.radius;
            if (far > best + 0.2f && far > 0.3f)
                continue;
            if (far > 0.8f) { // a safe step is enough
                best = std::min(best, far);
                continue;
            }
            float d = a.map(p);
            if (what && d < raw) {
                raw = d;
                *what = int(i);
            }
            if (i == 0)
                torso = d;
            else if (a.join > 0 && torso < 1e8f) {
                const float near = 1 - smooth(a.joinReach * 0.5f, a.joinReach, length(p - a.at));
                if (near > 0.01f)
                    d = smin(d, torso, a.join * near);
            }
            best = std::min(best, d);
        }
        return best;
    }
};

// One hand: palm and fingers. b.y runs along the fingers, b.z out of the palm; which = 0 for the left, 1 for the right.
void addHand(Part& part, const V3& wrist, const Basis& b, const Hand& h, float size, int which)
{
    const float k = size;
    const V3 up = b.y, out = b.z, side = towardsThumb(b, which);
    part.ball(wrist + up * (k * 0.34f) + side * (k * 0.24f) + out * (k * 0.08f), b, {k * 0.20f, k * 0.32f, k * 0.17f}, k * 0.14f); // the thumb's ball
    static const float lengthOf[] = {0, 0.80f, 0.90f, 0.84f, 0.66f}, place[] = {0, 0.31f, 0.105f, -0.10f, -0.30f}, start[] = {0, 0.90f, 0.95f, 0.91f, 0.82f};
    for (int f = 1; f < 5; ++f) {
        const float c = std::clamp(h.curl[size_t(f)], -0.15f, 1.f);
        const float fan = (2.35f - float(f)) * 0.17f * h.spread * (1 - 0.8f * std::max(0.f, c));
        V3 dir = up * std::cos(fan) + side * std::sin(fan);
        V3 axis = normalize(cross(dir, out));
        V3 at = wrist + up * (k * start[f]) + side * (k * place[f]);
        // The palm: a bone from the wrist to each knuckle, melted together.
        part.add(wrist + up * (k * 0.12f) + side * (k * place[f] * 0.55f), at - up * (k * 0.06f), k * 0.150f, k * 0.118f, k * 0.12f);
        const float r = k * (f == 4 ? 0.078f : 0.092f);
        static const float part3[] = {0.46f, 0.30f, 0.24f}, bend[] = {1.45f, 1.75f, 1.15f};
        for (int j = 0; j < 3; ++j) {
            dir = rotated(dir, axis, c * bend[j]);
            const V3 to = at + dir * (k * lengthOf[f] * part3[j]);
            part.add(at, to, r * (1 - 0.08f * float(j)), r * (0.92f - 0.08f * float(j)), k * 0.05f);
            at = to;
        }
    }
    // The thumb goes off to the side and closes across the palm.
    {
        const float c = std::clamp(h.curl[0], 0.f, 1.f), away = std::clamp(h.thumbOut, 0.f, 1.f);
        V3 dir = normalize(up * (0.75f - 0.35f * away) + side * (0.25f + 0.75f * away) + out * (0.30f + 0.55f * c));
        V3 at = wrist + up * (k * 0.30f) + side * (k * 0.30f) + out * (k * 0.06f);
        const V3 goal = normalize(up * 0.35f - side * 0.9f + out * 0.12f);
        static const float len[] = {0.42f, 0.34f, 0.27f};
        for (int j = 0; j < 3; ++j) {
            if (j > 0)
                dir = normalize(mix(dir, goal, c * 0.62f));
            const V3 to = at + dir * (k * len[j]);
            part.add(at, to, k * (0.125f - 0.012f * float(j)), k * (0.115f - 0.014f * float(j)), k * (j ? 0.05f : 0.14f));
            at = to;
        }
    }
}

Figure build(const Scene& s)
{
    Figure f;
    if (s.handOnly) {
        Part hand;
        Basis b; // seen from its back when the camera is in front
        b.x = {-1, 0, 0};
        b.y = {0, 1, 0};
        b.z = {0, 0, -1};
        hand.add({0, -1.6f, 0}, {0, 0.05f, 0}, 0.34f, 0.255f, 0.1f);
        addHand(hand, {0, 0, 0}, b, s.pose.fingers[0], 1, s.rightHand ? 1 : 0);
        hand.close();
        f.parts.push_back(hand);
        f.guides.push_back({{0, -0.05f, 0}, {0, 1, 0}, {}, 0.6f, 0});
        f.guides.push_back({{0, 0.92f, 0}, {0, 1, 0}, {}, 0.6f, 0});
        return f;
    }
    const Pose& p = s.pose;
    const Body o = body(p, s.build);
    const Lengths l = lengths(s.build);
    const float k = o.k, w = l.spine / 2.11f; // sizes: thickness, length of the torso (1 = average)
    const float broad = l.shoulders / 0.93f, hips = l.hips / 0.455f;

    Part torso;
    const V3 ribs = o.waist + p.chest.y * (l.spine * 0.37f);
    torso.ball(ribs, p.chest, {0.70f * broad, 0.86f * w, 0.47f * k}, 0.1f);
    torso.ball(o.neck - p.chest.y * (0.30f * w) + p.chest.z * (0.02f * k), p.chest, {0.92f * broad, 0.27f * w, 0.33f * k}, 0.30f); // shoulders
    torso.add(o.waist - p.pelvis.y * (0.18f * w), o.waist + p.chest.y * (0.42f * w), 0.41f * s.build.waist * k, 0.43f * s.build.waist * k, 0.34f);
    torso.ball(o.waist + p.chest.y * (0.10f * w), p.chest, {0.56f * s.build.waist * k, 0.62f * w, 0.38f * s.build.waist * k}, 0.30f);
    torso.ball(o.pelvis - p.pelvis.y * (0.02f * w), p.pelvis, {0.58f * hips, 0.46f * w, 0.42f * k}, 0.28f);
    for (float side : {1.f, -1.f}) {
        torso.ball(ribs + p.chest.y * (0.26f * w) + p.chest.x * (0.32f * broad * side) + p.chest.z * (0.27f * k), p.chest, {0.31f * broad, 0.27f * w, 0.18f * k}, 0.16f);
        torso.ball(o.pelvis - p.pelvis.y * (0.26f * w) + p.pelvis.x * (0.29f * hips * side) - p.pelvis.z * (0.20f * k), p.pelvis, {0.29f * hips, 0.33f * w, 0.28f * k}, 0.16f);
    }
    torso.add(o.neck - p.chest.y * (0.18f * w), o.skull + p.head.y * 0.12f, 0.25f * std::sqrt(k), 0.21f * std::sqrt(k), 0.24f);
    torso.close();
    f.parts.push_back(torso);

    Part head;
    const V3 up = p.head.y, front = p.head.z;
    head.ball(o.skull + up * 0.60f - front * 0.03f, p.head, {0.355f, 0.40f, 0.41f}, 0.1f);
    head.ball(o.skull + up * 0.33f + front * 0.12f, p.head, {0.265f, 0.33f, 0.30f}, 0.16f);
    head.ball(o.skull + up * 0.09f + front * 0.27f, p.head, {0.12f, 0.085f, 0.09f}, 0.16f);                       // chin
    head.add(o.skull + up * 0.50f + front * 0.375f, o.skull + up * 0.345f + front * 0.455f, 0.028f, 0.052f, 0.09f); // nose
    head.add(o.skull + up * 0.565f + front * 0.345f + p.head.x * 0.17f, o.skull + up * 0.565f + front * 0.345f - p.head.x * 0.17f, 0.05f, 0.05f, 0.10f); // brow
    for (float side : {1.f, -1.f})
        head.ball(o.skull + up * 0.46f + p.head.x * (0.345f * side) - front * 0.02f, p.head, {0.035f, 0.11f, 0.065f}, 0.03f);
    head.join = 0.12f;
    head.at = o.skull;
    head.joinReach = 0.5f;
    head.close();
    f.parts.push_back(head);

    for (int i = 0; i < 2; ++i) {
        const float t = k;
        Part arm;
        arm.ball(o.shoulder[i], along(p.upper[i], p.chest.z), {0.235f * t, 0.32f * t, 0.245f * t}, 0.1f);
        arm.add(o.shoulder[i], mix(o.shoulder[i], o.elbow[i], 0.55f), 0.20f * t, 0.205f * t, 0.12f);
        arm.add(mix(o.shoulder[i], o.elbow[i], 0.5f), o.elbow[i], 0.20f * t, 0.155f * t, 0.12f);
        const V3 swell = mix(o.elbow[i], o.wrist[i], 0.3f);
        arm.add(o.elbow[i], swell, 0.155f * t, 0.18f * t, 0.10f);
        arm.add(swell, o.wrist[i], 0.18f * t, 0.112f * t, 0.10f);
        arm.join = 0.26f * t;
        arm.at = o.shoulder[i];
        arm.joinReach = 0.95f * t;
        arm.close();
        f.parts.push_back(arm);

        Part hand;
        addHand(hand, o.wrist[i], p.hand[i], p.fingers[i], o.handSize, i);
        hand.close();
        f.parts.push_back(hand);

        Part leg;
        const V3 back = normalize(cross(cross(p.shin[i], p.foot[i].z), p.shin[i])) * -1.f;
        leg.add(o.hip[i], mix(o.hip[i], o.knee[i], 0.4f), 0.325f * t, 0.33f * t, 0.1f);
        leg.add(mix(o.hip[i], o.knee[i], 0.35f), o.knee[i], 0.325f * t, 0.225f * t, 0.14f);
        const V3 calf = mix(o.knee[i], o.ankle[i], 0.30f) + back * (0.075f * t);
        leg.add(o.knee[i], calf, 0.225f * t, 0.235f * t, 0.12f);
        leg.add(calf, o.ankle[i], 0.235f * t, 0.125f * t, 0.14f);
        const Basis& q = p.foot[i];
        const float drop = l.ankle * 0.62f, thick = std::min(0.16f * t, l.ankle * 0.5f);
        leg.add(o.ankle[i], o.ankle[i] - q.y * drop - q.z * (l.foot * 0.16f), 0.125f * t, thick, 0.10f);                        // heel
        leg.box(o.ankle[i] - q.y * (drop + thick * 0.15f) + q.z * (l.foot * 0.42f), q, {0.185f * t, thick * 0.85f, l.foot * 0.45f}, thick * 0.8f, 0.14f);
        leg.add(o.ankle[i] + q.z * (0.02f * t), o.ankle[i] - q.y * drop + q.z * (l.foot * 0.45f), 0.13f * t, thick * 0.8f, 0.14f); // instep
        leg.join = 0.24f * t;
        leg.at = o.hip[i];
        leg.joinReach = 1.0f * t;
        leg.close();
        f.parts.push_back(leg);

        const int first = 2 + i * 3;
        f.guides.push_back({o.elbow[i], normalize(p.upper[i]), {}, 0.5f, first});
        f.guides.push_back({mix(o.shoulder[i], o.elbow[i], 0.5f), normalize(p.upper[i]), {}, 0.5f, first});
        f.guides.push_back({o.wrist[i], normalize(p.fore[i]), {}, 0.4f, first});
        f.guides.push_back({mix(o.elbow[i], o.wrist[i], 0.45f), normalize(p.fore[i]), {}, 0.5f, first});
        f.guides.push_back({o.knee[i], normalize(p.thigh[i]), {}, 0.6f, first + 2});
        f.guides.push_back({mix(o.hip[i], o.knee[i], 0.5f), normalize(p.thigh[i]), {}, 0.7f, first + 2});
        f.guides.push_back({mix(o.knee[i], o.ankle[i], 0.35f), normalize(p.shin[i]), {}, 0.5f, first + 2});
        f.guides.push_back({o.ankle[i], normalize(p.shin[i]), {}, 0.4f, first + 2});
    }
    // The middle of body and face, the eyes, chest and waist.
    f.guides.push_back({ribs, p.chest.x, p.chest.z, 1.15f * w, 0});
    f.guides.push_back({o.pelvis, p.pelvis.x, p.pelvis.z, 0.65f * w, 0});
    f.guides.push_back({ribs + p.chest.y * (0.08f * w), p.chest.y, {}, 2, 0});
    f.guides.push_back({o.waist + p.chest.y * (0.05f * w), p.chest.y, {}, 2, 0});
    f.guides.push_back({o.pelvis - p.pelvis.y * (0.12f * w), p.pelvis.y, {}, 2, 0});
    f.guides.push_back({o.skull, p.head.x, front, 2, 1});
    f.guides.push_back({o.skull + up * 0.49f, up, front, 2, 1});
    return f;
}

float reachOf(const Scene& s) { return s.handOnly ? 3.1f : s.build.heads; }

} // namespace

void Basis::turn(const V3& axis, float angle)
{
    x = normalize(rotated(x, axis, angle));
    y = normalize(rotated(y, axis, angle));
    z = normalize(cross(x, y));
}

// ------------------------------------------------------------------ saving

namespace {
QJsonArray json(const V3& v)
{
    auto r = [](float f) { return std::round(double(f) * 10000) / 10000; };
    return {r(v.x), r(v.y), r(v.z)};
}
QJsonArray json(const Basis& b) { return {json(b.x), json(b.y)}; }
V3 vec(const QJsonValue& v, const V3& def)
{
    const QJsonArray a = v.toArray();
    if (a.size() < 3)
        return def;
    const V3 o{float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble())};
    return std::isfinite(length(o)) && length(o) < 1000 ? o : def;
}
Basis basis(const QJsonValue& v)
{
    Basis b;
    const QJsonArray a = v.toArray();
    b.x = normalize(vec(a.at(0), b.x));
    b.y = vec(a.at(1), b.y);
    b.z = cross(b.x, b.y);
    if (length(b.z) < 1e-3f)
        return Basis();
    b.z = normalize(b.z);
    b.y = cross(b.z, b.x);
    return b;
}
} // namespace

QJsonObject Pose::toJson() const
{
    QJsonObject o{{"root", json(root)}, {"pelvis", json(pelvis)}, {"chest", json(chest)}, {"head", json(head)}};
    for (int i = 0; i < 2; ++i) {
        const QString s = i ? "R" : "L";
        o["upper" + s] = json(upper[i]);
        o["fore" + s] = json(fore[i]);
        o["thigh" + s] = json(thigh[i]);
        o["shin" + s] = json(shin[i]);
        o["hand" + s] = json(hand[i]);
        o["foot" + s] = json(foot[i]);
        QJsonArray f;
        for (float c : fingers[i].curl)
            f << std::round(double(c) * 100) / 100;
        f << std::round(double(fingers[i].spread) * 100) / 100 << std::round(double(fingers[i].thumbOut) * 100) / 100;
        o["fingers" + s] = f;
    }
    return o;
}

Pose Pose::fromJson(const QJsonObject& o)
{
    Pose p;
    p.root = vec(o.value("root"), p.root);
    p.pelvis = basis(o.value("pelvis"));
    p.chest = basis(o.value("chest"));
    p.head = basis(o.value("head"));
    for (int i = 0; i < 2; ++i) {
        const QString s = i ? "R" : "L";
        p.upper[i] = vec(o.value("upper" + s), p.upper[i]);
        p.fore[i] = vec(o.value("fore" + s), p.fore[i]);
        p.thigh[i] = vec(o.value("thigh" + s), p.thigh[i]);
        p.shin[i] = vec(o.value("shin" + s), p.shin[i]);
        p.hand[i] = basis(o.value("hand" + s));
        p.foot[i] = basis(o.value("foot" + s));
        const QJsonArray f = o.value("fingers" + s).toArray();
        if (f.size() >= 7) {
            for (int k = 0; k < 5; ++k)
                p.fingers[i].curl[size_t(k)] = std::clamp(float(f[k].toDouble()), -0.2f, 1.f);
            p.fingers[i].spread = std::clamp(float(f[5].toDouble()), 0.f, 1.f);
            p.fingers[i].thumbOut = std::clamp(float(f[6].toDouble()), 0.f, 1.f);
        }
    }
    return p;
}

Pose Pose::mirrored() const
{
    auto v = [](const V3& a) { return V3{-a.x, a.y, a.z}; };
    auto b = [&](const Basis& a) {
        Basis o;
        o.y = v(a.y);
        o.z = v(a.z);
        o.x = cross(o.y, o.z);
        return o;
    };
    Pose p;
    p.root = v(root);
    p.pelvis = b(pelvis);
    p.chest = b(chest);
    p.head = b(head);
    for (int i = 0; i < 2; ++i) {
        p.upper[i] = v(upper[1 - i]);
        p.fore[i] = v(fore[1 - i]);
        p.thigh[i] = v(thigh[1 - i]);
        p.shin[i] = v(shin[1 - i]);
        p.hand[i] = b(hand[1 - i]);
        p.foot[i] = b(foot[1 - i]);
        p.fingers[i] = fingers[1 - i];
    }
    return p;
}

// ------------------------------------------------------------------ ready-made ones

QString jointName(int j)
{
    static const char* const names[] = {"Head", "Neck", "Waist", "Hips", "Left elbow", "Right elbow", "Left wrist", "Right wrist", "Left hand", "Right hand",
                                        "Left knee", "Right knee", "Left ankle", "Right ankle", "Left foot", "Right foot"};
    return j >= 0 && j < JointCount ? names[j] : "";
}

QStringList buildNames() { return {"Average", "Heroic", "Slim", "Heavy", "Broad", "Child", "Small and Cute"}; }

Build build(int i)
{
    switch (i) {
    case 1: return {8.4f, 1.18f, 0.96f, 0.95f, 1.02f, 1.12f};
    case 2: return {7.7f, 0.88f, 1.0f, 0.84f, 1.02f, 0.80f};
    case 3: return {7.2f, 1.06f, 1.28f, 1.42f, 0.97f, 1.30f};
    case 4: return {7.4f, 1.26f, 1.0f, 1.08f, 0.99f, 1.26f};
    case 5: return {5.4f, 0.90f, 1.02f, 1.02f, 0.94f, 0.98f};
    case 6: return {3.1f, 0.84f, 1.10f, 1.10f, 0.86f, 1.40f};
    default: return {};
    }
}

QStringList handNames() { return {"Relaxed", "Open", "Fist", "Pointing", "Holding Something", "Victory", "Thumbs Up", "Pinching", "Claw"}; }

Hand hand(int i)
{
    switch (i) {
    case 1: return {{0.f, 0.f, 0.f, 0.f, 0.f}, 0.75f, 0.85f};
    case 2: return {{0.95f, 1.f, 1.f, 1.f, 1.f}, 0.f, 0.35f};
    case 3: return {{0.85f, 0.f, 1.f, 1.f, 1.f}, 0.1f, 0.35f};
    case 4: return {{0.55f, 0.56f, 0.58f, 0.60f, 0.62f}, 0.15f, 0.75f};
    case 5: return {{0.9f, 0.f, 0.f, 1.f, 1.f}, 1.f, 0.25f};
    case 6: return {{0.f, 1.f, 1.f, 1.f, 1.f}, 0.f, 0.12f};
    case 7: return {{0.45f, 0.50f, 0.42f, 0.30f, 0.22f}, 0.35f, 0.65f};
    case 8: return {{0.25f, 0.40f, 0.40f, 0.40f, 0.40f}, 0.9f, 0.9f};
    default: return {};
    }
}

QStringList poseNames()
{
    return {"Standing", "Relaxed", "Arms Out", "Walking", "Running", "Jumping", "Sitting", "Sitting on the Ground", "Kneeling", "Crouching", "Fighting Stance", "Punch",
            "Kick", "Pointing Ahead", "Waving", "Hands on Hips", "Arms Crossed", "Thinking", "Flying", "Lying Down", "Sword Raised", "Dancing"};
}

Pose pose(int index, const Build& bd)
{
    Pose p;
    // Arms and legs as directions: x = away from the body, y = up, z = forward.
    auto arm = [&](int i, V3 up, V3 fore) {
        const float s = i ? -1.f : 1.f;
        p.upper[i] = normalize(V3{up.x * s, up.y, up.z});
        p.fore[i] = normalize(V3{fore.x * s, fore.y, fore.z});
        // The palm faces the body.
        p.hand[i] = along(p.fore[i], V3{-s, 0, 0.15f});
    };
    auto leg = [&](int i, V3 up, V3 low, float footTurn = 8, float footNod = 0) {
        const float s = i ? -1.f : 1.f;
        p.thigh[i] = normalize(V3{up.x * s, up.y, up.z});
        p.shin[i] = normalize(V3{low.x * s, low.y, low.z});
        p.foot[i] = angles(footNod, footTurn * s, 0);
    };
    auto palms = [&](int i, V3 out) {
        const float s = i ? -1.f : 1.f;
        p.hand[i] = along(p.hand[i].y, V3{out.x * s, out.y, out.z});
    };
    auto fingers = [&](int l, int r) {
        p.fingers[0] = hand(l);
        p.fingers[1] = hand(r);
    };
    arm(0, {0.14f, -1, 0}, {0.06f, -1, 0.16f});
    arm(1, {0.14f, -1, 0}, {0.06f, -1, 0.16f});
    leg(0, {0.04f, -1, 0.01f}, {0, -1, -0.03f});
    leg(1, {0.04f, -1, 0.01f}, {0, -1, -0.03f});
    switch (index) {
    case 1: // the weight on one leg
        p.pelvis = angles(0, 6, -8);
        p.chest = angles(-3, -4, 7);
        p.head = angles(4, 14, -4);
        arm(0, {0.16f, -1, -0.05f}, {0.1f, -1, 0.3f});
        arm(1, {0.18f, -1, 0.1f}, {0.02f, -1, 0.25f});
        leg(0, {0.18f, -1, 0.22f}, {0.10f, -1, -0.12f}, 28);
        leg(1, {0.0f, -1, 0.0f}, {-0.04f, -1, -0.04f}, 10);
        break;
    case 2:
        arm(0, {1, 0.02f, 0}, {1, 0, 0.02f});
        arm(1, {1, 0.02f, 0}, {1, 0, 0.02f});
        palms(0, {0, -1, 0});
        palms(1, {0, -1, 0});
        fingers(1, 1);
        break;
    case 3:
        p.pelvis = angles(3, -8, 0);
        p.chest = angles(5, 10, 0);
        arm(0, {0.14f, -1, -0.45f}, {0.08f, -1, -0.12f});
        arm(1, {0.14f, -1, 0.40f}, {0.0f, -0.85f, 0.75f});
        leg(0, {0.03f, -1, 0.42f}, {0, -1, 0.10f}, 6, -16);
        leg(1, {0.03f, -1, -0.20f}, {0, -1, -0.62f}, 6, 34);
        break;
    case 4:
        p.pelvis = angles(14, -10, 0);
        p.chest = angles(20, 14, 0);
        p.head = angles(6, 0, 0);
        arm(0, {0.22f, -0.75f, -0.85f}, {0.1f, -0.55f, 0.75f});
        arm(1, {0.2f, -0.9f, 0.55f}, {-0.15f, 0.55f, 0.95f});
        leg(0, {0.05f, -0.45f, 1}, {0, -1, -0.45f}, 0, 6);
        leg(1, {0.04f, -1, -0.42f}, {0, -0.35f, -1}, 0, 62);
        fingers(2, 2);
        break;
    case 5:
        p.pelvis = angles(-6, 0, 0);
        p.chest = angles(-10, 0, 0);
        p.head = angles(-14, 0, 0);
        arm(0, {0.6f, 0.9f, 0.1f}, {0.25f, 1, 0.1f});
        arm(1, {0.6f, 0.9f, 0.1f}, {0.25f, 1, 0.1f});
        leg(0, {0.18f, -0.7f, 0.75f}, {0.05f, -0.75f, -0.8f}, 8, 50);
        leg(1, {0.16f, -1, -0.15f}, {0.05f, -0.8f, -0.75f}, 8, 55);
        fingers(1, 1);
        break;
    case 6:
        arm(0, {0.12f, -1, 0.25f}, {-0.05f, -0.35f, 1});
        arm(1, {0.12f, -1, 0.25f}, {-0.05f, -0.35f, 1});
        palms(0, {0, -1, 0});
        palms(1, {0, -1, 0});
        leg(0, {0.14f, -0.05f, 1}, {0, -1, 0.05f});
        leg(1, {0.14f, -0.05f, 1}, {0, -1, 0.05f});
        break;
    case 7:
        p.pelvis = angles(-16, 0, 0);
        p.chest = angles(-10, 0, 0);
        p.head = angles(6, 10, 0);
        arm(0, {0.3f, -0.8f, -0.65f}, {0.1f, -1, -0.3f});
        arm(1, {0.15f, -0.6f, 0.8f}, {-0.1f, -0.15f, 1});
        p.hand[0] = along({0.4f, -0.1f, -1}, {0, -1, 0});
        leg(0, {0.18f, 0.1f, 1}, {0.05f, -0.1f, 1}, 12, -72);
        leg(1, {0.15f, 0.75f, 0.9f}, {0, -1, 0.35f}, 8);
        break;
    case 8:
        p.chest = angles(4, 0, 0);
        arm(0, {0.12f, -0.95f, 0.35f}, {-0.35f, -0.35f, 1});
        arm(1, {0.2f, -1, 0.0f}, {0.0f, -1, 0.35f});
        leg(0, {0.12f, -0.02f, 1}, {0, -1, 0});
        leg(1, {0.05f, -1, 0.02f}, {0, -0.06f, -1}, 0, 88);
        break;
    case 9:
        p.pelvis = angles(24, 0, 0);
        p.chest = angles(32, 0, 0);
        p.head = angles(-6, 0, 0);
        arm(0, {0.2f, -0.75f, 0.75f}, {-0.25f, -0.4f, 1});
        arm(1, {0.2f, -0.75f, 0.75f}, {-0.25f, -0.4f, 1});
        leg(0, {0.40f, -0.06f, 1}, {0.0f, -1, -0.62f}, 22);
        leg(1, {0.40f, -0.06f, 1}, {0.0f, -1, -0.62f}, 22);
        break;
    case 10:
        p.pelvis = angles(4, -34, 0);
        p.chest = angles(10, -30, 0);
        p.head = angles(6, -8, 0);
        arm(0, {0.10f, -0.75f, 0.85f}, {-0.35f, 0.85f, 0.75f});
        arm(1, {0.28f, -1, 0.35f}, {-0.45f, 0.95f, 0.65f});
        leg(0, {0.16f, -0.9f, 0.55f}, {0, -1, -0.12f}, 6);
        leg(1, {0.24f, -1, -0.35f}, {0.05f, -0.95f, -0.38f}, 38);
        fingers(2, 2);
        break;
    case 11:
        p.pelvis = angles(8, 30, 0);
        p.chest = angles(14, 48, 0);
        p.head = angles(6, 4, 0);
        arm(1, {0.0f, 0.02f, 1}, {0.0f, 0.02f, 1});
        arm(0, {0.35f, -0.95f, -0.35f}, {-0.1f, 0.6f, 0.85f});
        palms(1, {0, -1, 0});
        leg(0, {0.16f, -0.8f, 0.72f}, {0, -1, -0.18f}, 6);
        leg(1, {0.12f, -1, -0.55f}, {0.05f, -0.9f, -0.5f}, 30, 14);
        fingers(2, 2);
        break;
    case 12:
        p.pelvis = angles(-18, -20, -14);
        p.chest = angles(-22, -14, -16);
        p.head = angles(4, 6, 0);
        arm(0, {0.7f, -0.35f, 0.5f}, {-0.3f, 0.7f, 0.7f});
        arm(1, {0.9f, -0.5f, -0.3f}, {0.6f, -0.6f, 0.4f});
        leg(1, {0.25f, 0.42f, 1}, {0.12f, 0.46f, 1}, 0, -62);
        leg(0, {0.05f, -1, 0.05f}, {0.02f, -1, -0.1f}, 40);
        fingers(2, 2);
        break;
    case 13:
        p.chest = angles(2, 12, 0);
        p.head = angles(0, 6, 0);
        arm(1, {0.05f, 0.06f, 1}, {-0.02f, 0.08f, 1});
        palms(1, {-1, 0, 0});
        leg(0, {0.1f, -1, 0.2f}, {0, -1, -0.05f}, 14);
        fingers(0, 3);
        break;
    case 14:
        p.chest = angles(-2, 0, 4);
        p.head = angles(0, -6, -6);
        arm(1, {0.95f, 0.1f, 0.2f}, {0.25f, 1, 0.15f});
        palms(1, {0, 0, 1});
        leg(0, {0.12f, -1, 0.1f}, {0.02f, -1, -0.05f}, 20);
        fingers(0, 1);
        break;
    case 15:
        p.chest = angles(-4, 0, 0);
        arm(0, {0.75f, -0.8f, -0.28f}, {-0.72f, -0.50f, 0.50f});
        arm(1, {0.75f, -0.8f, -0.28f}, {-0.72f, -0.50f, 0.50f});
        p.hand[0] = along({-0.5f, -0.75f, 0.35f}, {-0.6f, 0.4f, -0.3f});
        p.hand[1] = along({0.5f, -0.75f, 0.35f}, {0.6f, 0.4f, -0.3f});
        leg(0, {0.18f, -1, 0.0f}, {0.08f, -1, -0.03f}, 18);
        leg(1, {0.18f, -1, 0.0f}, {0.08f, -1, -0.03f}, 18);
        break;
    case 16:
        p.chest = angles(-3, 0, 0);
        arm(0, {0.26f, -0.92f, 0.42f}, {-0.93f, 0.16f, 0.32f});
        arm(1, {0.26f, -0.98f, 0.30f}, {-0.93f, 0.34f, 0.30f});
        palms(0, {0, 0.2f, -1});
        palms(1, {0, 0.2f, -1});
        leg(0, {0.13f, -1, 0.0f}, {0.05f, -1, -0.03f}, 16);
        leg(1, {0.13f, -1, 0.0f}, {0.05f, -1, -0.03f}, 16);
        break;
    case 17:
        p.chest = angles(6, 0, 0);
        p.head = angles(12, 10, -4);
        arm(0, {0.10f, -0.94f, 0.42f}, {-0.94f, -0.05f, 0.30f});
        arm(1, {-0.02f, -0.92f, 0.45f}, {-0.16f, 1, 0.30f});
        palms(0, {0, 0.2f, -1});
        palms(1, {-0.4f, 0, -1});
        leg(0, {0.13f, -1, 0.05f}, {0.03f, -1, -0.05f}, 18);
        fingers(0, 7);
        break;
    case 18:
        p.pelvis = angles(76, 0, 0);
        p.chest = angles(70, 0, 0);
        p.head = angles(12, 0, 0);
        arm(1, {0.12f, 0.15f, 1}, {0.0f, 0.12f, 1});
        arm(0, {0.18f, -0.5f, -1}, {0.0f, -0.35f, -1});
        leg(0, {0.06f, -0.28f, -1}, {0.0f, -0.18f, -1}, 0, 95);
        leg(1, {0.06f, -0.42f, -0.9f}, {0.0f, 0.25f, -1}, 0, 105);
        fingers(2, 2);
        break;
    case 19:
        p.pelvis = angles(-90, 0, 0);
        p.chest = angles(-88, 0, 0);
        p.head = angles(-78, 16, 0);
        arm(0, {0.75f, -0.10f, 0.55f}, {0.4f, 0.0f, 1});
        arm(1, {0.7f, -0.05f, -0.75f}, {-0.55f, 0.05f, -0.85f});
        palms(0, {0, 1, 0});
        palms(1, {0, 1, 0});
        leg(0, {0.12f, 0.02f, 1}, {0.05f, 0, 1}, 24, -78);
        leg(1, {0.20f, 0.70f, 0.75f}, {0.0f, -0.72f, 0.75f}, 6, -12);
        break;
    case 20:
        p.pelvis = angles(-2, -16, 0);
        p.chest = angles(-8, -24, 0);
        p.head = angles(4, 0, 0);
        arm(1, {0.42f, 0.95f, -0.05f}, {-0.45f, 0.75f, -0.50f});
        arm(0, {-0.12f, 0.95f, 0.35f}, {-0.62f, 0.72f, -0.32f});
        leg(0, {0.2f, -0.9f, 0.5f}, {0.05f, -1, -0.10f}, 6);
        leg(1, {0.25f, -1, -0.4f}, {0.1f, -0.95f, -0.40f}, 36);
        fingers(2, 2);
        break;
    case 21:
        p.pelvis = angles(0, 18, 12);
        p.chest = angles(-6, 6, -14);
        p.head = angles(-6, -20, -10);
        arm(0, {0.8f, 0.75f, 0.1f}, {-0.25f, 1, 0.1f});
        arm(1, {0.9f, -0.15f, 0.2f}, {0.75f, -0.35f, 0.4f});
        leg(0, {0.02f, -1, 0.02f}, {0.0f, -1, -0.05f}, 20, 30);
        leg(1, {0.55f, -0.55f, 0.6f}, {-0.35f, -0.9f, -0.35f}, 20, 55);
        fingers(1, 1);
        break;
    default: break;
    }
    toGround(p, bd);
    return p;
}

// A left hand held up with its palm to the viewer has its thumb on the viewer's left.
V3 towardsThumb(const Basis& hand, int side) { return hand.x * (side ? 1.f : -1.f); }

void toGround(Pose& p, const Build& b)
{
    const Body o = body(p, b);
    const Lengths l = lengths(b);
    float low = 1e9f;
    for (int i = 0; i < 2; ++i) {
        const float sole = l.ankle * 1.02f;
        const V3 heel = o.ankle[i] - p.foot[i].z * (l.foot * 0.2f), toe = o.ankle[i] + p.foot[i].z * (l.foot * 0.8f);
        low = std::min({low, (heel - p.foot[i].y * sole).y, (toe - p.foot[i].y * sole).y, o.ankle[i].y - 0.13f * o.k, o.knee[i].y - 0.22f * o.k});
        low = std::min({low, o.wrist[i].y - 0.1f * o.k, o.elbow[i].y - 0.15f * o.k});
    }
    low = std::min({low, o.pelvis.y - 0.42f * o.k, o.neck.y - 0.42f * o.k});
    p.root.y -= low;
}

// ------------------------------------------------------------------ posing

std::array<V3, JointCount> joints(const Pose& p, const Build& b)
{
    const Body o = body(p, b);
    std::array<V3, JointCount> j;
    j[Head] = o.skull + p.head.y * 0.98f;
    j[Neck] = o.neck;
    j[Waist] = o.waist + p.chest.y * 0.1f;
    j[Pelvis] = o.pelvis - p.pelvis.y * 0.12f;
    for (int i = 0; i < 2; ++i) {
        j[size_t(ElbowL + i)] = o.elbow[i];
        j[size_t(WristL + i)] = o.wrist[i];
        j[size_t(HandL + i)] = o.wrist[i] + p.hand[i].y * (o.handSize * 1.45f);
        j[size_t(KneeL + i)] = o.knee[i];
        j[size_t(AnkleL + i)] = o.ankle[i];
        j[size_t(ToeL + i)] = o.toe[i];
    }
    return j;
}

namespace {

// The spot on a ball around `c` that is nearest to where the pointer pulls, on the side facing the viewer as before.
V3 onSphere(const V3& c, float r, const V3& now, const V3& to, const V3& view)
{
    V3 d = to - c;
    const float depth = dot(now - c, view); // how far behind (+) or in front (-) of the middle it is
    d = d - view * dot(d, view);            // in the plane of the picture
    const float flat = length(d);
    if (flat >= r)
        return c + d * (r / flat);
    const float z = std::sqrt(std::max(0.f, r * r - flat * flat));
    return c + d + view * (depth > 0 ? z : -z);
}

// Two bones from `a` reaching for `to`; the middle joint stays on its side.
void reach(const V3& a, float l1, float l2, V3 to, V3& first, V3& second)
{
    V3 d = to - a;
    float len = std::clamp(length(d), std::abs(l1 - l2) + 0.02f, l1 + l2 - 0.001f);
    d = normalize(d);
    const V3 mid = first * l1;
    V3 side = mid - d * dot(mid, d);
    if (length(side) < 0.02f) // straight: elbows bend back, knees forward; take what the second bone says
        side = second * -1.f + d * dot(second, d);
    if (length(side) < 1e-3f)
        side = cross(d, V3{1, 0, 0});
    side = normalize(side);
    const float along = (l1 * l1 - l2 * l2 + len * len) / (2 * len);
    const float out = std::sqrt(std::max(0.f, l1 * l1 - along * along));
    const V3 joint = d * along + side * out;
    first = normalize(joint);
    second = normalize(d * len - joint);
}

} // namespace

void drag(Pose& p, const Build& b, int joint, const V3& to, const V3& view, bool whole)
{
    const Body o = body(p, b);
    const Lengths l = lengths(b);
    for (int i = 0; i < 2; ++i) {
        p.upper[i] = normalize(p.upper[i]);
        p.fore[i] = normalize(p.fore[i]);
        p.thigh[i] = normalize(p.thigh[i]);
        p.shin[i] = normalize(p.shin[i]);
    }
    const auto now = joints(p, b)[size_t(std::clamp(joint, 0, int(JointCount) - 1))];
    const int i = joint >= ElbowL ? (joint - ElbowL) % 2 : 0;
    switch (joint) {
    case Head: {
        Turn t(now - o.skull, onSphere(o.skull, length(now - o.skull), now, to, view) - o.skull);
        t(p.head);
        break;
    }
    case Neck:
    case Waist: {
        // Bends the upper body; arms and head go along.
        const V3 from = joint == Neck ? o.waist : o.pelvis;
        const Turn t(now - from, onSphere(from, length(now - from), now, to, view) - from);
        t(p.chest);
        t(p.head);
        if (joint == Waist)
            t(p.pelvis);
        for (int k = 0; k < 2; ++k) {
            p.upper[k] = t(p.upper[k]);
            p.fore[k] = t(p.fore[k]);
            t(p.hand[k]);
            if (joint == Waist) { // the feet stay
                const Body n = body(p, b);
                const V3 ankle = o.ankle[k];
                reach(n.hip[k], l.thigh, l.shin, ankle, p.thigh[k], p.shin[k]);
            }
        }
        break;
    }
    case Pelvis: {
        p.root += to - now;
        if (!whole) {
            p.root.y = std::max(p.root.y, 0.3f * o.k);
            const Body n = body(p, b);
            for (int k = 0; k < 2; ++k)
                reach(n.hip[k], l.thigh, l.shin, o.ankle[k], p.thigh[k], p.shin[k]);
        }
        break;
    }
    case ElbowL:
    case ElbowR: {
        const Turn t(p.upper[i], onSphere(o.shoulder[i], l.upper, now, to, view) - o.shoulder[i]);
        p.upper[i] = normalize(t(p.upper[i]));
        p.fore[i] = normalize(t(p.fore[i]));
        t(p.hand[i]);
        break;
    }
    case WristL:
    case WristR: {
        const V3 before = p.fore[i];
        reach(o.shoulder[i], l.upper, l.fore, to, p.upper[i], p.fore[i]);
        Turn(before, p.fore[i])(p.hand[i]);
        break;
    }
    case HandL:
    case HandR: Turn(p.hand[i].y, onSphere(o.wrist[i], length(now - o.wrist[i]), now, to, view) - o.wrist[i])(p.hand[i]); break;
    case KneeL:
    case KneeR: {
        const Turn t(p.thigh[i], onSphere(o.hip[i], l.thigh, now, to, view) - o.hip[i]);
        p.thigh[i] = normalize(t(p.thigh[i]));
        p.shin[i] = normalize(t(p.shin[i]));
        t(p.foot[i]);
        break;
    }
    case AnkleL:
    case AnkleR: reach(o.hip[i], l.thigh, l.shin, to, p.thigh[i], p.shin[i]); break;
    case ToeL:
    case ToeR: Turn(now - o.ankle[i], onSphere(o.ankle[i], length(now - o.ankle[i]), now, to, view) - o.ankle[i])(p.foot[i]); break;
    default: break;
    }
}

void twist(Pose& p, int joint, float a)
{
    const int i = joint >= ElbowL ? (joint - ElbowL) % 2 : 0;
    auto arm = [&](const V3& axis, bool upper) {
        for (int k = 0; k < 2; ++k) {
            if (upper)
                p.upper[k] = rotated(p.upper[k], axis, a);
            p.fore[k] = rotated(p.fore[k], axis, a);
            p.hand[k].turn(axis, a);
        }
    };
    switch (joint) {
    case Head: p.head.turn(V3(p.head.y), a); break;
    case Neck:
    case Waist: {
        const V3 axis = p.chest.y;
        p.chest.turn(axis, a);
        p.head.turn(axis, a);
        arm(axis, true);
        break;
    }
    case Pelvis: {
        const V3 axis{0, 1, 0}; // the whole figure
        p.pelvis.turn(axis, a);
        p.chest.turn(axis, a);
        p.head.turn(axis, a);
        arm(axis, true);
        for (int k = 0; k < 2; ++k) {
            p.thigh[k] = rotated(p.thigh[k], axis, a);
            p.shin[k] = rotated(p.shin[k], axis, a);
            p.foot[k].turn(axis, a);
        }
        break;
    }
    case ElbowL:
    case ElbowR: {
        const V3 axis = normalize(p.upper[i]);
        p.fore[i] = rotated(p.fore[i], axis, a);
        p.hand[i].turn(axis, a);
        break;
    }
    case WristL: case WristR: case HandL: case HandR: p.hand[i].turn(V3(p.hand[i].y), a); break;
    case KneeL:
    case KneeR: {
        const V3 axis = normalize(p.thigh[i]);
        p.shin[i] = rotated(p.shin[i], axis, a);
        p.foot[i].turn(axis, a);
        break;
    }
    case AnkleL: case AnkleR: case ToeL: case ToeR: p.foot[i].turn(normalize(p.shin[i]), a); break;
    default: break;
    }
}

// ------------------------------------------------------------------ drawing

Camera camera(const Scene& s)
{
    Camera c;
    const float h = reachOf(s);
    c.view = std::clamp(s.lens, 0.03f, 1.2f);
    const float away = h * 0.60f / c.view / std::max(0.05f, s.zoom);
    c.at = s.handOnly ? V3{0, 0.35f, 0} : V3{0, h * 0.5f, 0};
    const V3 dir{std::sin(s.yaw) * std::cos(s.pitch), std::sin(s.pitch), std::cos(s.yaw) * std::cos(s.pitch)};
    c.from = c.at + dir * away;
    // Moving the picture = moving the camera sideways.
    const V3 f = normalize(c.at - c.from), r = normalize(cross(f, V3{0, 1, 0})), u = cross(r, f);
    const V3 by = r * (-s.panX * 2 * away * c.view) + u * (s.panY * 2 * away * c.view);
    c.from += by;
    c.at += by;
    c.view /= std::max(0.001f, s.magnify);
    c.shiftX = s.shiftX;
    c.shiftY = s.shiftY;
    return c;
}

QJsonObject remember(QJsonObject recipe, const QRect& r, const QSize& doc)
{
    recipe["placed"] = QJsonArray{r.x(), r.y(), r.width(), r.height(), doc.width(), doc.height()};
    return recipe;
}

QJsonObject followed(QJsonObject recipe, const QRect& now, const QSize& doc)
{
    const QJsonArray p = recipe.value("placed").toArray();
    if (p.size() < 6 || now.isEmpty() || doc.isEmpty())
        return recipe; // from before places were kept
    double v[6];
    for (int i = 0; i < 6; ++i)
        v[i] = p[i].toDouble();
    if (v[2] < 1 || v[3] < 1 || v[4] < 1 || v[5] < 1)
        return recipe;
    // Made larger or smaller, unless it was turned or squeezed (then only the place counts).
    const double byWidth = now.width() / v[2], byHeight = now.height() / v[3];
    const bool even = std::abs(byWidth - byHeight) <= std::max(0.02 * byHeight, 2 / std::min(v[2], v[3]));
    const double size = !even ? 1 : v[2] > v[3] ? byWidth : byHeight;
    // Its middle was at one place and is at another now; everything else follows from that.
    const double wasX = v[0] + v[2] / 2, wasY = v[1] + v[3] / 2, isX = now.x() + now.width() / 2.0, isY = now.y() + now.height() / 2.0;
    const double grow = size * v[5] / doc.height();
    const double byX = (isX + size * (v[4] / 2 - wasX) - doc.width() / 2.0) * 2 / doc.height();
    const double byY = 1 - (isY + size * (v[5] / 2 - wasY)) * 2 / doc.height();
    QJsonObject c = recipe.value("camera").toObject();
    c["shiftX"] = c.value("shiftX").toDouble() * grow + byX;
    c["shiftY"] = c.value("shiftY").toDouble() * grow + byY;
    c["magnify"] = c.value("magnify").toDouble(1) * grow;
    recipe["camera"] = c;
    return remember(recipe, now, doc);
}

void fit(Scene& s, const QSize& size)
{
    s.zoom = 1;
    s.panX = s.panY = 0;
    s.shiftX = s.shiftY = 0;
    s.magnify = 1;
    if (s.handOnly || size.isEmpty())
        return;
    const auto all = joints(s.pose, s.build);
    for (int step = 0; step < 4; ++step) { // more than once: moving closer changes the perspective
        QRectF box;
        for (const V3& j : all) {
            const QPointF at = project(s, j, size);
            const double r = 0.30 * size.height() * double(s.zoom) / (1.2 * double(s.build.heads));
            box |= QRectF(at.x() - r, at.y() - r, 2 * r, 2 * r);
        }
        s.panX += float((size.width() / 2.0 - box.center().x()) / size.height());
        s.panY += float((size.height() / 2.0 - box.center().y()) / size.height());
        const double more = 0.92 * std::min(size.width() / box.width(), size.height() / box.height());
        const float zoom = std::clamp(float(double(s.zoom) * more), 0.3f, 1.4f);
        s.panX *= zoom / s.zoom;
        s.panY *= zoom / s.zoom;
        s.zoom = zoom;
    }
}

QPointF project(const Scene& s, const V3& p, const QSize& size, float* distance)
{
    const V3 q = camera(s).project(p, float(size.width()) / float(std::max(1, size.height())));
    if (distance)
        *distance = q.z;
    return {(double(q.x) + 1) / 2 * size.width(), (1 - double(q.y)) / 2 * size.height()};
}

V3 unproject(const Scene& s, const QPointF& px, const QSize& size, const V3& depthOf)
{
    const Camera c = camera(s);
    V3 from, dir;
    c.ray(float(px.x() / size.width() * 2 - 1), float(1 - px.y() / size.height() * 2), float(size.width()) / float(std::max(1, size.height())), &from, &dir);
    const V3 f = normalize(c.at - c.from);
    const float z = dot(depthOf - c.from, f);
    return from + dir * (z / std::max(1e-4f, dot(dir, f)));
}

QImage render(const Scene& s, const QSize& size, bool quick)
{
    const Figure fig = build(s);
    const Camera cam = camera(s);
    const int ss = quick ? 1 : 2; // each pixel is worked out this many times across and down
    const int W = size.width() * ss, H = size.height() * ss;
    const float aspect = float(W) / float(std::max(1, H));
    // Only where something can be.
    QRectF box;
    const V3 f = normalize(cam.at - cam.from);
    float nearest = 1e9f, farthest = 0;
    for (const Part& p : fig.parts) {
        const V3 q = cam.project(p.middle, aspect);
        nearest = std::min(nearest, q.z - p.radius);
        farthest = std::max(farthest, q.z + p.radius);
        const float r = p.radius / (std::max(0.05f, q.z - p.radius) * cam.view) * 1.15f;
        box |= QRectF((double(q.x) + 1) / 2 * W - double(r) * H / 2, (1 - double(q.y)) / 2 * H - double(r) * H / 2, double(r) * H, double(r) * H);
    }
    nearest = std::max(0.05f, nearest * 0.98f);
    const V3 light = normalize(V3{std::sin(s.lightYaw) * std::cos(s.lightPitch), std::sin(s.lightPitch), std::cos(s.lightYaw) * std::cos(s.lightPitch)});
    // The light turns with the camera's side, so that it stays where it is while looking around.
    const bool ground = s.ground && !s.handOnly && s.look != Lines;
    const float big = reachOf(s);
    QRect area = box.toAlignedRect().adjusted(-4, -4, 4, 4);
    if (ground)
        area = QRect(0, 0, W, H);
    area &= QRect(0, 0, W, H);
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    if (area.isEmpty())
        return out;
    const QRectF figure = box;

    struct Px {
        float depth = 0; // 0 = nothing
        V3 n;
        int part = -1;
        std::array<float, 4> c{0, 0, 0, 0}; // premultiplied
    };
    std::vector<Px> px(size_t(W) * size_t(area.height()));
    const V3 base{float(s.color.redF()), float(s.color.greenF()), float(s.color.blueF())};
    const V3 center = s.handOnly ? V3{0, 0, 0} : s.pose.root;
    const float pixel = 2 * cam.view / float(H); // size of a pixel at distance 1
    Filters::util::parallelRows(area.height(), [&](int row) {
        const int y = area.top() + row;
        for (int x = area.left(); x <= area.right(); ++x) {
            Px& o = px[size_t(row) * size_t(W) + size_t(x)];
            V3 from, dir;
            cam.ray((float(x) + 0.5f) / float(W) * 2 - 1, 1 - (float(y) + 0.5f) / float(H) * 2, aspect, &from, &dir);
            Hit h;
            if (figure.contains(QPointF(x, y))) {
                const float steep = dot(dir, f);
                h = trace(fig, from, dir, nearest / std::max(0.2f, steep) * 0.9f, farthest / std::max(0.2f, steep) * 1.1f, std::max(0.0004f, pixel * 0.3f));
            }
            if (!h.on) {
                if (!ground || dir.y >= -1e-4f)
                    continue;
                // Its shadow on the ground.
                const V3 p = from + dir * (-from.y / dir.y);
                const float off = length(V3{p.x - center.x, 0, p.z - center.z});
                if (off > big * 1.1f)
                    continue;
                float dark = 0;
                if (!quick)
                    dark = (1 - shadow(fig, p + V3{0, 0.02f, 0}, light, big * 1.5f, 9)) * 0.42f;
                const float close = 1 - openness(fig, p, {0, 1, 0}, 0.45f);
                dark = std::max(dark, close * 0.55f) * (1 - smooth(big * 0.6f, big * 1.1f, off));
                o.c = {0, 0, 0, std::clamp(dark, 0.f, 0.8f)};
                continue;
            }
            o.depth = dot(h.p - cam.from, f);
            o.n = h.n;
            o.part = h.what;
            V3 c;
            const float lit = dot(h.n, light);
            if (s.look == Lines) {
                c = {1, 1, 1};
            } else if (s.look == TwoTone) {
                const float sun = lit > 0 && !quick ? shadow(fig, h.p + h.n * 0.03f, light, 4, 40) : 1;
                const float t = std::clamp((std::min(lit * 3.f, sun * 2 - 0.6f)) * 6.f + 0.5f - 1.2f, 0.f, 1.f);
                c = mix(V3{base.x * 0.52f, base.y * 0.50f, base.z * 0.60f}, base, t);
            } else {
                const float sun = lit > 0 ? lit * (quick ? 1 : shadow(fig, h.p + h.n * 0.03f, light, 4, 12)) : 0;
                const float open = openness(fig, h.p, h.n, 0.35f);
                const float sky = 0.5f + 0.5f * h.n.y, back = std::max(0.f, dot(h.n, V3{-light.x, 0.1f, -light.z}));
                const V3 ambient = mix(V3{0.23f, 0.21f, 0.20f}, V3{0.42f, 0.45f, 0.50f}, sky) * (0.35f + 0.65f * open);
                const V3 r = dir - h.n * (2 * dot(dir, h.n));
                const float shine = std::pow(std::max(0.f, dot(r, light)), 24.f) * 0.10f * (sun > 0 ? 1 : 0);
                c = base * (ambient + V3{1.0f, 0.96f, 0.90f} * (sun * 0.78f) + V3{0.5f, 0.55f, 0.65f} * (back * 0.14f * open)) + V3{shine, shine, shine};
            }
            if (s.guides) {
                const float w = std::max(0.011f * (s.handOnly ? 1.f : big / 7.5f), pixel * o.depth * 0.8f * float(ss)) * s.line;
                float mark = 0;
                for (const Guide& g : fig.guides) {
                    if (g.part != h.what)
                        continue;
                    const V3 q = h.p - g.at;
                    if (length(q) > g.reach || (dot(g.front, g.front) > 0 && dot(h.n, g.front) < 0.05f))
                        continue;
                    // The same width wherever the surface leans.
                    const float lean = std::sqrt(std::max(0.05f, 1 - dot(h.n, g.across) * dot(h.n, g.across)));
                    mark = std::max(mark, 1 - smooth(w * 0.35f, w * 0.75f, std::abs(dot(q, g.across)) / lean));
                }
                c = mix(c, s.look == Lines ? V3{0.35f, 0.55f, 0.85f} : V3{base.x * 0.25f, base.y * 0.22f, base.z * 0.25f}, mark * (s.look == Lines ? 0.9f : 0.6f));
            }
            const float a = s.look == Lines && !s.filled ? 0.f : 1.f;
            o.c = {std::clamp(c.x, 0.f, 1.f) * a, std::clamp(c.y, 0.f, 1.f) * a, std::clamp(c.z, 0.f, 1.f) * a, a};
            if (s.look == Lines && !s.filled && s.guides && c.z > c.x + 0.05f)
                o.c = {c.x, c.y, c.z, 1};
        }
    });
    // Outlines: where the figure ends, or one part is in front of another.
    const float wide = s.look == Clay ? 0 : (s.look == Lines ? 1.5f : 1.1f) * s.line * std::max(1.f, float(H) / 900.f);
    std::vector<float> ink;
    if (wide > 0) {
        ink.assign(px.size(), 0.f);
        const int r = std::max(1, int(std::ceil(wide)));
        const float jump = 0.16f * (s.handOnly ? 0.4f : big / 7.5f);
        Filters::util::parallelRows(area.height(), [&](int row) {
            for (int x = area.left(); x <= area.right(); ++x) {
                const size_t i = size_t(row) * size_t(W) + size_t(x);
                const Px& o = px[i];
                float v = 0;
                for (int dy = -r; dy <= r; ++dy)
                    for (int dx = -r; dx <= r; ++dx) {
                        const float d = std::hypot(float(dx), float(dy));
                        if (d > wide || x + dx < area.left() || x + dx > area.right() || row + dy < 0 || row + dy >= area.height())
                            continue;
                        const Px& q = px[size_t(row + dy) * size_t(W) + size_t(x + dx)];
                        // Drawn on the nearer side, except at the very edge of the figure.
                        const bool edge = (o.depth > 0) != (q.depth > 0);
                        const bool step = o.depth > 0 && q.depth > 0 && q.depth > o.depth + jump * (0.4f + 1.6f * (1 - std::abs(dot(o.n, f))) * d / wide);
                        const bool fold = o.depth > 0 && q.depth > 0 && o.part != q.part && dot(o.n, q.n) < 0.45f && o.depth <= q.depth;
                        if (edge || step || fold)
                            v = std::max(v, std::clamp(wide - d + 0.5f, 0.f, 1.f));
                    }
                ink[i] = v;
            }
        });
    }
    const V3 line{0.08f, 0.08f, 0.10f};
    Filters::util::parallelRows(size.height(), [&](int y) {
        QRgb* to = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < size.width(); ++x) {
            float sum[4] = {0, 0, 0, 0};
            for (int j = 0; j < ss; ++j)
                for (int k = 0; k < ss; ++k) {
                    const int px0 = x * ss + k, py0 = y * ss + j - area.top();
                    if (py0 < 0 || py0 >= area.height())
                        continue;
                    const size_t i = size_t(py0) * size_t(W) + size_t(px0);
                    const Px& o = px[i];
                    const float v = ink.empty() ? 0 : ink[i];
                    sum[0] += o.c[0] * (1 - v) + line.x * v;
                    sum[1] += o.c[1] * (1 - v) + line.y * v;
                    sum[2] += o.c[2] * (1 - v) + line.z * v;
                    sum[3] += o.c[3] * (1 - v) + v;
                }
            const float n = 255.f / float(ss * ss);
            const int a = std::clamp(int(sum[3] * n + 0.5f), 0, 255);
            to[x] = qRgba(std::min(a, int(sum[0] * n + 0.5f)), std::min(a, int(sum[1] * n + 0.5f)), std::min(a, int(sum[2] * n + 0.5f)), a);
        }
    });
    return out;
}

} // namespace PoseFigure
