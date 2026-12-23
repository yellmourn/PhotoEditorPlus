#include "Tokenizer.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>
#include <climits>

namespace Ai {

bool ClipTokenizer::load(const QString& vocabPath, const QString& mergesPath, QString* why)
{
    QFile vf(vocabPath), mf(mergesPath);
    if (!vf.open(QIODevice::ReadOnly) || !mf.open(QIODevice::ReadOnly)) {
        if (why)
            *why = "The text model's word list is missing.";
        return false;
    }
    const QJsonObject vocab = QJsonDocument::fromJson(vf.readAll()).object();
    m_vocab.clear();
    m_vocab.reserve(vocab.size());
    for (auto it = vocab.begin(); it != vocab.end(); ++it)
        m_vocab.insert(it.key(), it.value().toInt());
    // CLIP uses the merges after the version line, up to 49152 - 256 - 2 of them.
    const QList<QByteArray> lines = mf.readAll().split('\n');
    m_ranks.clear();
    int rank = 0;
    for (int i = 1; i < lines.size() && rank < 49152 - 256 - 2; ++i) {
        const QString l = QString::fromUtf8(lines[i]).trimmed();
        if (l.isEmpty())
            continue;
        m_ranks.insert(l, rank++);
    }
    // GPT-2's reversible byte -> printable character table.
    int n = 0;
    for (int b = 0; b < 256; ++b) {
        const bool printable = (b >= '!' && b <= '~') || (b >= 0xA1 && b <= 0xAC) || (b >= 0xAE && b <= 0xFF);
        m_byteChar[b] = QString(QChar(printable ? b : 256 + n++));
    }
    m_cache.clear();
    if (m_vocab.isEmpty() || m_ranks.isEmpty()) {
        if (why)
            *why = "The text model's word list couldn't be read.";
        return false;
    }
    return true;
}

QStringList ClipTokenizer::bpe(const QString& word) const
{
    auto cached = m_cache.constFind(word);
    if (cached != m_cache.constEnd())
        return *cached;
    QStringList parts;
    for (int i = 0; i < word.size(); ++i)
        parts << QString(word[i]);
    if (parts.isEmpty())
        return parts;
    parts.last() += "</w>";
    while (parts.size() > 1) {
        int best = INT_MAX, at = -1;
        for (int i = 0; i + 1 < parts.size(); ++i) {
            auto r = m_ranks.constFind(parts[i] + ' ' + parts[i + 1]);
            if (r != m_ranks.constEnd() && *r < best) {
                best = *r;
                at = i;
            }
        }
        if (at < 0)
            break;
        // Merge every occurrence of that pair.
        const QString a = parts[at], b = parts[at + 1];
        QStringList next;
        for (int i = 0; i < parts.size(); ++i) {
            if (i + 1 < parts.size() && parts[i] == a && parts[i + 1] == b) {
                next << a + b;
                ++i;
            } else {
                next << parts[i];
            }
        }
        parts = next;
    }
    m_cache.insert(word, parts);
    return parts;
}

std::vector<int64_t> ClipTokenizer::tokens(const QString& text) const
{
    static const QRegularExpression ws("\\s+");
    static const QRegularExpression pat("<\\|startoftext\\|>|<\\|endoftext\\|>|'s|'t|'re|'ve|'m|'ll|'d|[\\p{L}]+|[\\p{N}]|[^\\s\\p{L}\\p{N}]+",
                                        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    const QString clean = text.simplified().replace(ws, " ").toLower();
    std::vector<int64_t> ids;
    auto it = pat.globalMatch(clean);
    const int unk = m_vocab.value("<|endoftext|>", 49407);
    while (it.hasNext()) {
        const QString piece = it.next().captured(0);
        QString mapped;
        for (char c : piece.toUtf8())
            mapped += m_byteChar[uchar(c)];
        for (const QString& t : bpe(mapped))
            ids.push_back(m_vocab.value(t, unk));
    }
    return ids;
}

std::vector<int64_t> ClipTokenizer::encode(const QString& text, int length, const QString& padToken) const
{
    std::vector<int64_t> t = tokens(text);
    if (int(t.size()) > length - 2)
        t.resize(size_t(length - 2));
    std::vector<int64_t> ids;
    ids.reserve(size_t(length));
    ids.push_back(m_vocab.value("<|startoftext|>", 49406));
    ids.insert(ids.end(), t.begin(), t.end());
    ids.push_back(m_vocab.value("<|endoftext|>", 49407));
    const int pad = m_vocab.value(padToken, 49407);
    while (int(ids.size()) < length)
        ids.push_back(pad);
    return ids;
}

// ------------------------------------------------------------------ Qwen

bool QwenTokenizer::load(const QString& path, QString* why)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *why = "The text model's word list is missing.";
        return false;
    }
    const QJsonObject model = QJsonDocument::fromJson(f.readAll()).object().value("model").toObject();
    const QJsonObject vocab = model.value("vocab").toObject();
    m_vocab.clear();
    m_vocab.reserve(vocab.size());
    for (auto it = vocab.begin(); it != vocab.end(); ++it)
        m_vocab.insert(it.key(), it.value().toInt());
    m_ranks.clear();
    int rank = 0;
    const QJsonArray merges = model.value("merges").toArray();
    m_ranks.reserve(merges.size());
    for (const QJsonValue& v : merges) // "a b" or ["a", "b"]
        m_ranks.insert(v.isArray() ? v.toArray().at(0).toString() + ' ' + v.toArray().at(1).toString() : v.toString(), rank++);
    int n = 0;
    for (int b = 0; b < 256; ++b) {
        const bool printable = (b >= '!' && b <= '~') || (b >= 0xA1 && b <= 0xAC) || (b >= 0xAE && b <= 0xFF);
        m_byteChar[b] = QString(QChar(printable ? b : 256 + n++));
    }
    if (m_vocab.isEmpty() || m_ranks.isEmpty()) {
        *why = "The text model's word list couldn't be read.";
        return false;
    }
    return true;
}

QStringList QwenTokenizer::bpe(const QString& word) const
{
    QStringList parts;
    for (const QChar c : word)
        parts << QString(c);
    while (parts.size() > 1) {
        int best = INT_MAX, at = -1;
        for (int i = 0; i + 1 < parts.size(); ++i) {
            const auto r = m_ranks.constFind(parts[i] + ' ' + parts[i + 1]);
            if (r != m_ranks.constEnd() && *r < best) {
                best = *r;
                at = i;
            }
        }
        if (at < 0)
            break;
        parts[at] += parts[at + 1];
        parts.removeAt(at + 1);
    }
    return parts;
}

std::vector<int64_t> QwenTokenizer::tokens(const QString& text) const
{
    static const QRegularExpression pat(
        "(?i:'s|'t|'re|'ve|'m|'ll|'d)|[^\\r\\n\\p{L}\\p{N}]?\\p{L}+|\\p{N}| ?[^\\s\\p{L}\\p{N}]+[\\r\\n]*|\\s*[\\r\\n]+|\\s+(?!\\S)|\\s+",
        QRegularExpression::UseUnicodePropertiesOption);
    std::vector<int64_t> ids;
    auto it = pat.globalMatch(text.normalized(QString::NormalizationForm_C));
    while (it.hasNext()) {
        QString mapped;
        const QByteArray bytes = it.next().captured(0).toUtf8();
        for (const char c : bytes)
            mapped += m_byteChar[uchar(c)];
        for (const QString& t : bpe(mapped))
            if (const auto v = m_vocab.constFind(t); v != m_vocab.constEnd())
                ids.push_back(*v);
    }
    return ids;
}

std::vector<int64_t> QwenTokenizer::prompt(const QString& text, int length, std::vector<int64_t>* mask) const
{
    constexpr int64_t start = 151644, end = 151645, think = 151667, thinkEnd = 151668, pad = 151643;
    std::vector<int64_t> ids{start}, tail{end};
    auto add = [this](std::vector<int64_t>& to, const QString& t) {
        const std::vector<int64_t> x = tokens(t);
        to.insert(to.end(), x.begin(), x.end());
    };
    add(ids, "user\n");
    add(tail, "\n");
    tail.push_back(start);
    add(tail, "assistant\n");
    tail.push_back(think);
    add(tail, "\n\n");
    tail.push_back(thinkEnd);
    add(tail, "\n\n");
    std::vector<int64_t> body = tokens(text);
    const size_t room = size_t(length) - ids.size() - tail.size();
    if (body.size() > room)
        body.resize(room);
    ids.insert(ids.end(), body.begin(), body.end());
    ids.insert(ids.end(), tail.begin(), tail.end());
    mask->assign(size_t(length), 0);
    std::fill_n(mask->begin(), ids.size(), 1);
    ids.resize(size_t(length), pad);
    return ids;
}

} // namespace Ai
