#include "MathExpr.h"

#include <cmath>

namespace MathExpr {

namespace {

struct Parser {
    QString s;
    int pos = 0;
    bool ok = true;

    void skip()
    {
        while (pos < s.size() && s[pos].isSpace())
            ++pos;
    }
    bool eat(QChar c)
    {
        skip();
        if (pos < s.size() && s[pos] == c) {
            ++pos;
            return true;
        }
        return false;
    }
    double number()
    {
        skip();
        const int start = pos;
        while (pos < s.size() && (s[pos].isDigit() || s[pos] == '.' || s[pos] == ','))
            ++pos;
        if (start == pos) {
            ok = false;
            return 0;
        }
        bool good = false;
        QString t = s.mid(start, pos - start);
        t.replace(',', '.');
        const double v = t.toDouble(&good);
        if (!good)
            ok = false;
        return v;
    }
    double factor()
    {
        skip();
        if (eat('-'))
            return -factor();
        if (eat('+'))
            return factor();
        if (eat('(')) {
            const double v = expr();
            if (!eat(')'))
                ok = false;
            return v;
        }
        return number();
    }
    double term()
    {
        double v = factor();
        for (;;) {
            if (eat('*') || eat(QChar(0x00D7)) || eat('x') || eat('X'))
                v *= factor();
            else if (eat('/') || eat(QChar(0x00F7))) {
                const double d = factor();
                if (d == 0)
                    ok = false;
                else
                    v /= d;
            } else
                return v;
        }
    }
    double expr()
    {
        double v = term();
        for (;;) {
            if (eat('+'))
                v += term();
            else if (eat('-'))
                v -= term();
            else
                return v;
        }
    }
};

} // namespace

bool evaluate(const QString& textIn, double current, double* result)
{
    QString text = textIn.trimmed();
    // Units people type along with the number.
    for (const char* unit : {"px", "pt", "\u00B0", "in", "cm", "mm"})
        if (text.endsWith(QString::fromUtf8(unit)))
            text.chop(QString::fromUtf8(unit).size());
    bool percentOf = false;
    if (text.endsWith('%')) {
        text.chop(1);
        percentOf = text.startsWith('*') || text.startsWith('/');
    }
    text = text.trimmed();
    if (text.isEmpty())
        return false;
    // A leading *, / (or x) works on the current value: "*2" doubles it.
    // A leading + or - followed by an operator-free number is just a signed number,
    // except "+=" / "-=" style which we don't support; "+10" therefore means 10.
    const QChar first = text[0];
    if (first == '*' || first == '/' || first == QChar(0x00D7) || first == QChar(0x00F7))
        text = QString::number(current, 'g', 12) + text;
    Parser p;
    p.s = text;
    double v = p.expr();
    p.skip();
    if (!p.ok || p.pos != p.s.size() || !std::isfinite(v))
        return false;
    if (percentOf) {
        // "*50%" = half of current.
        Parser q;
        q.s = text.mid(QString::number(current, 'g', 12).size() + 1);
        const double f = q.expr();
        if (!q.ok)
            return false;
        v = first == '/' ? current / (f / 100.0) : current * f / 100.0;
    }
    *result = v;
    return true;
}

} // namespace MathExpr
