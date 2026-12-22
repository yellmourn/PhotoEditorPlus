// CLIP byte-pair tokenizer (the one Stable Diffusion's text encoder expects), read from the model
// pack's vocab.json + merges.txt.
#pragma once

#include <QHash>
#include <QString>

#include <cstdint>
#include <vector>

namespace Ai {

class ClipTokenizer {
public:
    bool load(const QString& vocabPath, const QString& mergesPath, QString* why);
    bool loaded() const { return !m_vocab.isEmpty(); }
    // bos + up to length-2 tokens + eos, padded with `padToken` to `length`.
    std::vector<int64_t> encode(const QString& text, int length = 77, const QString& padToken = "<|endoftext|>") const;
    // The plain token ids of a text, no bos/eos (for the self-checks).
    std::vector<int64_t> tokens(const QString& text) const;

private:
    QStringList bpe(const QString& word) const;
    QHash<QString, int> m_vocab;
    QHash<QString, int> m_ranks; // "a b" -> merge rank
    QString m_byteChar[256];
    mutable QHash<QString, QStringList> m_cache;
};

} // namespace Ai
