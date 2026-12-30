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

// Qwen's tokenizer (the text model behind "Describe a Change"), read from a Hugging Face tokenizer.json.
class QwenTokenizer {
public:
    bool load(const QString& tokenizerJson, QString* why);
    std::vector<int64_t> tokens(const QString& text) const; // plain text: special markers in it stay text
    // The chat wrapping the image model was trained with, cut or padded to `length`; mask = 1 for real tokens.
    std::vector<int64_t> prompt(const QString& text, int length, std::vector<int64_t>* mask) const;

private:
    QStringList bpe(const QString& word) const;
    QHash<QString, int> m_vocab, m_ranks;
    QString m_byteChar[256];
};

// Gemma's tokenizer (the text half of Search by Content), read from a SentencePiece model file.
class GemmaTokenizer {
public:
    bool load(const QString& modelFile, QString* why);
    // In small letters, as the model learned it, with the end mark, cut or padded to `length`.
    std::vector<int64_t> encode(const QString& text, int length) const;

private:
    struct Piece {
        int id = 0;
        float score = 0;
    };
    QHash<QByteArray, Piece> m_pieces;
    int m_byte[256] = {}; // for characters that aren't in the list
};

} // namespace Ai
