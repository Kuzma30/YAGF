#include "cuneiformengine.h"
#include "tesseractengine.h"

#include <algorithm>
#include <cmath>
#include <future>

#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

namespace yagf::processing {

namespace {

const QStringList &cuneiform11Languages()
{
    static const QStringList codes{"eng", "ger", "fra", "rus", "swe", "spa", "ita", "ruseng", "ukr",
        "srp", "hrv", "pol", "dan", "por", "dut", "cze", "rum", "hun", "bul", "slv", "lav", "lit",
        "est", "tur"};
    return codes;
}

// ISO 639-1 and Tesseract's ISO 639-2/T codes to Cuneiform's
QString cuneiformCode(QString code)
{
    code = code.trimmed().toLower();
    static const QHash<QString, QString> codes{
        {"en", "eng"}, {"de", "ger"}, {"deu", "ger"}, {"fr", "fra"}, {"ru", "rus"}, {"sv", "swe"},
        {"es", "spa"}, {"it", "ita"}, {"uk", "ukr"}, {"sr", "srp"}, {"hr", "hrv"}, {"pl", "pol"},
        {"da", "dan"}, {"pt", "por"}, {"nl", "dut"}, {"nld", "dut"}, {"cs", "cze"}, {"ces", "cze"},
        {"ro", "rum"}, {"ron", "rum"}, {"hu", "hun"}, {"bg", "bul"}, {"sl", "slv"}, {"lv", "lav"},
        {"lt", "lit"}, {"et", "est"}, {"tr", "tur"}};
    return codes.value(code, code);
}

// Whether this cuneiform straightens and turns pages itself (cuneiform-ai
// 1.2 and later: --deskew, --orientation): its usage text, printed when it
// is run without arguments, says so.
// The usage text of this cuneiform, read once.
QByteArray usageOf(const QString &executable)
{
    static QHash<QString, QByteArray> known;
    static QMutex mutex;
    QMutexLocker lock(&mutex);
    auto found = known.constFind(executable);
    if (found != known.constEnd()) return *found;
    QProcess process;
    process.start(executable, {});
    QByteArray usage;
    if (process.waitForFinished(5000))
        usage = process.readAllStandardOutput() + process.readAllStandardError();
    else {
        process.kill();
        process.waitForFinished();
    }
    known.insert(executable, usage);
    return usage;
}

bool turnsPages(const QString &executable) { return usageOf(executable).contains("--deskew"); }

// Whether it gives each letter's confidence in its TSV (--char-confs, cuneiform-ai 1.2.9).
bool ratesLetters(const QString &executable) { return usageOf(executable).contains("--char-confs"); }

// Whether it reads several pages at once (--jobs, cuneiform-ai's multithread branch).
bool readsPagesAtOnce(const QString &executable) { return usageOf(executable).contains("--jobs"); }

QStringList jobArguments(const QString &executable, qsizetype pages)
{
    if (pages < 2 || !readsPagesAtOnce(executable)) return {};
    return {QStringLiteral("--jobs"), QString::number(std::min<qsizetype>(pages, CuneiformEngine::pagesAtOnce()))};
}

// Runs cuneiform on 'pages' pages in 'folder': its standard output. Each
// "Page 1 of 1" it prints of several files is a page read, for 'progress'.
std::expected<QByteArray, OcrError> runCuneiform(const QString &executable, const QStringList &arguments,
    const QString &folder, qsizetype pages, std::stop_token stop, const OcrProgress &progress)
{
    if (stop.stop_requested()) return std::unexpected(OcrError{{}, true});
    QProcess process;
    process.setWorkingDirectory(folder);
    process.start(executable, arguments);
    if (!process.waitForStarted(10'000))
        return std::unexpected(OcrError{QStringLiteral("Could not start cuneiform: %1").arg(process.errorString())});
    QElapsedTimer timer;
    timer.start();
    QByteArray output;
    qsizetype told = 0;
    while (process.state() != QProcess::NotRunning) {
        if (stop.stop_requested() || timer.elapsed() > 180'000 * qint64(pages)) {
            process.kill();
            process.waitForFinished(2000);
            if (stop.stop_requested()) return std::unexpected(OcrError{{}, true});
            return std::unexpected(OcrError{QStringLiteral("Cuneiform timed out.")});
        }
        process.waitForFinished(100);
        output += process.readAllStandardOutput();
        if (const qsizetype done = std::min(pages, output.count(": Page ")); progress && done > told) {
            told = done;
            progress(QStringLiteral("Reading pages with Cuneiform"), int(done), int(pages));
        }
    }
    output += process.readAllStandardOutput();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return std::unexpected(OcrError{QStringLiteral("Cuneiform failed: %1")
            .arg(QString::fromUtf8(process.readAllStandardError()).trimmed())});
    return output;
}

// What Cuneiform said of a page it prepared, and the page black and white
CuneiformEngine::Preparation preparationFrom(const QString &said, const QByteArray &png, const QSize &size)
{
    CuneiformEngine::Preparation prepared;
    prepared.settings.restoredPng = png;
    // the restored page lies over the original pixel for pixel
    prepared.settings.restorationGeometry.sourceSize = size;
    // "skew of 3.00 degrees straightened" (Cuneiform turns it clockwise by
    // that, YAGF by minus deskewDegrees), "turned 90 degrees" (clockwise)
    static const QRegularExpression skew(QStringLiteral("skew of (-?[0-9.]+) degrees straightened"));
    static const QRegularExpression turn(QStringLiteral("(?:^|, )turned (90|180|270) degrees"), QRegularExpression::MultilineOption);
    QStringList notes;
    if (const auto match = turn.match(said); match.hasMatch()) {
        prepared.settings.quarterTurns = match.captured(1).toInt() / 90;
        notes << QStringLiteral("turned %1°").arg(match.captured(1));
    }
    if (const auto match = skew.match(said); match.hasMatch()) {
        const double degrees = match.captured(1).toDouble();
        if (std::isfinite(degrees) && std::abs(degrees) <= 15) {
            prepared.settings.deskewDegrees = -std::round(degrees * 10) / 10;
            notes << QStringLiteral("straightened by %1°").arg(degrees, 0, 'f', 1);
        }
    }
    if (said.contains(QStringLiteral("read as its negative"))) notes << QStringLiteral("made positive");
    prepared.note = notes.join(QStringLiteral(", "));
    return prepared;
}

} // namespace

namespace {

// What cuneiform -l prints (it exits with 1 here).
std::expected<QString,QString> languageListing()
{
    if (QStandardPaths::findExecutable(QStringLiteral("cuneiform")).isEmpty())
        return std::unexpected(QStringLiteral("cuneiform is not installed or is not on PATH."));
    QProcess process;
    process.start(QStringLiteral("cuneiform"), {QStringLiteral("-l")});
    if (!process.waitForFinished(5000)) {
        process.kill();
        process.waitForFinished();
        return std::unexpected(QStringLiteral("cuneiform -l did not answer."));
    }
    return QString::fromUtf8(process.readAllStandardOutput() + process.readAllStandardError());
}

} // namespace

QStringList installedCuneiformCombinations()
{
    const auto output = languageListing();
    if (!output) return {};
    // "Combined languages: ukr+eng ukr+rus ... (any languages join with +)."
    static const QRegularExpression line(QStringLiteral("Combined languages:([^(\\n]*)"));
    const auto match = line.match(*output);
    QStringList codes;
    if (match.hasMatch())
        for (QString code : match.captured(1).split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
            code.remove(QLatin1Char('.'));
            if (code.contains(QLatin1Char('+')) && !codes.contains(code)) codes.append(code);
        }
    return codes;
}

std::expected<QStringList,QString> installedCuneiformLanguages()
{
    const auto listing = languageListing();
    if (!listing) return std::unexpected(listing.error());
    // "Supported languages: eng ger fra ... tur."
    const QString &output = *listing;
    static const QRegularExpression line(QStringLiteral("Supported languages:([^\\n]*)"));
    const auto match = line.match(output);
    if (!match.hasMatch())
        return std::unexpected(QStringLiteral("cuneiform -l gave no language list."));
    QStringList codes;
    for (QString code : match.captured(1).split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        code.remove(QLatin1Char('.'));
        if (!code.isEmpty() && !codes.contains(code)) codes.append(code);
    }
    return codes;
}

QString cuneiformLanguageName(const QString &code)
{
    static const QHash<QString, QString> names{
        {"auto", "Automatic"}, {"eng", "English"}, {"ger", "German"}, {"fra", "French"}, {"rus", "Russian"},
        {"swe", "Swedish"}, {"spa", "Spanish"}, {"ita", "Italian"}, {"ruseng", "Russian and English"},
        {"ukr", "Ukrainian"}, {"srp", "Serbian"}, {"hrv", "Croatian"}, {"pol", "Polish"},
        {"dan", "Danish"}, {"por", "Portuguese"}, {"dut", "Dutch"}, {"cze", "Czech"},
        {"rum", "Romanian"}, {"hun", "Hungarian"}, {"bul", "Bulgarian"}, {"slv", "Slovenian"},
        {"lav", "Latvian"}, {"lit", "Lithuanian"}, {"est", "Estonian"}, {"tur", "Turkish"}};
    if (code.contains(QLatin1Char('+'))) {
        QStringList parts;
        for (const auto &part : code.split(QLatin1Char('+'), Qt::SkipEmptyParts))
            parts.append(names.value(part, part));
        return parts.join(QStringLiteral(" + "));
    }
    return names.value(code, code);
}

QStringList cuneiformChosenLanguages(const QString &language)
{
    const QString chosen = CuneiformEngine::modelLanguage(language);
    // rus and eng checked apart are read as ruseng: keep them shown apart
    if (chosen == QStringLiteral("ruseng") && CuneiformEngine::readsSeveralLanguages()
        && !language.contains(QStringLiteral("ruseng")))
        return {QStringLiteral("rus"), QStringLiteral("eng")};
    return chosen.split(QLatin1Char('+'), Qt::SkipEmptyParts);
}

bool CuneiformEngine::knownLanguage(const QString &code)
{
    static const QStringList installed = [] {
        auto languages = installedCuneiformLanguages();
        return languages && !languages->isEmpty() ? *languages : cuneiform11Languages();
    }();
    return installed.contains(code);
}

QString CuneiformEngine::modelLanguage(const QString &language)
{
    const auto selected = language.trimmed();
    if (selected == QStringLiteral("auto") && findsLanguage()) return selected;
    if (selected.isEmpty() || selected == QStringLiteral("auto")) return QStringLiteral("eng");
    QStringList codes;
    for (const auto &part : selected.split(QLatin1Char('+'), Qt::SkipEmptyParts))
        codes.append(cuneiformCode(part));
    QStringList known;
    for (const auto &code : codes)
        if (knownLanguage(code) && !known.contains(code)) known.append(code);
    if (known.isEmpty()) return QStringLiteral("eng");
    // Russian with English is one language of Cuneiform's
    const bool ruseng = known.contains(QStringLiteral("rus")) && known.contains(QStringLiteral("eng"));
    if (ruseng && known.size() == 2) return QStringLiteral("ruseng");
    if (known.size() > 1 && readsSeveralLanguages()) return known.join(QLatin1Char('+'));
    // an older Cuneiform reads one language a page
    return ruseng ? QStringLiteral("ruseng") : known.first();
}

std::expected<core::OcrPage, OcrError> CuneiformEngine::parseTsv(
    const QByteArray &tsv, const QSize &imageSize, const OcrOptions &options)
{
    auto page = TesseractEngine::parseTsv(tsv, imageSize, options);
    if (!page) {
        if (tsv.trimmed().isEmpty() || !tsv.startsWith("level\t"))
            return std::unexpected(OcrError{QStringLiteral("Cuneiform returned no TSV: this Cuneiform may lack the tsv format (cuneiform-ai has it).")});
        return page;
    }
    page->engineId = QStringLiteral("cuneiform");
    return page;
}

bool CuneiformEngine::findsLanguage()
{
    static QHash<QString, bool> known;
    static QMutex mutex;
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
    if (executable.isEmpty()) return false;
    QMutexLocker lock(&mutex);
    auto found = known.constFind(executable);
    if (found != known.cend()) return *found;
    QProcess process;
    process.start(executable, {QStringLiteral("-l")});
    bool finds = false;
    if (process.waitForFinished(5000)) {
        static const QRegularExpression line(QStringLiteral("^\\s*auto\\s"), QRegularExpression::MultilineOption);
        finds = line.match(QString::fromUtf8(process.readAllStandardOutput() + process.readAllStandardError())).hasMatch();
    } else {
        process.kill();
        process.waitForFinished();
    }
    known.insert(executable, finds);
    return finds;
}

bool CuneiformEngine::readsSeveralLanguages()
{
    static QHash<QString, bool> known;
    static QMutex mutex;
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
    if (executable.isEmpty()) return false;
    QMutexLocker lock(&mutex);
    auto found = known.constFind(executable);
    if (found != known.cend()) return *found;
    QProcess process;
    process.start(executable, {QStringLiteral("-l")});
    bool several = false;
    if (process.waitForFinished(5000)) {
        static const QRegularExpression line(QStringLiteral("^\\s*A\\+B\\s"), QRegularExpression::MultilineOption);
        several = line.match(QString::fromUtf8(process.readAllStandardOutput() + process.readAllStandardError())).hasMatch();
    } else {
        process.kill();
        process.waitForFinished();
    }
    known.insert(executable, several);
    return several;
}

std::expected<QByteArray, OcrError> CuneiformEngine::run(const QImage &image, const OcrOptions &options,
    const QString &format, const QStringList &extra, std::stop_token stop)
{
    runDetails = {};
    structuredOutput = {};
    if (stop.stop_requested()) return std::unexpected(OcrError{{}, true});
    if (image.isNull() || options.pageNumber < 1)
        return std::unexpected(OcrError{QStringLiteral("Invalid OCR image or options.")});
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
    if (executable.isEmpty())
        return std::unexpected(OcrError{QStringLiteral("cuneiform is not installed or is not on PATH.")});
    QTemporaryDir temporary;
    if (!temporary.isValid())
        return std::unexpected(OcrError{QStringLiteral("Could not create OCR temporary files.")});
    const QString imagePath = temporary.filePath(QStringLiteral("input.bmp"));
    const QString outputPath = temporary.filePath(QStringLiteral("output.") + format);
    if (!savePage(image, imagePath))
        return std::unexpected(OcrError{QStringLiteral("Could not prepare the OCR image.")});
    const QString language = modelLanguage(options.language);
    QStringList arguments{QStringLiteral("-l"), language, QStringLiteral("-f"), format,
        QStringLiteral("-o"), outputPath};
    if (options.singleTextLine) arguments << QStringLiteral("--singlecolumn");
    arguments << extra;
    // YAGF straightens and turns the page before (Preprocess), and the word
    // boxes have to fit the image it shows
    if (turnsPages(executable))
        arguments << QStringLiteral("--deskew") << QStringLiteral("off")
                  << QStringLiteral("--orientation") << QStringLiteral("off");
    arguments << imagePath;
    QProcess process;
    process.setWorkingDirectory(temporary.path());
    process.start(executable, arguments);
    if (!process.waitForStarted(10'000))
        return std::unexpected(OcrError{QStringLiteral("Could not start cuneiform: %1").arg(process.errorString())});
    QElapsedTimer timer;
    timer.start();
    const int timeout = options.timeoutMs > 0 ? options.timeoutMs : 180'000;
    while (process.state() != QProcess::NotRunning) {
        if (stop.stop_requested() || timer.elapsed() > timeout) {
            process.kill();
            process.waitForFinished(2000);
            if (stop.stop_requested()) return std::unexpected(OcrError{{}, true});
            return std::unexpected(OcrError{QStringLiteral("Cuneiform timed out.")});
        }
        process.waitForFinished(100);
    }
    const QString diagnostics = QString::fromUtf8(process.readAllStandardError()).trimmed();
    // -l auto: "Language rus (Russian, found by reading; -l gives it)."
    QString used = language;
    if (language == QStringLiteral("auto")) {
        static const QRegularExpression found(QStringLiteral("^Language ([a-z]{3,8}) \\("), QRegularExpression::MultilineOption);
        const auto match = found.match(QString::fromUtf8(process.readAllStandardOutput()));
        if (match.hasMatch() && knownLanguage(match.captured(1))) used = match.captured(1);
        structuredOutput["language_found"] = used != language;
    }
    runDetails["elapsed_ms"] = static_cast<qint64>(timer.elapsed());
    QFile file(outputPath);
    const QByteArray output = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    structuredOutput["engine"] = "cuneiform";
    structuredOutput["language"] = used;
    structuredOutput["stderr"] = diagnostics;
    structuredOutput["exit_code"] = process.exitCode();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return std::unexpected(OcrError{QStringLiteral("Cuneiform failed: %1").arg(diagnostics)});
    return output;
}

std::expected<RecognitionResult, OcrError> CuneiformEngine::recognizeResult(
    const QImage &image, const OcrOptions &options, std::stop_token stop)
{
    if (options.progress) options.progress(QStringLiteral("Reading text with Cuneiform"), 0, 0);
    QStringList letters;
    if (const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
        !executable.isEmpty() && ratesLetters(executable)) letters << QStringLiteral("--char-confs");
    std::expected<QByteArray, OcrError> tsv;
    if (options.outputReadAhead.isEmpty()) tsv = run(image, options, QStringLiteral("tsv"), letters, stop);
    else {	// read before, with other pages (readPages)
        tsv = options.outputReadAhead;
        runDetails = {{"read_ahead", true}};
        structuredOutput = {{"engine", "cuneiform"}, {"language", modelLanguage(options.language)}, {"exit_code", 0}, {"read_ahead", true}};
    }
    structuredOutput["format"] = "tesseract-tsv";
    if (tsv) structuredOutput["tsv"] = QString::fromUtf8(*tsv);
    if (!tsv) return std::unexpected(tsv.error());
    OcrOptions resolved = options;
    // the page keeps the language read, or the one -l auto found
    resolved.language = structuredOutput["language"].toString();
    if (resolved.language.isEmpty()) resolved.language = modelLanguage(options.language);
    auto page = parseTsv(*tsv, image.size(), resolved);
    if (!page) return std::unexpected(page.error());
    auto result = recognitionFromPage(*page);
    result.provenance.model = QStringLiteral("cuneiform-") + resolved.language;
    result.provenance.task = "ocr";
    result.structuredOutput = structuredOutput;
    return result;
}

bool CuneiformEngine::preparesPages()
{
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
    return !executable.isEmpty() && usageOf(executable).contains("--prepare-only");
}

std::expected<CuneiformEngine::Preparation, OcrError> CuneiformEngine::preparePage(
    const QImage &image, const QString &language, std::stop_token stop)
{
    if (image.isNull()) return std::unexpected(OcrError{QStringLiteral("Invalid OCR image.")});
    QTemporaryDir temporary;
    if (!temporary.isValid())
        return std::unexpected(OcrError{QStringLiteral("Could not create OCR temporary files.")});
    const PageFile page{temporary.filePath(QStringLiteral("input.bmp")), image.size()};
    if (!savePage(image, page.path))
        return std::unexpected(OcrError{QStringLiteral("Could not prepare the OCR image.")});
    auto prepared = preparePages({page}, language, stop);
    if (!prepared) return std::unexpected(prepared.error());
    if (!prepared->first())
        return std::unexpected(OcrError{QStringLiteral("Cuneiform did not write the prepared page.")});
    return std::move(*prepared->first());
}

std::expected<QVector<std::optional<CuneiformEngine::Preparation>>, OcrError> CuneiformEngine::preparePages(
    const QVector<PageFile> &pages, const QString &language, std::stop_token stop)
{
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
    if (executable.isEmpty())
        return std::unexpected(OcrError{QStringLiteral("cuneiform is not installed or is not on PATH.")});
    if (!preparesPages())
        return std::unexpected(OcrError{QStringLiteral("This Cuneiform does not prepare pages (cuneiform-ai with --prepare-only does).")});
    QTemporaryDir temporary;
    if (!temporary.isValid())
        return std::unexpected(OcrError{QStringLiteral("Could not create OCR temporary files.")});
    const auto prepare = [&](QStringList arguments) {
        arguments << QStringLiteral("--upscale") << QStringLiteral("off") << QStringLiteral("--photo") << QStringLiteral("off")
                  << QStringLiteral("--prepare-only") << jobArguments(executable, pages.size());
        for (const auto &page : pages) arguments << page.path;
        return runCuneiform(executable, arguments, temporary.path(), pages.size(), stop, {});
    };
    // Two runs at the same time: the turn and the skew it finds
    // (straightening any skew it sees), and the page made black and white as
    // it is, so that YAGF turns it. Both name the language: without it
    // Cuneiform looks for it first, which takes longer than all the rest.
    const QStringList reads{QStringLiteral("-l"), modelLanguage(language)};
    auto flattening = std::async(std::launch::async, prepare, reads + QStringList{
        QStringLiteral("--deskew"), QStringLiteral("off"), QStringLiteral("--orientation"), QStringLiteral("off"),
        QStringLiteral("--save-pages"), QStringLiteral("flat")});
    auto found = prepare(reads + QStringList{QStringLiteral("--deskew"), QStringLiteral("on"),
        QStringLiteral("--save-pages"), QStringLiteral("turned")});
    auto flat = flattening.get();
    if (!found) return std::unexpected(found.error());
    if (!flat) return std::unexpected(flat.error());
    const QStringList lines = QString::fromUtf8(*found).split(QLatin1Char('\n'));
    QVector<std::optional<Preparation>> result(pages.size());
    for (qsizetype n = 0; n < pages.size(); ++n) {
        // the pages keep the numbers of their files, also after one not read
        QFile file(temporary.filePath(QStringLiteral("flat-%1.png").arg(n + 1, 3, 10, QLatin1Char('0'))));
        if (!file.open(QIODevice::ReadOnly)) continue;
        // of several files each line starts with the file's name
        QStringList about;
        const QString prefix = pages[n].path + QStringLiteral(": ");
        for (const auto &line : lines) {
            if (line.startsWith(prefix)) about << line.mid(prefix.size());
            else if (pages.size() == 1) about << line;
        }
        result[n] = preparationFrom(about.join(QLatin1Char('\n')), file.readAll(), pages[n].size);
    }
    return result;
}

int CuneiformEngine::pagesAtOnce()
{
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
    if (executable.isEmpty() || !readsPagesAtOnce(executable)) return 1;
    return std::clamp(QThread::idealThreadCount(), 1, 16);
}

bool CuneiformEngine::savePage(const QImage &image, const QString &path)
{
    // Cuneiform reads PNG when built with libpng, BMP always: BMP keeps the
    // engine usable with any build. The resolution goes in the file, as
    // Cuneiform sizes letters by it.
    QImage input = image.format() == QImage::Format_Mono || image.format() == QImage::Format_Grayscale8
        ? image : image.convertToFormat(QImage::Format_RGB888);
    // (QImage's default is 72 dpi, which no scan has: then 300)
    if (input.dotsPerMeterX() < 3937) {
        input.setDotsPerMeterX(11811);
        input.setDotsPerMeterY(11811);
    }
    return input.save(path, "BMP");
}

std::expected<QVector<QByteArray>, OcrError> CuneiformEngine::readPages(
    const QVector<PageFile> &pages, const QString &language, std::stop_token stop, const OcrProgress &progress)
{
    if (pages.isEmpty()) return QVector<QByteArray>{};
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
    if (executable.isEmpty())
        return std::unexpected(OcrError{QStringLiteral("cuneiform is not installed or is not on PATH.")});
    // -l auto finds one language for all the pages it is given
    const QString code = modelLanguage(language);
    if (code == QStringLiteral("auto"))
        return std::unexpected(OcrError{QStringLiteral("Pages whose language is to be found are read one by one.")});
    QTemporaryDir temporary;
    if (!temporary.isValid())
        return std::unexpected(OcrError{QStringLiteral("Could not create OCR temporary files.")});
    const QString outputPath = temporary.filePath(QStringLiteral("output.tsv"));
    QStringList arguments{QStringLiteral("-l"), code, QStringLiteral("-f"), QStringLiteral("tsv"), QStringLiteral("-o"), outputPath};
    if (ratesLetters(executable)) arguments << QStringLiteral("--char-confs");
    if (turnsPages(executable))
        arguments << QStringLiteral("--deskew") << QStringLiteral("off")
                  << QStringLiteral("--orientation") << QStringLiteral("off");
    arguments << jobArguments(executable, pages.size());
    for (const auto &page : pages) arguments << page.path;
    auto said = runCuneiform(executable, arguments, temporary.path(), pages.size(), stop, progress);
    if (!said) return std::unexpected(said.error());
    QFile file(outputPath);
    if (!file.open(QIODevice::ReadOnly))
        return std::unexpected(OcrError{QStringLiteral("Cuneiform wrote no pages.")});
    return splitTsv(file.readAll(), pages.size());
}

std::expected<QVector<QByteArray>, OcrError> CuneiformEngine::splitTsv(const QByteArray &tsv, qsizetype count)
{
    const auto bad = [] { return std::unexpected(OcrError{QStringLiteral("Cuneiform did not read every page.")}); };
    const qsizetype headerEnd = tsv.indexOf('\n') + 1;
    if (!tsv.startsWith("level\t") || headerEnd == 0) return bad();
    QVector<QByteArray> pages;
    for (qsizetype at = headerEnd; at < tsv.size();) {
        qsizetype end = tsv.indexOf('\n', at);
        end = end < 0 ? tsv.size() : end + 1;
        const QByteArrayView line = QByteArrayView(tsv).sliced(at, end - at);
        at = end;
        const qsizetype first = line.indexOf('\t'), second = first < 0 ? -1 : line.indexOf('\t', first + 1);
        if (second < 0) return bad();
        if (line.first(first) == "1") pages.append(tsv.first(headerEnd));
        // A page not read is left out and those after it move up: which one
        // it was is not said, so the numbers have to be all there
        bool ok = false;
        if (line.sliced(first + 1, second - first - 1).toLongLong(&ok) != pages.size() || !ok) return bad();
        // as the page's own reading has it: page 1
        pages.last().append(line.first(first + 1)).append('1').append(line.sliced(second));
    }
    if (pages.size() != count) return bad();
    return pages;
}

bool CuneiformEngine::readsTables()
{
    // "cuneiform -f" lists the formats; cells came with --table
    static QHash<QString, bool> known;
    static QMutex mutex;
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
    if (executable.isEmpty()) return false;
    QMutexLocker lock(&mutex);
    auto found = known.constFind(executable);
    if (found != known.cend()) return *found;
    QProcess process;
    process.start(executable, {QStringLiteral("-f")});
    bool cells = false;
    if (process.waitForFinished(5000)) {
        static const QRegularExpression name(QStringLiteral("^\\s*cells\\s"), QRegularExpression::MultilineOption);
        cells = name.match(QString::fromUtf8(process.readAllStandardOutput() + process.readAllStandardError())).hasMatch();
    } else {
        process.kill();
        process.waitForFinished();
    }
    known.insert(executable, cells);
    return cells;
}

std::expected<CuneiformEngine::TableReading, OcrError> CuneiformEngine::parseCells(const QByteArray &cells)
{
    const auto bad = [] { return std::unexpected(OcrError{QStringLiteral("Cuneiform returned invalid table cells.")}); };
    const QList<QByteArray> lines = cells.split('\n');
    if (lines.isEmpty() || !lines.first().startsWith("page\ttable\trow\tcol\trows\tcols\t"))
        return std::unexpected(OcrError{QStringLiteral("Cuneiform returned no table cells: this Cuneiform may lack --table (cuneiform-ai has it).")});
    struct Cell { int row, col, rows, cols; QString text; };
    QVector<Cell> parsed;
    int rows = 0, columns = 0;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        if (lines[i].isEmpty()) continue;
        const QList<QByteArray> f = lines[i].split('\t');
        if (f.size() != 11) return bad();
        if (f[0] != "1" || f[1] != "1") continue;	// one page, one table with --table
        bool ok[4];
        Cell c{f[2].toInt(&ok[0]), f[3].toInt(&ok[1]), f[4].toInt(&ok[2]), f[5].toInt(&ok[3]), {}};
        if (!ok[0] || !ok[1] || !ok[2] || !ok[3] || c.row < 0 || c.col < 0 || c.rows < 1 || c.cols < 1 ||
            c.row + c.rows > 4096 || c.col + c.cols > 999 || parsed.size() >= 100000) return bad();
        // \\ \t \n: a cell of YAGF's tables holds neither tabs nor new lines
        const QString raw = QString::fromUtf8(f[10]);
        QString text;
        for (qsizetype k = 0; k < raw.size(); ++k) {
            if (raw[k] == QLatin1Char('\\') && k + 1 < raw.size()) {
                const QChar e = raw[++k];
                text += e == QLatin1Char('t') || e == QLatin1Char('n') ? QLatin1Char(' ') : e;
            } else text += raw[k];
        }
        c.text = text.simplified();
        rows = std::max(rows, c.row + c.rows);
        columns = std::max(columns, c.col + c.cols);
        parsed.append(std::move(c));
    }
    if (parsed.isEmpty()) return std::unexpected(OcrError{QStringLiteral("Cuneiform found no text in the table block.")});
    // Rows no cell starts in (covered by cells above) are left out, and the
    // spans over them shortened: every row of the text has a cell
    QVector<int> keep(rows, 0);
    for (const auto &c : parsed) keep[c.row] = 1;
    QVector<int> index(rows + 1, 0);
    for (int r = 0; r < rows; ++r) index[r + 1] = index[r] + keep[r];
    std::stable_sort(parsed.begin(), parsed.end(), [](const Cell &a, const Cell &b) {
        return a.row != b.row ? a.row < b.row : a.col < b.col;
    });
    TableReading table;
    table.rows = index[rows];
    table.columns = columns;
    QStringList textRows;
    for (qsizetype i = 0; i < parsed.size();) {
        const int row = parsed[i].row;
        QStringList texts;
        QJsonArray layout;
        for (; i < parsed.size() && parsed[i].row == row; ++i) {
            const auto &c = parsed[i];
            texts.append(c.text);
            layout.append(QJsonObject{{"header", false},
                {"rowspan", std::max(1, index[c.row + c.rows] - index[c.row])}, {"colspan", c.cols}});
        }
        QString line = texts.join(QLatin1Char('\t'));
        if (line.isEmpty()) line = QStringLiteral(" ");	// a row of one empty cell stays a row
        textRows.append(line);
        table.layout.append(layout);
    }
    table.text = textRows.join(QLatin1Char('\n'));
    return table;
}

std::expected<CuneiformEngine::TableReading, OcrError> CuneiformEngine::recognizeTable(
    const QImage &image, const OcrOptions &options, std::stop_token stop)
{
    if (options.progress) options.progress(QStringLiteral("Reading a table with Cuneiform"), 0, 0);
    auto cells = run(image, options, QStringLiteral("cells"), {QStringLiteral("--table")}, stop);
    structuredOutput["format"] = "cuneiform-cells";
    if (cells) structuredOutput["cells"] = QString::fromUtf8(*cells);
    if (!cells) return std::unexpected(cells.error());
    return parseCells(*cells);
}

} // namespace yagf::processing
