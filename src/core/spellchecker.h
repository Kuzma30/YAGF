#pragma once
#include <QHash>
#include <QStringList>
#include <memory>
namespace yagf::core {
// Spell checking for the editor, verification and OCR retries. Hunspell is
// used directly when its library and a dictionary for the language are
// installed (the dictionaries of LibreOffice, Firefox and most Linux systems:
// a .aff and a .dic file); Enchant 2 for languages only it has (its Aspell,
// Hspell or Nuspell dictionaries). Both are loaded at run time, so spelling
// stays an optional dependency. Words of the personal dictionary, shared by
// all checkers and kept between sessions, and words ignored this session are
// never misspelled.
class SpellChecker final {
public:
    SpellChecker();
    ~SpellChecker();
    QStringList availableDictionaries() const;
    QStringList activeDictionaries() const;
    QString statusText() const;
    void setLanguages(const QStringList &languages);
    QStringList suggestions(const QString &word) const;
    bool isMisspelled(const QString &word);

    // The personal dictionary (one word a line) and the words ignored this session.
    static QString personalDictionaryPath();
    static bool addToPersonalDictionary(const QString &word);
    static void ignoreWord(const QString &word);
    // Where Hunspell dictionaries are looked for, in order (DICPATH first).
    static QStringList hunspellDirectories();
private:
    struct Dictionaries;
    std::unique_ptr<Dictionaries> dictionaries;
    QHash<QString, bool> cache;
    QStringList requested;
};
}
