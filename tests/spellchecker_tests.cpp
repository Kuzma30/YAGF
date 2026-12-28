// Hunspell used directly, several languages at once and the personal
// dictionary. Skipped (77) without the Hunspell library or the en_US and
// uk_UA dictionaries.
#include "spellchecker.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using yagf::core::SpellChecker;

int main(int argc, char **argv)
{
    QTemporaryDir home;
    qputenv("YAGF_PERSONAL_DICTIONARY", home.filePath("dictionary.txt").toUtf8());
    QCoreApplication app(argc, argv);
    SpellChecker checker;
    const auto available = checker.availableDictionaries();
    if (!available.contains("en_US") || !available.contains("uk_UA")) {
        std::puts("SKIP: no en_US and uk_UA spelling dictionaries");
        return 77;
    }
    checker.setLanguages({"ukr+eng"});	// as Cuneiform names them
    assert(checker.activeDictionaries() == (QStringList{"uk_UA", "en_US"}));
    std::printf("%s\n", qPrintable(checker.statusText()));
    for (const char *w : {"молоко", "молокко", "milk", "mllk", "recieve", "wrold"}) std::printf("%s %d\n", w, int(checker.isMisspelled(QString::fromUtf8(w))));
    std::fflush(stdout);
    assert(!checker.isMisspelled("молоко") && !checker.isMisspelled("milk"));
    assert(checker.isMisspelled("молокко") && checker.isMisspelled("recieve"));
    assert(checker.suggestions("молокко").contains("молоко"));
    assert(checker.suggestions("recieve").contains("receive"));

    // the personal dictionary: kept in its file and seen by every checker
    assert(checker.isMisspelled("Кунейформ"));
    assert(SpellChecker::addToPersonalDictionary("Кунейформ"));
    assert(!checker.isMisspelled("Кунейформ"));
    QFile file(SpellChecker::personalDictionaryPath());
    assert(file.open(QIODevice::ReadOnly) && QString::fromUtf8(file.readAll()).contains("Кунейформ"));
    SpellChecker other;
    other.setLanguages({"uk"});
    assert(!other.isMisspelled("Кунейформ"));
    // ignored this session only
    assert(other.isMisspelled("ЙЦУКЕН"));
    SpellChecker::ignoreWord("ЙЦУКЕН");
    assert(!other.isMisspelled("ЙЦУКЕН") && !checker.isMisspelled("ЙЦУКЕН"));
    std::puts("spellchecker tests passed");
    return 0;
}
