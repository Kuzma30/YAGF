#pragma once

#include "iocrengine.h"

namespace yagf::processing {

// Cuneiform's languages, as `cuneiform -l` lists them: eng, ger, rus,
// ukr, ruseng (Russian and English together), ...
std::expected<QStringList,QString> installedCuneiformLanguages();
// A readable name of a Cuneiform language code ("ukr" -> "Ukrainian").
QString cuneiformLanguageName(const QString &code);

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
    // "deu", "uk", "rus+eng" or "auto"; English if none matches.
    static QString modelLanguage(const QString &language);
    // Cuneiform's language list knows a code, or (for an unlisted build) it
    // is one of those Cuneiform 1.1 had.
    static bool knownLanguage(const QString &code);
    static std::expected<core::OcrPage, OcrError> parseTsv(
        const QByteArray &tsv, const QSize &imageSize, const OcrOptions &options);
private:
    QJsonObject runDetails, structuredOutput;
};

} // namespace yagf::processing
