#pragma once

#include "cuneiformengine.h"

#include <QHash>

namespace yagf::processing {

// A page of a batch as it is to be read by Cuneiform.
struct CuneiformAheadPage {
    int number = 1;
    QString path;                              // the image: a file, or a page rendered
    core::PreprocessSettings preprocessing;    // YAGF's own, done first
    int dpi = 0;                               // the resolution to give the image; 0: its own
    int pdfDpi = 0;                            // of a page of a PDF, for its coordinates
    bool prepare = false;                      // Cuneiform prepares the page (preparePage)
};

// What was read of it. The keys are those of the images it was made from: a
// page that has changed since is read again.
struct CuneiformAheadReading {
    QByteArray pageKey;                        // of the page before Cuneiform prepared it
    std::optional<CuneiformEngine::Preparation> preparation;
    QByteArray readKey;                        // of the image read
    QByteArray output;                         // for OcrOptions::outputReadAhead
};

using CuneiformAhead = QHash<int, CuneiformAheadReading>; // by page number

// Tells one image from another: its size, resolution and pixels.
QByteArray ocrImageKey(const QImage &image);

// Reads the pages in one run of Cuneiform, several at the same time. A page
// that could not be read ahead is left out: read by itself it says why.
CuneiformAhead readCuneiformAhead(const QVector<CuneiformAheadPage> &pages, const QString &language,
                                  std::stop_token stop, const OcrProgress &progress);

} // namespace yagf::processing
