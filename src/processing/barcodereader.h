#pragma once

#include <QImage>
#include <QRect>
#include <QString>
#include <QVector>
#include <expected>

namespace yagf::processing {

// Barcodes read with ZBar (libzbar0), loaded at run time like the spelling
// libraries: EAN and UPC, ISBN, Code 39, 93 and 128, Interleaved 2 of 5,
// Codabar, DataBar and QR codes.
struct Barcode {
    QString format;	// as ZBar names it: EAN-13, QR-Code, CODE-128...
    QString text;
    QRect bounds;	// in the image's pixels
};

// Whether ZBar is installed.
bool barcodeReaderAvailable();
// The barcodes in the image, top to bottom; an error when ZBar is missing.
std::expected<QVector<Barcode>, QString> readBarcodes(const QImage &image);

} // namespace yagf::processing
