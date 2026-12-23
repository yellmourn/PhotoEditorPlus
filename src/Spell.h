#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

// Spelling dictionaries (Hunspell) and hyphenation patterns, built into the program, for the type tools.
// More languages: put <name>.aff + <name>.dic into the Dictionaries folder (dictionaryFolder()).
namespace Spell {

QStringList languages();                       // codes: "en-us", "de"...
QString languageName(const QString& code);     // "English (US)"
QString defaultLanguage();                     // the language last chosen (from the system at first)
void setDefaultLanguage(const QString& code);
QString dictionaryFolder();

bool check(const QString& word, const QString& language);
QStringList suggest(const QString& word, const QString& language);
void ignore(const QString& word);              // until the app closes
void learn(const QString& word);               // Add to dictionary (kept)

struct Word {
    int start = 0, length = 0;
};
// The words of a text (letters with inner apostrophes; numbers, web addresses and {codes} are left out).
QVector<Word> words(const QString& text);
// The first misspelled word at or after `from`; length 0 when there is none.
Word findMistake(const QString& text, int from, const QString& language);

// Positions inside a word where it may be split with a hyphen.
QVector<int> hyphenPoints(const QString& word, const QString& language);

} // namespace Spell
