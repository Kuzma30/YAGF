#pragma once

#include "preprocesssettings.h"

#include <QImage>
#include <QString>

#include <expected>
#include <optional>

namespace yagf::processing {

struct QualityAssessment {
    double skewDegrees = 0.0;
    int lowLuminance = 0;
    int highLuminance = 255;

    [[nodiscard]] bool needsContrast() const { return highLuminance - lowLuminance < 150; }
};

class ImageProcessor {
public:
    // PDF coordinates use points in the rendered page's top-left, y-down frame;
    // raster coordinates use pixel edges. Positive pdfDpi adds the render step.
    static std::expected<core::CoordinatePipeline, QString> coordinatePipeline(
        QSize sourceSize, const core::PreprocessSettings &settings, int pdfDpi = 0);
    [[nodiscard]] static QImage normalizedTextPilot(const QImage &pilot);
    [[nodiscard]] static std::optional<double> estimateBendPercent(const QImage &upright);
    // A photographed page against a darker table: the perspective that draws
    // it square on, at its true proportions (PreprocessSettings::perspective);
    // nothing when the photo shows no clear page edges (src/processing/photopage.cpp).
    [[nodiscard]] static std::optional<QTransform> detectPagePerspective(const QImage &upright);
    // Text lines curved near a book's spine: the vertical shift, on a grid in
    // unit coordinates, that makes them straight (PreprocessSettings::lineWarp);
    // nothing when they are straight already or too few to tell.
    [[nodiscard]] static std::optional<core::CoordinateStep> estimateLineWarp(const QImage &upright);
    // The page drawn by a line warp (grey).
    [[nodiscard]] static QImage warpLines(const QImage &source, const core::CoordinateStep &warp);
    [[nodiscard]] static bool validLineWarp(const core::CoordinateStep &warp);
    // A page with its shadows levelled, black and white by one threshold (Otsu's).
    [[nodiscard]] static QImage levelledBinary(const QImage &levelled);
    // Estimate ink/paper separation from confident word boxes on the same pilot image.
    [[nodiscard]] static int estimateInkThreshold(const QImage &pilot, const QVector<QRect> &words);
    // Inspect a 150-DPI pilot; small printed components request a higher render DPI.
    [[nodiscard]] static int recommendedRenderDpi(const QImage &pilot);
    [[nodiscard]] static std::expected<QualityAssessment, QString> assess(const QImage &source);
    [[nodiscard]] static std::expected<QImage, QString> apply(
        const QImage &source, const core::PreprocessSettings &settings);
};

} // namespace yagf::processing
