#include "cuneiformengine.h"
#include "tesseractengine.h"

#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>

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
bool turnsPages(const QString &executable)
{
    static QHash<QString, bool> known;
    static QMutex mutex;
    QMutexLocker lock(&mutex);
    auto found = known.constFind(executable);
    if (found != known.constEnd()) return *found;
    QProcess process;
    process.start(executable, {});
    bool turns = false;
    if (process.waitForFinished(5000))
        turns = (process.readAllStandardOutput() + process.readAllStandardError()).contains("--deskew");
    else {
        process.kill();
        process.waitForFinished();
    }
    known.insert(executable, turns);
    return turns;
}

} // namespace

std::expected<QStringList,QString> installedCuneiformLanguages()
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
    // "Supported languages: eng ger fra ... tur." (cuneiform exits with 1 here)
    const QString output = QString::fromUtf8(process.readAllStandardOutput() + process.readAllStandardError());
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
        {"eng", "English"}, {"ger", "German"}, {"fra", "French"}, {"rus", "Russian"},
        {"swe", "Swedish"}, {"spa", "Spanish"}, {"ita", "Italian"}, {"ruseng", "Russian and English"},
        {"ukr", "Ukrainian"}, {"srp", "Serbian"}, {"hrv", "Croatian"}, {"pol", "Polish"},
        {"dan", "Danish"}, {"por", "Portuguese"}, {"dut", "Dutch"}, {"cze", "Czech"},
        {"rum", "Romanian"}, {"hun", "Hungarian"}, {"bul", "Bulgarian"}, {"slv", "Slovenian"},
        {"lav", "Latvian"}, {"lit", "Lithuanian"}, {"est", "Estonian"}, {"tur", "Turkish"}};
    return names.value(code, code);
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
    if (selected.isEmpty() || selected == QStringLiteral("auto")) return QStringLiteral("eng");
    QStringList codes;
    for (const auto &part : selected.split(QLatin1Char('+'), Qt::SkipEmptyParts))
        codes.append(cuneiformCode(part));
    // Cuneiform reads one language a page, but Russian with English is one
    if (codes.contains(QStringLiteral("rus")) && codes.contains(QStringLiteral("eng")))
        return QStringLiteral("ruseng");
    for (const auto &code : codes)
        if (knownLanguage(code)) return code;
    return QStringLiteral("eng");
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

std::expected<RecognitionResult, OcrError> CuneiformEngine::recognizeResult(
    const QImage &image, const OcrOptions &options, std::stop_token stop)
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
    const QString imagePath = temporary.filePath(QStringLiteral("input.bmp"));
    const QString outputPath = temporary.filePath(QStringLiteral("output.tsv"));
    if (!input.save(imagePath, "BMP"))
        return std::unexpected(OcrError{QStringLiteral("Could not prepare the OCR image.")});
    OcrOptions resolved = options;
    resolved.language = modelLanguage(options.language);
    if (options.progress) options.progress(QStringLiteral("Reading text with Cuneiform"), 0, 0);
    QStringList arguments{QStringLiteral("-l"), resolved.language, QStringLiteral("-f"), QStringLiteral("tsv"),
        QStringLiteral("-o"), outputPath};
    if (options.singleTextLine) arguments << QStringLiteral("--singlecolumn");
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
    runDetails["elapsed_ms"] = static_cast<qint64>(timer.elapsed());
    QFile file(outputPath);
    const QByteArray tsv = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    structuredOutput["format"] = "tesseract-tsv";
    structuredOutput["engine"] = "cuneiform";
    structuredOutput["language"] = resolved.language;
    structuredOutput["tsv"] = QString::fromUtf8(tsv);
    structuredOutput["stderr"] = diagnostics;
    structuredOutput["exit_code"] = process.exitCode();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return std::unexpected(OcrError{QStringLiteral("Cuneiform failed: %1").arg(diagnostics)});
    auto page = parseTsv(tsv, image.size(), resolved);
    if (!page) return std::unexpected(page.error());
    auto result = recognitionFromPage(*page);
    result.provenance.model = QStringLiteral("cuneiform-") + resolved.language;
    result.provenance.task = "ocr";
    result.structuredOutput = structuredOutput;
    return result;
}

} // namespace yagf::processing
