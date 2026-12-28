#include "spellchecker.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QLocale>
#include <QMutex>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QStringEncoder>

#include <functional>

namespace yagf::core {
namespace {
QString normalizedWord(const QString &word)
{
    return word.normalized(QString::NormalizationForm_C).replace(QChar(0x2019), QLatin1Char('\''));
}

QString dictionaryCode(QString code)
{
    code.replace('-', '_');
    static const QHash<QString, QString> ocrCodes{{"eng", "en"}, {"deu", "de"}, {"ger", "de"},
        {"fra", "fr"}, {"fre", "fr"}, {"spa", "es"}, {"ita", "it"}, {"por", "pt"},
        {"rus", "ru"}, {"ukr", "uk"}, {"jpn", "ja"}, {"kor", "ko"}, {"ara", "ar"},
        {"heb", "he"}, {"chi_sim", "zh_CN"}, {"chi_tra", "zh_TW"}, {"nld", "nl"}, {"pol", "pl"},
        {"bel", "be"}, {"bul", "bg"}, {"ces", "cs"}, {"cze", "cs"}, {"dan", "da"}, {"est", "et"},
        {"fin", "fi"}, {"hrv", "hr"}, {"hun", "hu"}, {"lav", "lv"}, {"lit", "lt"}, {"rum", "ro"},
        {"ron", "ro"}, {"slk", "sk"}, {"slo", "sk"}, {"slv", "sl"}, {"srp", "sr"}, {"swe", "sv"},
        {"tur", "tr"}, {"kaz", "kk"}, {"uzb", "uz"}, {"aze", "az"}};
    const QString lower = code.toLower();
    if (ocrCodes.contains(lower)) return ocrCodes.value(lower);
    if (lower == "ruseng") return QStringLiteral("ru+en");	// Cuneiform's Russian and English together
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    // Tesseract uses ISO 639-2/3; Hunspell generally uses ISO 639-1.
    // Cover installed languages beyond the common aliases above as well.
    const auto language = QLocale::codeToLanguage(lower);
    if (language != QLocale::AnyLanguage && language != QLocale::C) {
        const QString shortCode = QLocale::languageToCode(language, QLocale::ISO639Part1);
        if (!shortCode.isEmpty()) return shortCode;
    }
#endif
    return code;
}

// The script most letters of 'text' are in (Unknown when none).
QChar::Script mainScript(const QString &text)
{
    QHash<int, int> counts;
    for (const QChar c : text)
        if (c.isLetter() && c.script() != QChar::Script_Common && c.script() != QChar::Script_Inherited) counts[c.script()]++;
    int best = QChar::Script_Unknown, most = 0;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it)
        if (it.value() > most) { most = it.value(); best = it.key(); }
    return QChar::Script(best);
}

// The script a dictionary's language is written in, from its own name for
// itself ("українська", "English"); Unknown checks every word.
QChar::Script dictionaryScript(const QString &code)
{
    const QLocale locale(code);
    return locale.language() == QLocale::C ? QChar::Script_Unknown : mainScript(locale.nativeLanguageName());
}

// The personal dictionary and this session's ignored words, for every checker.
struct Personal {
    QMutex lock;
    QSet<QString> words, ignored;
    bool loaded = false;

    bool contains(const QString &word)
    {
        QMutexLocker guard(&lock);
        load();
        const QString lower = word.toLower();
        return words.contains(word) || words.contains(lower) || ignored.contains(word) || ignored.contains(lower);
    }
    void load()
    {
        if (loaded) return;
        loaded = true;
        QFile file(SpellChecker::personalDictionaryPath());
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return;
        for (const auto &line : QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts))
            if (!line.trimmed().isEmpty()) words.insert(normalizedWord(line.trimmed()));
    }
};
Personal &personal()
{
    static Personal shared;
    return shared;
}

// Hunspell's C interface (hunspell/hunspell.h), resolved at run time.
struct HunspellLibrary {
    struct Handle;
    QLibrary library;
    Handle *(*create)(const char *, const char *) = nullptr;
    void (*destroy)(Handle *) = nullptr;
    int (*spell)(Handle *, const char *) = nullptr;
    char *(*encoding)(Handle *) = nullptr;
    int (*suggest)(Handle *, char ***, const char *) = nullptr;
    void (*freeList)(Handle *, char ***, int) = nullptr;
    QHash<QString, QString> files;	// dictionary code -> its path without .aff or .dic

    HunspellLibrary()
    {
        const QList<QPair<QString, int>> names{{"hunspell-1.7", 0}, {"hunspell-1.6", 0}, {"hunspell", -1},
            {"libhunspell", -1}, {"hunspell-1.7", -1}};
        for (const auto &[name, version] : names) {
            if (version >= 0) library.setFileNameAndVersion(name, version);
            else library.setFileName(name);
            if (library.load()) break;
        }
        if (!library.isLoaded()) return;
        create = reinterpret_cast<decltype(create)>(library.resolve("Hunspell_create"));
        destroy = reinterpret_cast<decltype(destroy)>(library.resolve("Hunspell_destroy"));
        spell = reinterpret_cast<decltype(spell)>(library.resolve("Hunspell_spell"));
        encoding = reinterpret_cast<decltype(encoding)>(library.resolve("Hunspell_get_dic_encoding"));
        suggest = reinterpret_cast<decltype(suggest)>(library.resolve("Hunspell_suggest"));
        freeList = reinterpret_cast<decltype(freeList)>(library.resolve("Hunspell_free_list"));
        if (!create || !destroy || !spell) return;
        for (const auto &directory : SpellChecker::hunspellDirectories()) {
            const QDir dir(directory);
            for (const auto &aff : dir.entryList({QStringLiteral("*.aff")}, QDir::Files, QDir::Name)) {
                const QString base = dir.filePath(aff.chopped(4));
                const QString code = aff.chopped(4).replace('-', '_');
                if (!files.contains(code) && QFile::exists(base + ".dic")) files.insert(code, base);
            }
        }
    }
    bool usable() const { return create && destroy && spell; }
};
}

struct SpellChecker::Dictionaries {
    // Enchant 2's stable C ABI.
    struct Broker;
    struct Dictionary;
    using Describe = void (*)(const char *, const char *, const char *, const char *, void *);
    QLibrary library{QStringLiteral("enchant-2"), 2};
    Broker *broker = nullptr;
    Broker *(*init)() = nullptr;
    void (*freeBroker)(Broker *) = nullptr;
    void (*list)(Broker *, Describe, void *) = nullptr;
    Dictionary *(*request)(Broker *, const char *) = nullptr;
    void (*freeDictionary)(Broker *, Dictionary *) = nullptr;
    int (*check)(Dictionary *, const char *, qptrdiff) = nullptr;
    char **(*suggest)(Dictionary *, const char *, qptrdiff, size_t *) = nullptr;
    void (*freeSuggestions)(Dictionary *, char **) = nullptr;
    QStringList enchantCodes;
    HunspellLibrary hunspell;

    // A dictionary in use, from either library.
    struct Loaded {
        std::function<bool(const QString &)> correct;
        std::function<QStringList(const QString &)> suggest;
        std::function<void()> release;
        // Only words in this script are its to judge: one dictionary must not
        // pass, or fail, the words of another language on the same page (the
        // Ukrainian one takes any Latin word).
        QChar::Script script = QChar::Script_Unknown;
        bool judges(QChar::Script word) const { return script == QChar::Script_Unknown || script == word; }
    };
    QVector<Loaded> loaded;
    QStringList available, active;
    QString status;

    Dictionaries()
    {
        init = reinterpret_cast<decltype(init)>(library.resolve("enchant_broker_init"));
        freeBroker = reinterpret_cast<decltype(freeBroker)>(library.resolve("enchant_broker_free"));
        list = reinterpret_cast<decltype(list)>(library.resolve("enchant_broker_list_dicts"));
        request = reinterpret_cast<decltype(request)>(library.resolve("enchant_broker_request_dict"));
        freeDictionary = reinterpret_cast<decltype(freeDictionary)>(library.resolve("enchant_broker_free_dict"));
        check = reinterpret_cast<decltype(check)>(library.resolve("enchant_dict_check"));
        suggest = reinterpret_cast<decltype(suggest)>(library.resolve("enchant_dict_suggest"));
        freeSuggestions = reinterpret_cast<decltype(freeSuggestions)>(library.resolve("enchant_dict_free_string_list"));
        if (init && freeBroker && list && request && freeDictionary && check) broker = init();
        if (broker)
            list(broker, [](const char *code, const char *, const char *, const char *, void *data) {
                static_cast<QStringList *>(data)->append(QString::fromUtf8(code));
            }, &enchantCodes);
        if (hunspell.usable()) available = hunspell.files.keys();
        available += enchantCodes;
        available.removeDuplicates();
        available.sort();
    }

    void clear()
    {
        for (auto &dictionary : loaded) dictionary.release();
        loaded.clear();
        active.clear();
    }
    ~Dictionaries() { clear(); if (broker) freeBroker(broker); }

    QString resolve(const QString &requested) const
    {
        for (const auto &code : available)
            if (code.compare(requested, Qt::CaseInsensitive) == 0) return code;
        // An explicit regional variant should never silently use another region's spelling rules.
        if (requested.contains('_')) return {};
        const QString regional = QLocale(requested).name();
        if (available.contains(regional)) return regional;
        for (const auto &code : available)
            if (code.startsWith(requested + '_', Qt::CaseInsensitive)) return code;
        return {};
    }

    // The dictionary 'code' (as available lists it): Hunspell's own when it has it.
    bool open(const QString &code, QString &backend)
    {
        if (hunspell.usable() && hunspell.files.contains(code)) {
            const QString base = hunspell.files.value(code);
            auto *handle = hunspell.create(QFile::encodeName(base + ".aff").constData(),
                                           QFile::encodeName(base + ".dic").constData());
            if (handle) {
                const QByteArray name = hunspell.encoding ? QByteArray(hunspell.encoding(handle)) : QByteArray("UTF-8");
                auto encoder = std::make_shared<QStringEncoder>(name.constData());
                auto decoder = std::make_shared<QStringDecoder>(name.constData());
                if (encoder->isValid() && decoder->isValid()) {
                    HunspellLibrary *lib = &hunspell;
                    loaded.append({
                        [lib, handle, encoder](const QString &word) {
                            const QByteArray bytes = (*encoder)(word);
                            return !encoder->hasError() && lib->spell(handle, bytes.constData()) != 0;
                        },
                        [lib, handle, encoder, decoder](const QString &word) {
                            QStringList out;
                            if (!lib->suggest || !lib->freeList) return out;
                            const QByteArray bytes = (*encoder)(word);
                            char **list = nullptr;
                            const int n = lib->suggest(handle, &list, bytes.constData());
                            for (int i = 0; i < n; ++i) out.append((*decoder)(QByteArray(list[i])));
                            if (list) lib->freeList(handle, &list, n);
                            return out;
                        },
                        [lib, handle] { lib->destroy(handle); }});
                    loaded.last().script = dictionaryScript(code);
                    backend = QStringLiteral("Hunspell");
                    return true;
                }
                hunspell.destroy(handle);	// an encoding this Qt cannot convert
            }
        }
        if (!broker || !enchantCodes.contains(code)) return false;
        auto *dictionary = request(broker, code.toUtf8().constData());
        if (!dictionary) return false;
        loaded.append({
            [this, dictionary](const QString &word) {
                const QByteArray utf8 = word.toUtf8();
                return check(dictionary, utf8.constData(), utf8.size()) <= 0;
            },
            [this, dictionary](const QString &word) {
                QStringList out;
                if (!suggest || !freeSuggestions) return out;
                const QByteArray utf8 = word.toUtf8();
                size_t count = 0;
                char **list = suggest(dictionary, utf8.constData(), utf8.size(), &count);
                if (!list) return out;
                for (size_t i = 0; i < count; ++i) out.append(QString::fromUtf8(list[i]));
                freeSuggestions(dictionary, list);
                return out;
            },
            [this, dictionary] { freeDictionary(broker, dictionary); }});
        loaded.last().script = dictionaryScript(code);
        backend = QStringLiteral("Enchant");
        return true;
    }
};

SpellChecker::SpellChecker() : dictionaries(std::make_unique<Dictionaries>()) { setLanguages({QStringLiteral("auto")}); }
SpellChecker::~SpellChecker() = default;
QStringList SpellChecker::availableDictionaries() const { return dictionaries->available; }
QStringList SpellChecker::activeDictionaries() const { return dictionaries->active; }
QString SpellChecker::statusText() const { return dictionaries->status; }

QStringList SpellChecker::hunspellDirectories()
{
    QStringList dirs;
    for (const auto &path : qEnvironmentVariable("DICPATH").split(QDir::listSeparator(), Qt::SkipEmptyParts))
        dirs.append(path);
    const QString app = QCoreApplication::applicationDirPath();
    if (!app.isEmpty()) dirs << app + "/dictionaries" << app + "/../share/yagf/dictionaries";
    for (const auto &data : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation))
        dirs << data + "/hunspell" << data + "/myspell" << data + "/myspell/dicts";
    dirs << "/usr/share/hunspell" << "/usr/share/myspell" << "/usr/share/myspell/dicts"
         << "/usr/local/share/hunspell" << "/Library/Spelling" << QDir::homePath() + "/Library/Spelling";
    // LibreOffice's dictionary extensions
    for (const QString root : {"/usr/lib/libreoffice/share/extensions", "/usr/lib64/libreoffice/share/extensions",
                               "/opt/libreoffice/share/extensions", "/Applications/LibreOffice.app/Contents/Resources/extensions"}) {
        const QDir dir(root);
        for (const auto &sub : dir.entryList({QStringLiteral("dict-*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
            dirs << dir.filePath(sub);
    }
    QStringList existing;
    for (const auto &dir : dirs) {
        const QString clean = QDir::cleanPath(dir);
        if (!existing.contains(clean) && QDir(clean).exists()) existing.append(clean);
    }
    return existing;
}

QString SpellChecker::personalDictionaryPath()
{
    const QString override = qEnvironmentVariable("YAGF_PERSONAL_DICTIONARY");
    if (!override.isEmpty()) return override;
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) dir = QDir::homePath() + "/.yagf";
    return dir + "/dictionary.txt";
}

bool SpellChecker::addToPersonalDictionary(const QString &word)
{
    const QString normalized = normalizedWord(word.trimmed());
    if (normalized.isEmpty()) return false;
    auto &shared = personal();
    QMutexLocker guard(&shared.lock);
    shared.load();
    if (shared.words.contains(normalized)) return true;
    shared.words.insert(normalized);
    const QString path = personalDictionaryPath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QStringList sorted(shared.words.cbegin(), shared.words.cend());
    sorted.sort(Qt::CaseInsensitive);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    file.write((sorted.join('\n') + '\n').toUtf8());
    return file.commit();
}

void SpellChecker::ignoreWord(const QString &word)
{
    auto &shared = personal();
    QMutexLocker guard(&shared.lock);
    shared.ignored.insert(normalizedWord(word.trimmed()));
}

void SpellChecker::setLanguages(const QStringList &languages)
{
    QStringList codes;
    for (const auto &language : languages)
        for (const auto &part : language.split('+', Qt::SkipEmptyParts))
            if (part != "auto")
                for (const auto &code : dictionaryCode(part).split('+'))
                    if (!codes.contains(code)) codes.append(code);
    if (codes.isEmpty()) {
        const QString system = dictionaries->resolve(QLocale::system().name());
        codes.append(system.isEmpty() ? QStringLiteral("en") : system);
    }
    if (requested == codes) return;
    requested = codes;
    dictionaries->clear();
    cache.clear();
    QStringList missing, named;
    for (const auto &code : codes) {
        const QString resolved = dictionaries->resolve(code);
        if (resolved.isEmpty()) { missing.append(code); continue; }
        if (dictionaries->active.contains(resolved)) continue;
        QString backend;
        if (!dictionaries->open(resolved, backend)) { missing.append(code); continue; }
        dictionaries->active.append(resolved);
        named.append(QStringLiteral("%1 (%2)").arg(resolved, backend));
    }
    if (!missing.isEmpty()) dictionaries->clear();
    dictionaries->status = dictionaries->available.isEmpty()
        ? QStringLiteral("Spell check needs Hunspell (or Enchant 2) and an installed spelling dictionary.")
        : !missing.isEmpty() ? QStringLiteral("No spelling dictionary for %1.").arg(missing.join(", "))
        : QStringLiteral("Spelling dictionaries: %1").arg(named.join(", "));
}

bool SpellChecker::isMisspelled(const QString &word)
{
    if (dictionaries->loaded.isEmpty() || word.size() <= 1) return false;
    const QString normalized = normalizedWord(word);
    if (personal().contains(normalized)) return false;
    if (cache.contains(normalized)) return cache.value(normalized);
    // misspelled when no dictionary of its script knows it; a word in a
    // script none of them is for is no one's to judge
    const QChar::Script script = mainScript(normalized);
    bool misspelled = false;
    for (const auto &dictionary : dictionaries->loaded) {
        if (!dictionary.judges(script)) continue;
        if (dictionary.correct(normalized)) { misspelled = false; break; }
        misspelled = true;
    }
    if (cache.size() >= 32768) cache.clear();
    cache.insert(normalized, misspelled);
    return misspelled;
}

QStringList SpellChecker::suggestions(const QString &word) const
{
    constexpr int limit = 8;
    const QString normalized = normalizedWord(word);
    QVector<QStringList> candidates;
    const QChar::Script script = mainScript(normalized);
    for (const auto &dictionary : dictionaries->loaded) {
        if (!dictionary.judges(script)) continue;
        QStringList ranked;
        for (const auto &candidate : dictionary.suggest(normalized)) {
            if (!candidate.isEmpty() && candidate != word && !ranked.contains(candidate)) ranked.append(candidate);
            if (ranked.size() == limit) break;
        }
        candidates.append(ranked);
    }
    QStringList result;
    for (int rank = 0; rank < limit; ++rank) {
        for (const auto &list : candidates) {
            if (rank < list.size() && !result.contains(list[rank])) result.append(list[rank]);
            if (result.size() == limit) return result;
        }
    }
    return result;
}

}
