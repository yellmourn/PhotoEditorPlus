#include "Spell.h"

#include "hunspell.hxx"
#include "filemgr.hxx"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QLocale>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>
#include <map>
#include <memory>
#include <string>

namespace Spell {
namespace {

std::map<std::string, std::string> g_files; // while a dictionary loads

const std::string* memoryFile(const char* path)
{
    const auto it = g_files.find(path ? path : "");
    return it == g_files.end() ? nullptr : &it->second;
}

QByteArray readFile(const QString& language, const char* ext)
{
    for (const QString& dir : {QStringLiteral(":/spell"), dictionaryFolder()}) {
        QFile f(dir + '/' + language + ext);
        if (f.open(QIODevice::ReadOnly))
            return f.readAll();
    }
    return {};
}

Hunspell* dictionary(const QString& language)
{
    static QHash<QString, std::shared_ptr<Hunspell>> loaded;
    const auto it = loaded.constFind(language);
    if (it != loaded.constEnd())
        return it->get();
    std::shared_ptr<Hunspell> h;
    const QByteArray aff = readFile(language, ".aff"), dic = readFile(language, ".dic");
    if (!aff.isEmpty() && !dic.isEmpty()) {
        g_files["mem.aff"] = aff.toStdString();
        g_files["mem.dic"] = dic.toStdString();
        g_fileMgrMemory = memoryFile;
        h = std::make_shared<Hunspell>("mem.aff", "mem.dic");
        g_fileMgrMemory = nullptr;
        g_files.clear();
    }
    loaded.insert(language, h);
    return h.get();
}

QSet<QString>& learned()
{
    static QSet<QString> words = [] {
        const QStringList l = QSettings().value("spell/words").toStringList();
        return QSet<QString>(l.begin(), l.end());
    }();
    return words;
}

QSet<QString>& ignored()
{
    static QSet<QString> words;
    return words;
}

QString plain(QString w) // typographic apostrophes as the dictionaries write them
{
    return w.replace(QChar(0x2019), '\'');
}

std::string encode(Hunspell* h, const QString& w)
{
    const bool utf8 = h->get_dict_encoding().find("UTF") != std::string::npos || h->get_dict_encoding().empty();
    return utf8 ? w.toStdString() : w.toLatin1().toStdString();
}

} // namespace

QString dictionaryFolder()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Dictionaries";
}

QStringList languages()
{
    QStringList l = {"en-us", "en-gb", "es", "fr", "de", "it", "pt", "nl"};
    const QDir extra(dictionaryFolder());
    for (const QFileInfo& f : extra.entryInfoList({"*.dic"}, QDir::Files))
        if (QFile::exists(f.path() + '/' + f.completeBaseName() + ".aff") && !l.contains(f.completeBaseName()))
            l << f.completeBaseName();
    return l;
}

QString languageName(const QString& code)
{
    static const QHash<QString, QString> names = {
        {"en-us", "English (US)"}, {"en-gb", "English (UK)"}, {"es", "Spanish"}, {"fr", "French"}, {"de", "German"},
        {"it", "Italian"}, {"pt", "Portuguese"}, {"nl", "Dutch"}};
    return names.value(code, code);
}

QString defaultLanguage()
{
    const QString saved = QSettings().value("spell/language").toString();
    const QStringList all = languages();
    if (all.contains(saved))
        return saved;
    const QString sys = QLocale::system().name().toLower().replace('_', '-'); // "en-us"
    if (all.contains(sys))
        return sys;
    const QString base = sys.section('-', 0, 0);
    if (all.contains(base))
        return base;
    return sys == "en-au" || sys == "en-nz" || sys == "en-ie" ? "en-gb" : "en-us";
}

void setDefaultLanguage(const QString& code)
{
    QSettings().setValue("spell/language", code);
}

bool check(const QString& word, const QString& language)
{
    const QString w = plain(word);
    if (w.isEmpty() || learned().contains(w.toLower()) || ignored().contains(w.toLower()))
        return true;
    Hunspell* h = dictionary(language);
    return !h || h->spell(encode(h, w));
}

QStringList suggest(const QString& word, const QString& language)
{
    QStringList out;
    if (Hunspell* h = dictionary(language)) {
        const bool latin = h->get_dict_encoding().find("UTF") == std::string::npos && !h->get_dict_encoding().empty();
        for (const std::string& s : h->suggest(encode(h, plain(word)))) {
            const QString q = latin ? QString::fromLatin1(s.c_str()) : QString::fromStdString(s);
            if (!out.contains(q))
                out << q;
        }
    }
    return out;
}

void ignore(const QString& word) { ignored().insert(plain(word).toLower()); }

void learn(const QString& word)
{
    learned().insert(plain(word).toLower());
    QStringList l(learned().begin(), learned().end());
    l.sort();
    QSettings().setValue("spell/words", l);
}

QVector<Word> words(const QString& text)
{
    QVector<Word> out;
    auto joiner = [](QChar c) { return c == '\'' || c == QChar(0x2019); };
    int i = 0;
    const int n = int(text.size());
    while (i < n) {
        if (text[i] == '{') { // dynamic text codes
            const int e = int(text.indexOf('}', i));
            if (e > 0 && e - i < 12) {
                i = e + 1;
                continue;
            }
        }
        if (text[i].isSpace()) {
            ++i;
            continue;
        }
        // One stretch without spaces: skip web addresses, mail addresses and file paths as a whole.
        int e = i;
        while (e < n && !text[e].isSpace() && text[e] != '{')
            ++e;
        if (e == i)
            e = i + 1;
        const QString chunk = text.mid(i, e - i);
        if (!chunk.contains('@') && !chunk.contains("://") && !chunk.startsWith("www.")) {
            int k = i;
            while (k < e) {
                if (!text[k].isLetter()) {
                    // Digits glued to letters ("3D", "mp3") aren't words.
                    if (text[k].isDigit())
                        while (k < e && text[k].isLetterOrNumber())
                            ++k;
                    else
                        ++k;
                    continue;
                }
                int s = k;
                bool digits = false;
                while (k < e && (text[k].isLetterOrNumber() || text[k].isMark() ||
                                 (joiner(text[k]) && k + 1 < e && text[k + 1].isLetter()))) {
                    digits |= text[k].isDigit();
                    ++k;
                }
                const ushort first = text[s].unicode();
                const bool spaced = !(first >= 0x0E00 && first < 0x0E80) && first < 0x2E80; // no spelling for CJK, Thai
                if (!digits && spaced)
                    out.push_back({s, k - s});
            }
        }
        i = e;
    }
    return out;
}

Word findMistake(const QString& text, int from, const QString& language)
{
    for (const Word& w : words(text))
        if (w.start >= from && !check(text.mid(w.start, w.length), language))
            return w;
    return {};
}

// ---------------------------------------------------------------- hyphenation (Liang's patterns, as in TeX)

namespace {
struct Patterns {
    int left = 2, right = 2, longest = 0;
    QHash<QString, QByteArray> map; // letters -> the numbers between them (length + 1 values)
};

const Patterns& patterns(const QString& language)
{
    static QHash<QString, std::shared_ptr<Patterns>> cache;
    auto& p = cache[language];
    if (p)
        return *p;
    p = std::make_shared<Patterns>();
    const QStringList lines = QString::fromUtf8(readFile(language, ".hyp")).split('\n', Qt::SkipEmptyParts);
    if (lines.isEmpty())
        return *p;
    p->left = lines[0].section(' ', 0, 0).toInt();
    p->right = lines[0].section(' ', 1, 1).toInt();
    for (int i = 1; i < lines.size(); ++i) {
        const int len = lines[i].section(' ', 0, 0).toInt();
        const QString body = lines[i].section(' ', 1);
        if (len < 1)
            continue;
        for (int k = 0; k + len <= body.size(); k += len) {
            QString letters;
            QByteArray values(1, 0);
            for (int j = k; j < k + len; ++j) {
                const QChar c = body[j];
                if (c.isDigit()) {
                    values[values.size() - 1] = char(c.digitValue());
                } else {
                    letters += c == '_' ? QChar('.') : c;
                    values += char(0);
                }
            }
            p->longest = std::max(p->longest, int(letters.size()));
            p->map.insert(letters, values);
        }
    }
    return *p;
}
} // namespace

QVector<int> hyphenPoints(const QString& word, const QString& language)
{
    QVector<int> out;
    if (word.size() < 5)
        return out;
    const Patterns& p = patterns(language);
    if (p.map.isEmpty())
        return out;
    const QString w = '.' + word.toLower() + '.';
    if (w.size() != word.size() + 2)
        return out;
    std::vector<int> v(size_t(w.size()) + 1, 0);
    for (int i = 0; i < w.size(); ++i)
        for (int len = 1; len <= p.longest && i + len <= w.size(); ++len) {
            const auto it = p.map.constFind(w.mid(i, len));
            if (it == p.map.constEnd())
                continue;
            for (int k = 0; k < it->size(); ++k)
                v[size_t(i + k)] = std::max(v[size_t(i + k)], int(it->at(k)));
        }
    for (int i = p.left; i <= word.size() - p.right; ++i)
        if (v[size_t(i + 1)] % 2 == 1)
            out << i;
    return out;
}

} // namespace Spell
