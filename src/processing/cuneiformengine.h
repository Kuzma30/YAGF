#pragma once

#include "iocrengine.h"
#include "preprocesssettings.h"

#include <QJsonArray>
#include <QSize>
#include <QVector>

#include <optional>

namespace yagf::processing {

// Cuneiform's languages, as `cuneiform -l` lists them: eng, ger, rus,
// ukr, ruseng (Russian and English together), ...
std::expected<QStringList,QString> installedCuneiformLanguages();
// The usual combinations of them this cuneiform lists ("Combined languages:
// ukr+eng ukr+rus ..."); none for a cuneiform that lists none.
QStringList installedCuneiformCombinations();
// A readable name of a Cuneiform language code ("ukr" -> "Ukrainian",
// "ukr+eng" -> "Ukrainian + English").
QString cuneiformLanguageName(const QString &code);
// The languages to show checked for a language setting: the one Cuneiform
// reads, or each of several ("rus+eng" -> rus, eng; "ruseng" stays one).
QStringList cuneiformChosenLanguages(const QString &language);

// Cuneiform OCR as a local subprocess. Recognition writes Tesseract's TSV
// (cuneiform -f tsv, which cuneiform-ai added), so the word boxes are read like
// Tesseract's. A word's confidence is that of its least sure letter, -1
// when Cuneiform did not rate it.
class CuneiformEngine final : public IOcrEngine {
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("cuneiform"); }
    [[nodiscard]] EngineCapabilities capabilities() const override
    { return {.supportsRegions = true, .supportsWordBoxes = true,
              .supportsConfidence = true, .supportsLayout = true, .supportsTables = true}; }
    std::expected<RecognitionResult, OcrError> recognizeResult(
        const QImage &image, const OcrOptions &options, std::stop_token stop) override;
    QJsonObject lastStructuredOutput() const override { return structuredOutput; }
    QJsonObject lastRunDetails() const override { return runDetails; }

    // The Cuneiform language for a YAGF/Tesseract language setting such as
    // "deu", "uk", "rus+eng" or "auto"; English if none matches. "auto"
    // stays auto for a cuneiform that finds the language by reading; several
    // languages stay together ("ukr+eng") for one that reads them so.
    static QString modelLanguage(const QString &language);
    // This cuneiform finds the language by reading (-l auto, cuneiform-ai
    // 1.2 and later): cuneiform -l lists "auto".
    static bool findsLanguage();
    // This cuneiform reads a page in several languages (-l ukr+eng,
    // cuneiform-ai after 1.2.0): cuneiform -l lists "A+B".
    static bool readsSeveralLanguages();
    // Cuneiform's language list knows a code, or (for an unlisted build) it
    // is one of those Cuneiform 1.1 had.
    static bool knownLanguage(const QString &code);
    static std::expected<core::OcrPage, OcrError> parseTsv(
        const QByteArray &tsv, const QSize &imageSize, const OcrOptions &options);

    // A table block: the image read as one table (cuneiform --table -f cells).
    // The text has a line a row and the row's cells apart by tabs; the
    // layout, a row of {header, rowspan, colspan} for each, as OcrRegion keeps.
    struct TableReading { QString text; QJsonArray layout; int rows = 0, columns = 0; };
    std::expected<TableReading, OcrError> recognizeTable(
        const QImage &image, const OcrOptions &options, std::stop_token stop);
    static std::expected<TableReading, OcrError> parseCells(const QByteArray &cells);
    // This cuneiform writes table cells (cuneiform-ai 1.2 and later).
    static bool readsTables();

    // The page prepared as Cuneiform prepares it to read it: made black and
    // white (its own binarization; a negative made positive), turned upright
    // and straightened. The turn and the skew are YAGF's own (quarterTurns,
    // deskewDegrees) so that the boxes and the page shown keep one geometry;
    // the black and white page is the restored page under them.
    struct Preparation { core::PreprocessSettings settings; QString note; };
    static std::expected<Preparation, OcrError> preparePage(
        const QImage &image, const QString &language, std::stop_token stop);
    // A page image as a file savePage wrote, and its size.
    struct PageFile { QString path; QSize size; };
    static bool savePage(const QImage &image, const QString &path);
    // Several pages prepared in one run; a page that could not be is empty.
    static std::expected<QVector<std::optional<Preparation>>, OcrError> preparePages(
        const QVector<PageFile> &pages, const QString &language, std::stop_token stop);
    // How many pages one cuneiform reads at the same time here: its --jobs, one
    // for each processor; 1 for a cuneiform without --jobs.
    static int pagesAtOnce();
    // The TSV of each page, read in one run: what recognizeResult takes as
    // OcrOptions::outputReadAhead. An error unless every page was read, and
    // for the language "auto", which Cuneiform finds once for all its pages.
    static std::expected<QVector<QByteArray>, OcrError> readPages(const QVector<PageFile> &pages,
        const QString &language, std::stop_token stop, const OcrProgress &progress = {});
    // A TSV of 'count' pages, one for each page.
    static std::expected<QVector<QByteArray>, OcrError> splitTsv(const QByteArray &tsv, qsizetype count);
    // This cuneiform prepares pages without reading them (--prepare-only).
    static bool preparesPages();
private:
    std::expected<QByteArray, OcrError> run(const QImage &image, const OcrOptions &options,
        const QString &format, const QStringList &extra, std::stop_token stop);
    QJsonObject runDetails, structuredOutput;
};

} // namespace yagf::processing
