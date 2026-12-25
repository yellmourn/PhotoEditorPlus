#include "Addon.h"

#include <QJsonArray>
#include <QJsonDocument>

namespace LooseJson {

QJsonValue parse(const QByteArray& text)
{
    QByteArray out;
    out.reserve(text.size());
    qsizetype i = text.startsWith("\xEF\xBB\xBF") ? 3 : 0;
    const qsizetype n = text.size();
    bool quoted = false;
    for (; i < n; ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '\\' && i + 1 < n) {
                out += c;
                out += text[++i];
                continue;
            }
            if (c == '\n' || c == '\r' || c == '\t') { // (allowed by the game)
                out += c == '\t' ? "\\t" : c == '\n' ? "\\n" : "";
                continue;
            }
            quoted = c != '"';
            out += c;
        } else if (c == '/' && i + 1 < n && text[i + 1] == '/') {
            while (i < n && text[i] != '\n')
                ++i;
            out += '\n';
        } else if (c == '/' && i + 1 < n && text[i + 1] == '*') {
            const qsizetype end = text.indexOf("*/", i + 2);
            i = end < 0 ? n : end + 1;
        } else if (c == '}' || c == ']') {
            // A comma before the end of a list
            qsizetype k = out.size() - 1;
            while (k >= 0 && (out[k] == ' ' || out[k] == '\n' || out[k] == '\r' || out[k] == '\t'))
                --k;
            if (k >= 0 && out[k] == ',')
                out.remove(k, 1);
            out += c;
        } else {
            quoted = c == '"';
            out += c;
        }
    }
    QJsonParseError e;
    const QJsonDocument d = QJsonDocument::fromJson(out, &e);
    if (d.isObject())
        return d.object();
    if (d.isArray())
        return d.array();
    return QJsonValue(QJsonValue::Undefined);
}

namespace {
struct Walker {
    const QByteArray& t;
    QHash<QString, Span>& out;
    qsizetype i = 0;

    void space()
    {
        while (i < t.size()) {
            const char c = t[i];
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == ',') {
                ++i;
            } else if (c == '/' && i + 1 < t.size() && t[i + 1] == '/') {
                while (i < t.size() && t[i] != '\n')
                    ++i;
            } else if (c == '/' && i + 1 < t.size() && t[i + 1] == '*') {
                const qsizetype end = t.indexOf("*/", i + 2);
                i = end < 0 ? t.size() : end + 2;
            } else {
                break;
            }
        }
    }
    QByteArray text()
    {
        const qsizetype from = ++i;
        while (i < t.size() && t[i] != '"')
            i += t[i] == '\\' ? 2 : 1;
        const QByteArray s = t.mid(from, i - from);
        ++i;
        return s;
    }
    bool value(const QString& path, int deep)
    {
        space();
        if (i >= t.size() || deep > 60)
            return false;
        const qsizetype from = i;
        const char c = t[i];
        if (c == '{' || c == '[') {
            ++i;
            for (int k = 0;; ++k) {
                space();
                if (i >= t.size())
                    return false;
                if (t[i] == '}' || t[i] == ']') {
                    ++i;
                    break;
                }
                QString name = QString::number(k);
                if (c == '{') {
                    if (t[i] != '"')
                        return false;
                    name = QString::fromUtf8(text());
                    space();
                    if (i >= t.size() || t[i] != ':')
                        return false;
                    ++i;
                }
                if (!value(path.isEmpty() ? name : path + "/" + name, deep + 1))
                    return false;
            }
        } else if (c == '"') {
            text();
        } else {
            while (i < t.size() && !strchr(",]} \r\n\t/", t[i]))
                ++i;
            if (i == from)
                return false;
        }
        out.insert(path, {from, std::min(i, t.size())});
        return true;
    }
};
} // namespace

QHash<QString, Span> spans(const QByteArray& text)
{
    QHash<QString, Span> out;
    Walker w{text, out, text.startsWith("\xEF\xBB\xBF") ? 3 : 0};
    w.value({}, 0);
    return out;
}

} // namespace LooseJson
