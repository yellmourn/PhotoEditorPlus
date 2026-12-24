#include "Gmic.h"

#include "CrashLog.h"
#include "FilterUtil.h"
#include "HighBit.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextDocumentFragment>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Gmic {

namespace {

QString helperPath()
{
    const QString env = qEnvironmentVariable("PEP_GMIC_HOST");
    if (!env.isEmpty())
        return env;
#ifdef Q_OS_WIN
    return QDir(QCoreApplication::applicationDirPath()).filePath("gmic/pepgmic.exe");
#else
    return QDir(QCoreApplication::applicationDirPath()).filePath("gmic/pepgmic");
#endif
}

QString dataFolder() { return QFileInfo(helperPath()).absolutePath(); }

QString ownFolder()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/GMIC";
    QDir().mkpath(dir);
    return dir;
}

// "<b>Black &amp; White</b>" -> "Black & White"
QString plain(QString s)
{
    static const QRegularExpression br("<br\\s*/?>", QRegularExpression::CaseInsensitiveOption), tags("<[^>]*>"),
        number("&#(\\d+);");
    s.replace(br, "\n").remove(tags);
    s.replace("&nbsp;", " ").replace("&lt;", "<").replace("&gt;", ">").replace("&quot;", "\"").replace("&copy;", "\u00A9");
    for (QRegularExpressionMatch m = number.match(s); m.hasMatch(); m = number.match(s))
        s.replace(m.capturedStart(), m.capturedLength(), QChar(m.captured(1).toUShort()));
    s.replace("&amp;", "&");
    static const QRegularExpression letter("&[a-zA-Z]{2,8};"); // accents and the like
    if (letter.match(s).hasMatch())
        s = QTextDocumentFragment::fromHtml(s).toPlainText();
    return s.trimmed();
}

QString unquoted(const QString& s)
{
    const QString t = s.trimmed();
    return t.size() >= 2 && t.startsWith('"') && t.endsWith('"') ? t.mid(1, t.size() - 2) : t;
}

// "\n" in a definition is a line break.
QString unescaped(const QString& s)
{
    QString out;
    for (qsizetype i = 0; i < s.size(); ++i) {
        if (s[i] != '\\' || i + 1 >= s.size()) {
            out += s[i];
            continue;
        }
        const QChar c = s[++i];
        if (c == 'n')
            out += '\n';
        else if (c == 't')
            out += '\t';
        else if (c == 'r')
            out += '\r';
        else if (c == '\\' || c == '"' || c == '\'')
            out += c;
        else if (c >= '0' && c <= '7') {
            int v = 0, n = 0;
            for (; n < 3 && i < s.size() && s[i] >= '0' && s[i] <= '7'; ++n, ++i)
                v = v * 8 + s[i].digitValue();
            --i;
            out += QChar(v);
        } else
            (out += '\\') += c;
    }
    return out;
}

QString quoted(const QString& s)
{
    QString out = "\"";
    for (qsizetype i = 0; i < s.size(); ++i) {
        const QChar c = s[i];
        // (Backslashes from Windows file names and typed text are meant as they are.)
        if (c == '\\')
            out += "\\\\";
        else if (c == '"')
            out += "\\\"";
        else if (c == '\n')
            out += "\\n";
        else if (c == '$')
            out += "\\$";
        else if (c != '\r')
            out += c;
    }
    return out + "\"";
}

// The bracket that closes the one before `from`. Brackets inside quotes don't count, unless that finds none.
qsizetype closing(const QString& s, qsizetype from, QChar open, QChar close, bool minding = true)
{
    for (const bool quotes : {true, false}) {
        if (quotes && !minding)
            continue;
        int depth = 1;
        bool in = false;
        for (qsizetype i = from; i < s.size(); ++i) {
            const QChar c = s[i];
            if (quotes && in) {
                if (c == '\\')
                    ++i;
                else if (c == '"')
                    in = false;
            } else if (quotes && c == '"')
                in = true;
            else if (c == open)
                ++depth;
            else if (c == close && --depth == 0)
                return i;
        }
    }
    return -1;
}

// At commas outside quotes and brackets.
QStringList splitArgs(const QString& s)
{
    QStringList out;
    QString cur;
    bool in = false;
    int depth = 0;
    for (qsizetype i = 0; i < s.size(); ++i) {
        const QChar c = s[i];
        if (in && c == '\\' && i + 1 < s.size()) {
            (cur += c) += s[++i];
            continue;
        }
        if (c == '"')
            in = !in;
        else if (!in && (c == '(' || c == '[' || c == '{'))
            ++depth;
        else if (!in && (c == ')' || c == ']' || c == '}'))
            depth = std::max(0, depth - 1);
        else if (!in && !depth && c == ',') {
            out << cur;
            cur.clear();
            continue;
        }
        cur += c;
    }
    return out << cur;
}

QString number(double v) { return QString::number(v, 'g', 7); }

// One "name = type(...)" of the settings text, starting at `at`.
bool nextParam(const QString& s, qsizetype& at, Param& p)
{
    static const QRegularExpression head("\\s*([^=]*?)\\s*=\\s*([_~]*)([a-zA-Z]+)\\s*([({\\[])");
    static const QRegularExpression visible("_([012])([-+*]?)");
    const QRegularExpressionMatch m = head.match(s, at, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
    if (!m.hasMatch())
        return false;
    const QChar open = m.captured(4)[0];
    const qsizetype start = m.capturedEnd();
    const QChar close = open == '(' ? ')' : open == '[' ? ']' : '}';
    qsizetype end = closing(s, start, open, close);
    if (end < 0)
        return false;
    const QString type = m.captured(3).toLower();
    QString body = s.mid(start, end - start).trimmed();
    if (type == "note" && body.startsWith('"') && !body.endsWith('"')) { // its last quote was forgotten
        end = closing(s, start, open, close, false);
        body = s.mid(start, end - start).trimmed();
    }
    p.name = plain(m.captured(1));
    p.redraws = !m.captured(2).contains('_');
    at = end + 1;
    const QRegularExpressionMatch v = visible.match(s, at, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
    if (v.hasMatch()) {
        p.visible = v.captured(1).toInt();
        p.spread = v.captured(2) == "-" ? 1 : v.captured(2).isEmpty() ? 0 : 2;
        at = v.capturedEnd();
    }
    while (at < s.size() && (s[at] == ',' || s[at].isSpace()))
        ++at;
    if (type == "int" || type == "float") {
        p.type = type == "int" ? Param::Int : Param::Float;
        const QStringList n = body.split(',');
        if (n.size() < 3)
            return false;
        p.min = n[1].toDouble();
        p.max = n[2].toDouble();
        if (p.min > p.max)
            std::swap(p.min, p.max);
        p.def = number(std::clamp(n[0].toDouble(), p.min, p.max));
    } else if (type == "bool") {
        p.type = Param::Bool;
        p.def = body.startsWith("true") || body.startsWith('1') ? "1" : "0";
    } else if (type == "choice") {
        p.type = Param::Choice;
        QStringList c = splitArgs(body);
        bool ok = false;
        int def = c.value(0).trimmed().toInt(&ok);
        if (ok)
            c.removeFirst();
        for (const QString& one : c)
            p.choices << plain(unescaped(unquoted(one)));
        if (p.choices.isEmpty())
            return false;
        p.def = QString::number(ok && def >= 0 && def < p.choices.size() ? def : 0);
    } else if (type == "color") {
        p.type = Param::Color;
        static const QRegularExpression hex("^#([0-9a-fA-F]{6}|[0-9a-fA-F]{8})$");
        if (hex.match(body).hasMatch()) {
            QStringList n;
            for (int i = 1; i + 1 < body.size(); i += 2)
                n << QString::number(body.mid(i, 2).toInt(nullptr, 16));
            p.alpha = n.size() == 4;
            p.def = n.join(',');
        } else {
            const QStringList c = body.split(',');
            int n[4] = {0, 0, 0, 255};
            for (int i = 0; i < 4 && i < c.size(); ++i)
                n[i] = std::clamp(c[i].trimmed().toInt(), 0, 255);
            if (c.size() == 1)
                n[1] = n[2] = n[0];
            p.alpha = c.size() >= 4;
            p.def = QString("%1,%2,%3").arg(n[0]).arg(n[1]).arg(n[2]) + (p.alpha ? "," + QString::number(n[3]) : QString());
        }
    } else if (type == "text") {
        p.type = Param::Text;
        static const QRegularExpression kind("^\\s*([01])\\s*,");
        QString t = body;
        const QRegularExpressionMatch k = kind.match(t);
        if (k.hasMatch()) {
            p.lines = k.captured(1) == "1";
            t = t.mid(k.capturedEnd());
        }
        p.def = unescaped(unquoted(t));
        if (p.def.contains(QRegularExpression("\\\\[0-7]{3}")))
            p.def = unescaped(p.def); // signs written as numbers: "\\251" is the copyright sign
    } else if (type == "file" || type == "filein" || type == "fileout") {
        p.type = Param::File;
        p.save = type == "fileout";
        p.def = unquoted(body);
    } else if (type == "folder") {
        p.type = Param::Folder;
        p.def = unquoted(body);
    } else if (type == "button") {
        p.type = Param::Button;
        p.def = "0";
    } else if (type == "value") {
        p.type = Param::Value;
        p.def = unescaped(unquoted(body));
    } else if (type == "point") {
        p.type = Param::Point;
        const QStringList n = body.split(',', Qt::SkipEmptyParts);
        const auto num = [&](int i, double other) {
            bool ok = false;
            const double x = n.value(i).trimmed().toDouble(&ok);
            return ok && std::isfinite(x) ? x : other;
        };
        const bool none = n.value(0).trimmed() == "nan" && n.value(1).trimmed() == "nan";
        const int removable = int(num(2, 0));
        p.removable = removable != 0;
        p.def = removable < 0 || (removable > 0 && none) ? QString("nan,nan") : number(num(0, 50)) + "," + number(num(1, 50));
        const auto channel = [&](int i, int other) { return std::clamp(int(num(i, other)), 0, 255); };
        const int r = channel(3, 255);
        const int g = n.size() > 4 ? channel(4, r) : r;
        const int b = n.size() > 5 ? channel(5, 0) : n.size() > 4 ? 0 : r;
        p.color = QColor(r, g, b, std::clamp(int(std::abs(num(6, 255))), 0, 255));
        QString radius = n.value(7).trimmed();
        const bool percent = radius.endsWith('%');
        if (percent)
            radius.chop(1);
        bool ok = false;
        const double size = radius.toDouble(&ok);
        if (ok)
            p.radius = percent ? -size : size;
    } else if (type == "note") {
        p.type = Param::Note;
        p.text = unescaped(unquoted(body));
    } else if (type == "link") {
        p.type = Param::Link;
        QStringList a = splitArgs(body);
        if (a.size() >= 3)
            a.removeFirst(); // (how it is lined up)
        p.url = unquoted(a.last());
        p.text = a.size() > 1 ? plain(unquoted(a.first())) : p.url;
    } else if (type == "separator") {
        p.type = Param::Separator;
    } else {
        return false;
    }
    return true;
}

std::vector<Filter> readFilters()
{
    std::vector<Filter> out;
    QFile f(dataFolder() + "/gmic_stdlib.gmic");
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QByteArray all = f.readAll();
    QStringList path;
    QSet<QString> ids;
    bool open = false; // reading the settings of out.back()
    qsizetype at = 0;
    while (at < all.size()) {
        const auto line = [&] {
            qsizetype end = all.indexOf('\n', at);
            if (end < 0)
                end = all.size();
            const QByteArray l = QByteArray::fromRawData(all.constData() + at, end - at);
            at = end + 1;
            return l;
        };
        QByteArray raw = line();
        if (!raw.startsWith("#@gui "))
            continue;
        QByteArray whole(raw.constData() + 6, raw.size() - 6);
        while (whole.endsWith('\\') && at < all.size() && all[at] == '#') {
            whole.chop(1);
            const QByteArray more = line();
            whole.append(more.constData() + 1, more.size() - 1);
        }
        const QString s = QString::fromUtf8(whole).trimmed();
        if (s.startsWith(':')) {
            if (open)
                out.back().settings += s.mid(1).trimmed();
            continue;
        }
        open = false;
        const qsizetype colon = s.indexOf(':');
        if (colon < 0) { // a folder; each _ in front goes one level up first
            qsizetype up = 0;
            for (; up < s.size() && s[up] == '_'; ++up)
                if (!path.isEmpty())
                    path.removeLast();
            const QString name = plain(s.mid(up));
            if (!name.isEmpty())
                path << name;
            continue;
        }
        Filter filter;
        filter.name = plain(s.left(colon));
        QString commands = s.mid(colon + 1).trimmed();
        static const QRegularExpression input(":\\s*([xX.*+vViI-])\\s*$");
        const QRegularExpressionMatch m = input.match(commands);
        if (m.hasMatch()) {
            filter.input = m.captured(1)[0].toLower();
            commands.truncate(m.capturedStart());
        }
        const QStringList c = commands.split(',');
        filter.command = c.value(0).trimmed();
        QString preview = c.size() > 1 ? c[1].trimmed() : filter.command;
        static const QRegularExpression zoom("^([^(]*)\\(([^)]*)\\)([+*]?)$");
        const QRegularExpressionMatch z = zoom.match(preview);
        if (z.hasMatch()) {
            preview = z.captured(1).trimmed();
            bool ok = false;
            const double v = std::abs(z.captured(2).toDouble(&ok));
            // "+" and "*": fine at other sizes too.
            if (ok && z.captured(3).isEmpty())
                filter.zoom = v;
            filter.wholePicture = z.captured(3) == "*";
        }
        filter.preview = preview.isEmpty() ? QString("_none_") : preview;
        const QString top = path.value(0);
        if (filter.name.startsWith('!'))
            filter.name.remove(0, 1);
        // Not filters: the pages about G'MIC itself, and what only makes sense in its own window.
        if (filter.command == "_none_" || filter.command.isEmpty() || top == "About" || filter.name.isEmpty())
            continue;
        filter.category = top.isEmpty() ? QString("Various") : top;
        filter.id = "gmic:" + filter.command;
        if (ids.contains(filter.id))
            filter.id += "/" + filter.name;
        if (ids.contains(filter.id))
            continue;
        ids.insert(filter.id);
        out.push_back(filter);
        open = true;
    }
    // These open windows of their own, play games or fetch something from the internet.
    static const QStringList no = {"fx_curves_interactive", "fx_mask_color", "fx_extract_foreground", "fx_generate_random_portrait",
                                   "fx_gmic_demos", "fx_import_image", "fx_intarsia", "fx_output_565"};
    out.erase(std::remove_if(out.begin(), out.end(), [](const Filter& x) {
        return no.contains(x.command) || x.name.contains("[Interactive]");
    }), out.end());
    return out;
}

QByteArray block(const QByteArray& b)
{
    const quint32 n = quint32(b.size());
    return QByteArray(reinterpret_cast<const char*>(&n), 4) + b;
}

template <class T> void put(QByteArray& to, T v) { to.append(reinterpret_cast<const char*>(&v), sizeof(T)); }

// Brackets and commas mean something in the names G'MIC gets.
QString layerLabel(const Picture& p)
{
    QString name = p.name;
    name.replace('(', '[').replace(')', ']').replace(',', ' ');
    return QString("mode(%1),opacity(%2),pos(%3,%4),name(%5)")
        .arg(p.mode.isEmpty() ? QString("alpha") : p.mode, number(p.opacity * 100)).arg(p.pos.x()).arg(p.pos.y()).arg(name);
}

void appendPicture(QByteArray& to, const Picture& p)
{
    const bool floats = p.image.format() == QImage::Format_RGBA32FPx4;
    const QImage img = floats ? p.image : p.image.convertToFormat(QImage::Format_RGBA8888);
    const int w = img.width(), h = img.height();
    // A picture without transparency goes as plain RGB: many filters are quicker and simpler then.
    bool opaque = true;
    for (int y = 0; y < h && opaque; ++y) {
        const uchar* s = img.constScanLine(y);
        const float* f = reinterpret_cast<const float*>(s);
        for (int x = 0; x < w && opaque; ++x)
            opaque = floats ? f[x * 4 + 3] >= 0.9995f : s[x * 4 + 3] == 255;
    }
    const int c = opaque ? 3 : 4;
    to += block(layerLabel(p).toUtf8());
    put(to, quint32(w));
    put(to, quint32(h));
    put(to, quint32(c));
    put(to, quint8(floats ? 1 : 0));
    const qsizetype at = to.size();
    const qsizetype row = qsizetype(w) * c * (floats ? 4 : 1);
    to.resize(at + row * h);
    for (int y = 0; y < h; ++y) {
        char* o = to.data() + at + row * y;
        const uchar* s = img.constScanLine(y);
        if (!floats) {
            if (c == 4) {
                std::memcpy(o, s, size_t(row));
            } else {
                for (int x = 0; x < w; ++x)
                    std::memcpy(o + x * 3, s + x * 4, 3);
            }
        } else {
            const float* f = reinterpret_cast<const float*>(s);
            for (int x = 0; x < w; ++x)
                for (int k = 0; k < c; ++k) {
                    const float v = f[x * 4 + k] * 255.f;
                    std::memcpy(o + (qsizetype(x) * c + k) * 4, &v, 4);
                }
        }
    }
}

struct In {
    const char* p;
    const char* end;
    bool ok = true;
    template <class T> T num()
    {
        T v{};
        if (end - p < qsizetype(sizeof(T)))
            ok = false;
        if (ok) {
            std::memcpy(&v, p, sizeof(T));
            p += sizeof(T);
        }
        return v;
    }
    QByteArray bytes()
    {
        const quint32 n = num<quint32>();
        if (!ok || end - p < qsizetype(n)) {
            ok = false;
            return {};
        }
        const QByteArray b(p, n);
        p += n;
        return b;
    }
};

bool readPicture(In& in, Picture& out)
{
    const QString label = QString::fromUtf8(in.bytes());
    const quint32 w = in.num<quint32>(), h = in.num<quint32>(), c = in.num<quint32>();
    const quint8 floats = in.num<quint8>();
    const qsizetype row = qsizetype(w) * c * (floats ? 4 : 1);
    if (!in.ok || !w || !h || !c || c > 4 || w > 300000 || h > 300000 || (in.end - in.p) / row < qsizetype(h))
        return in.ok = false;
    out.image = QImage(int(w), int(h), floats ? QImage::Format_RGBA32FPx4 : QImage::Format_RGBA8888);
    if (out.image.isNull())
        return in.ok = false;
    for (quint32 y = 0; y < h; ++y, in.p += row) {
        uchar* o = out.image.scanLine(int(y));
        if (!floats) {
            const uchar* s = reinterpret_cast<const uchar*>(in.p);
            for (quint32 x = 0; x < w; ++x, o += 4, s += c) {
                o[0] = s[0];
                o[1] = c >= 3 ? s[1] : s[0];
                o[2] = c >= 3 ? s[2] : s[0];
                o[3] = c == 4 ? s[3] : c == 2 ? s[1] : 255;
            }
        } else {
            float* f = reinterpret_cast<float*>(o);
            for (quint32 x = 0; x < w; ++x, f += 4) {
                float v[4];
                std::memcpy(v, in.p + qsizetype(x) * c * 4, c * 4);
                for (quint32 k = 0; k < c; ++k)
                    v[k] = std::isfinite(v[k]) ? v[k] / 255.f : 0.f;
                f[0] = v[0];
                f[1] = c >= 3 ? v[1] : v[0];
                f[2] = c >= 3 ? v[2] : v[0];
                f[3] = std::clamp(c == 4 ? v[3] : c == 2 ? v[1] : 1.f, 0.f, 1.f);
            }
        }
    }
    static const QRegularExpression name("name\\(([^)]*)\\)"), pos("pos\\((-?[\\d.]+),(-?[\\d.]+)\\)"), opacity("opacity\\((-?[\\d.]+)\\)"),
        mode("mode\\(([^)]*)\\)");
    if (const auto m = name.match(label); m.hasMatch())
        out.name = m.captured(1);
    if (const auto m = pos.match(label); m.hasMatch())
        out.pos = QPoint(qRound(m.captured(1).toDouble()), qRound(m.captured(2).toDouble()));
    if (const auto m = opacity.match(label); m.hasMatch())
        out.opacity = std::clamp(m.captured(1).toDouble() / 100, 0.0, 1.0);
    if (const auto m = mode.match(label); m.hasMatch())
        out.mode = m.captured(1);
    return true;
}

// "{1}_2{0,0,255}{}_0": the settings after the run. Special characters come as control codes.
void readStatus(const QByteArray& status, Outcome& out)
{
    const char open = 24, close = 25;
    qsizetype at = 0;
    while (at < status.size()) {
        if (status[at] != open) {
            out.values.clear();
            out.visible.clear();
            return;
        }
        const qsizetype end = status.indexOf(close, at);
        if (end < 0)
            break;
        QByteArray v = status.mid(at + 1, end - at - 1);
        v.replace(char(23), '$').replace(char(26), ',').replace(char(28), '"');
        out.values << (v.isEmpty() ? QString() : QString::fromUtf8(v));
        at = end + 1;
        int visible = -1;
        if (at + 1 < status.size() && status[at] == '_' && status[at + 1] >= '0' && status[at + 1] <= '2') {
            visible = status[at + 1] - '0';
            at += 2;
        }
        out.visible << visible;
    }
}

// What G'MIC says is for people who write filters: "*** Error in ./fx_x/ *** Command 'x': ...".
QString inPlainWords(const QString& details)
{
    if (qEnvironmentVariableIsSet("PEP_GMIC_DEBUG"))
        qWarning("G'MIC: %s", qUtf8Printable(details));
    if (details.contains("memory", Qt::CaseInsensitive) || details.contains("Failed to allocate", Qt::CaseInsensitive))
        return "There wasn't enough memory for this filter on a picture this large.";
    if (details.contains("https://", Qt::CaseInsensitive) || details.contains("network", Qt::CaseInsensitive))
        return "This filter needs a file from the internet, which PhotoEditorPlus never fetches for it.";
    if (details.contains("layer", Qt::CaseInsensitive) || details.contains("Undefined image", Qt::CaseInsensitive))
        return "This filter needs more layers than it was given. Try another choice under Input.";
    return "The filter could not finish with these settings.";
}

} // namespace

bool available()
{
    static const bool yes = QFileInfo(helperPath()).isExecutable() && QFileInfo::exists(dataFolder() + "/gmic_stdlib.gmic");
    return yes;
}

const std::vector<Filter>& filters()
{
    static const std::vector<Filter> all = available() ? readFilters() : std::vector<Filter>();
    return all;
}

const Filter* find(const QString& id)
{
    static const QHash<QString, const Filter*> byId = [] {
        QHash<QString, const Filter*> h;
        for (const Filter& f : filters())
            h.insert(f.id, &f);
        return h;
    }();
    return byId.value(id);
}

QStringList categories()
{
    QStringList out;
    for (const Filter& f : filters())
        if (!out.contains(f.category))
            out << f.category;
    return out;
}

std::vector<Param> params(const Filter& f)
{
    std::vector<Param> out;
    qsizetype at = 0;
    while (at < f.settings.size()) {
        Param p;
        if (!nextParam(f.settings, at, p)) {
            CrashLog::note("G'MIC: settings of " + f.command + " not understood at: " + f.settings.mid(at, 60));
            break;
        }
        // Results land in the document; the helper isn't allowed to write files elsewhere.
        if (p.type == Param::Folder || (p.type == Param::File && p.save)) {
            p.type = Param::Value;
            p.def.clear();
        }
        // The pictures of its built-in styles are on G'MIC's web site only: the style comes from another layer.
        if (f.command == "fx_stylize" && p.type == Param::Choice && p.name == "Style" && p.choices.size() > 2)
            p.choices = p.choices.mid(0, 2);
        out.push_back(p);
    }
    return out;
}

QStringList defaults(const std::vector<Param>& ps)
{
    QStringList out;
    for (const Param& p : ps)
        if (p.hasValue())
            out << p.def;
    return out;
}

QString commandLine(const Filter& f, const std::vector<Param>& ps, const QStringList& values, bool preview)
{
    QStringList args;
    qsizetype i = 0;
    // Values can come from a file or an action of someone else: anything that isn't a value of the right kind is replaced,
    // so that nothing in them is ever taken for a command.
    static const QRegularExpression numbers("^(-?(\\d+\\.?\\d*|\\.\\d+)([eE][-+]?\\d+)?|nan)(,(-?(\\d+\\.?\\d*|\\.\\d+)([eE][-+]?\\d+)?|nan))*$");
    for (const Param& p : ps) {
        if (!p.hasValue())
            continue;
        const QString v = i < values.size() && !values[i].isNull() ? values[i] : p.def;
        ++i;
        if (p.type == Param::Text || p.type == Param::File || p.type == Param::Folder || p.type == Param::Value)
            args << quoted(v);
        else
            args << (numbers.match(v).hasMatch() ? v : p.def);
    }
    return (preview ? f.preview : f.command) + (args.isEmpty() ? QString() : " " + args.join(','));
}

QStringList valuesOf(const QJsonObject& params)
{
    QStringList out;
    for (const QJsonValue& v : params.value("values").toArray())
        out << v.toString();
    return out;
}

QStringList describe(const QString& id, const QJsonObject& given)
{
    QStringList out;
    const Filter* f = find(id);
    if (!f)
        return {"This G'MIC filter isn't there any more."};
    const std::vector<Param> ps = params(*f);
    const QStringList values = valuesOf(given);
    qsizetype i = 0;
    for (const Param& p : ps) {
        if (!p.hasValue())
            continue;
        QString v = i < values.size() ? values[i] : p.def;
        ++i;
        if (p.type == Param::Button || p.type == Param::Value || p.name.isEmpty())
            continue;
        if (p.type == Param::Choice)
            v = p.choices.value(v.toInt());
        else if (p.type == Param::Bool)
            v = v == "1" ? "on" : "off";
        out << p.name + ": " + v;
    }
    return out;
}

Picture picture(const QImage& img, const QString& name, const QPoint& pos, double opacity, const QString& mode)
{
    const bool floats = img.format() == QImage::Format_RGBA32FPx4_Premultiplied || img.format() == QImage::Format_RGBA32FPx4;
    Picture p;
    p.image = img.convertToFormat(floats ? QImage::Format_RGBA32FPx4 : QImage::Format_RGBA8888);
    p.name = name;
    p.pos = pos;
    p.opacity = opacity;
    p.mode = mode;
    return p;
}

QImage premultiplied(const QImage& straight)
{
    return straight.convertToFormat(straight.format() == QImage::Format_RGBA32FPx4 ? QImage::Format_RGBA32FPx4_Premultiplied
                                                                                   : QImage::Format_ARGB32_Premultiplied);
}

// ------------------------------------------------------------------ the helper process

Helper::Helper(QObject* parent) : QObject(parent) {}

Helper::~Helper() { drop(); }

void Helper::drop()
{
    if (!m_process)
        return;
    m_process->disconnect(this);
    m_process->kill();
    m_process->waitForFinished(2000);
    delete m_process;
    m_process = nullptr;
    m_in.clear();
}

bool Helper::ensure()
{
    if (m_process && m_process->state() != QProcess::NotRunning)
        return true;
    drop();
    m_process = new QProcess(this);
    m_errors.clear();
    connect(m_process, &QProcess::readyReadStandardOutput, this, &Helper::read);
    connect(m_process, &QProcess::readyReadStandardError, this, [this] { m_errors = (m_errors + m_process->readAllStandardError()).right(4000); });
    connect(m_process, &QProcess::finished, this, &Helper::gone);
    m_process->start(helperPath(), {dataFolder(), ownFolder()});
    return m_process->waitForStarted(15000);
}

quint32 Helper::start(const Request& r)
{
    if (busy())
        cancel();
    const quint32 id = m_next++;
    m_running = id;
    if (!ensure()) {
        // (Told a moment later, so that the caller knows the number first.)
        QTimer::singleShot(0, this, [this, id] {
            if (m_running != id)
                return;
            m_running = 0;
            Outcome o;
            o.error = "The G'MIC helper program could not be started.";
            emit finished(id, o);
        });
        return id;
    }
    QByteArray b;
    qsizetype room = 4096;
    for (const Picture& p : r.pictures)
        room += p.image.sizeInBytes() + 512;
    b.reserve(room);
    put(b, id);
    put(b, r.seed);
    b += block(r.variables.toUtf8());
    b += block(r.command.toUtf8());
    b += block(r.memory);
    put(b, quint32(r.pictures.size()));
    for (const Picture& p : r.pictures)
        appendPicture(b, p);
    QByteArray head;
    put(head, quint64(b.size() + 1));
    head += 'R';
    m_process->write(head);
    m_process->write(b);
    return id;
}

void Helper::cancel()
{
    if (!busy())
        return;
    const quint32 id = m_running;
    m_running = 0;
    if (m_process && m_process->state() == QProcess::Running) {
        QByteArray head;
        put(head, quint64(5));
        head += 'A';
        put(head, id);
        m_process->write(head);
        // Most filters stop at once. One that doesn't would hold up the next: it goes with its process.
        QTimer::singleShot(700, this, [this, id] {
            if (m_process && m_process->property("stopped").toUInt() < id) {
                const quint32 next = m_running;
                drop();
                if (next) {
                    m_running = 0;
                    Outcome o;
                    o.aborted = true;
                    emit finished(next, o);
                }
            }
        });
    }
    Outcome o;
    o.aborted = true;
    emit finished(id, o);
}

void Helper::read()
{
    if (!m_process)
        return;
    m_in += m_process->readAllStandardOutput();
    while (m_in.size() >= 9) {
        quint64 n;
        std::memcpy(&n, m_in.constData(), 8);
        if (n < 1 || n > (quint64(1) << 40)) {
            drop();
            gone();
            return;
        }
        if (quint64(m_in.size()) < 8 + n) {
            if (m_in.capacity() < qsizetype(8 + n))
                m_in.reserve(qsizetype(8 + n));
            return;
        }
        const char kind = m_in[8];
        const QByteArray body = m_in.mid(9, qsizetype(n - 1));
        m_in.remove(0, qsizetype(8 + n));
        message(kind, body);
        if (!m_process)
            return;
    }
}

void Helper::message(char kind, const QByteArray& body)
{
    if (kind != 'P' && kind != 'D' && kind != 'E')
        return;
    In in{body.constData(), body.constData() + body.size()};
    const quint32 id = in.num<quint32>();
    if (kind != 'P')
        m_process->setProperty("stopped", id); // (every run up to this one is over)
    if (id != m_running)
        return;
    if (kind == 'P') {
        emit progress(id, in.num<float>());
        return;
    }
    Outcome o;
    if (kind == 'E') {
        o.aborted = in.num<quint8>() != 0;
        o.details = QString::fromUtf8(in.bytes());
        if (!o.aborted) {
            o.error = inPlainWords(o.details);
            CrashLog::note("G'MIC: " + o.details.left(300));
        }
    } else {
        readStatus(in.bytes(), o);
        o.memory = in.bytes();
        const quint32 n = in.num<quint32>();
        for (quint32 i = 0; i < n && in.ok; ++i) {
            Picture p;
            if (readPicture(in, p))
                o.pictures.push_back(std::move(p));
        }
        o.ok = in.ok;
        if (!o.ok)
            o.error = "The filter's result could not be read.";
    }
    m_running = 0;
    emit finished(id, o);
}

void Helper::gone()
{
    m_in.clear();
    if (!m_running)
        return;
    const quint32 id = m_running;
    m_running = 0;
    Outcome o;
    o.error = "The filter stopped unexpectedly. Your picture was not changed.";
    o.details = QString::fromUtf8(m_errors);
    CrashLog::note("G'MIC helper ended: " + o.details.right(300));
    emit finished(id, o);
}

void Helper::wait(const std::function<bool(float)>& tell)
{
    float percent = -1;
    const auto link = connect(this, &Helper::progress, this, [&](quint32, float p) { percent = p; });
    QElapsedTimer since;
    since.start();
    while (busy()) {
        if (m_process)
            m_process->waitForReadyRead(50);
        else
            QThread::msleep(10);
        read();
        if (busy() && m_process && m_process->state() == QProcess::NotRunning) {
            read();
            gone();
        }
        if (busy() && tell && !tell(percent)) {
            cancel();
            break;
        }
        if (!m_process && busy())
            gone();
    }
    disconnect(link);
}

Outcome run(const Request& r, const std::function<bool(float)>& progress)
{
    Outcome out;
    if (!available()) {
        out.error = "The G'MIC filters aren't installed with this copy of PhotoEditorPlus.";
        return out;
    }
    Helper h;
    QObject::connect(&h, &Helper::finished, &h, [&](quint32, const Outcome& o) { out = o; });
    h.start(r);
    h.wait(progress);
    if (!out.ok && !out.aborted && out.error.isEmpty())
        out.error = "The G'MIC helper program could not be started.";
    return out;
}

// ------------------------------------------------------------------ as ordinary filters

namespace {

thread_local QString t_error;
std::function<bool(float)> g_progress;

struct Kept {
    QByteArray key;
    QImage result;
};
Kept g_kept; // main thread only

QByteArray keyOf(const QString& id, const QJsonObject& params, const QImage& img)
{
    QCryptographicHash h(QCryptographicHash::Md5);
    h.addData(id.toUtf8());
    h.addData(QJsonDocument(QJsonObject{{"v", params.value("values")}}).toJson(QJsonDocument::Compact));
    const qsizetype row = qsizetype(img.width()) * img.depth() / 8;
    for (int y = 0; y < img.height(); ++y)
        h.addData(QByteArray::fromRawData(reinterpret_cast<const char*>(img.constScanLine(y)), row));
    return h.result();
}

bool onMainThread() { return QCoreApplication::instance() && QThread::currentThread() == QCoreApplication::instance()->thread(); }

// The filter's work in Filters::run(): the picture keeps its size here, whatever the filter makes of it.
void apply(const Filter& f, QImage& img, const QJsonObject& given)
{
    t_error.clear();
    if (img.isNull())
        return;
    if (img.format() != QImage::Format_ARGB32_Premultiplied)
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const bool deep = HighBit::filterIsDeep(img);
    QImage result;
    if (onMainThread() && !g_kept.key.isEmpty() && g_kept.key == keyOf(f.id, given, img))
        result = g_kept.result;
    g_kept = {};
    if (result.isNull()) {
        Request r;
        const std::vector<Param> ps = params(f);
        r.command = commandLine(f, ps, valuesOf(given), false);
        r.variables = "_input_layers=1 _output_mode=0 _output_messages=0";
        r.seed = quint32(given.value("seed").toDouble(1));
        QImage in = img;
        if (deep) {
            const Filters::util::FImg floats = Filters::util::toF(img);
            in = QImage(floats.w, floats.h, QImage::Format_RGBA32FPx4_Premultiplied);
            for (int y = 0; y < floats.h; ++y)
                std::memcpy(in.scanLine(y), floats.px(0, y), size_t(floats.w) * 16);
        }
        r.pictures.push_back(picture(in, "Layer"));
        in = QImage();
        const Outcome o = run(r, onMainThread() ? g_progress : std::function<bool(float)>());
        if (!o.ok || o.pictures.empty()) {
            t_error = o.aborted ? QString("Stopped.") : o.ok ? QString("The filter gave no picture back.") : o.error;
            return;
        }
        result = flatten(o.pictures, img.size());
    }
    if (result.format() == QImage::Format_RGBA32FPx4_Premultiplied) {
        Filters::util::FImg floats;
        floats.w = result.width();
        floats.h = result.height();
        floats.d.resize(size_t(floats.w) * floats.h * 4);
        for (int y = 0; y < floats.h; ++y)
            std::memcpy(floats.px(0, y), result.constScanLine(y), size_t(floats.w) * 16);
        Filters::util::fromF(floats, img);
    } else {
        img = result;
    }
}

} // namespace

QImage flatten(const std::vector<Picture>& pictures, const QSize& size)
{
    bool floats = false;
    for (const Picture& p : pictures)
        floats |= p.image.format() == QImage::Format_RGBA32FPx4;
    if (pictures.size() == 1 && pictures[0].image.size() == size && pictures[0].opacity >= 1)
        return premultiplied(pictures[0].image);
    QImage out(size, floats ? QImage::Format_RGBA32FPx4_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    for (auto it = pictures.rbegin(); it != pictures.rend(); ++it) {
        p.setOpacity(it->opacity);
        // One that has another size now stays in the middle, unless the filter put it somewhere.
        const QSize s = it->image.size();
        const QPoint at = it->pos.isNull() && s != size ? QPoint((size.width() - s.width()) / 2, (size.height() - s.height()) / 2) : it->pos;
        p.drawImage(at, it->image);
    }
    return out;
}

void remember(const QString& id, const QJsonObject& params, const QImage& input, const QImage& result)
{
    g_kept.key = keyOf(id, params, input);
    g_kept.result = result;
}

QString lastError() { return t_error; }

void setProgress(const std::function<bool(float)>& progress) { g_progress = progress; }

void addFilters()
{
    std::vector<Filters::Def> defs;
    for (const Filter& f : filters()) {
        Filters::Def d;
        d.id = f.id;
        d.menu = "G'MIC/" + f.category;
        d.name = f.name;
        const Filter* filter = &f; // (the list stays for good)
        d.run = [filter](QImage& img, const QJsonObject& p, const Filters::Context&) { apply(*filter, img, p); };
        defs.push_back(std::move(d));
    }
    Filters::addExternal(std::move(defs));
}

} // namespace Gmic
