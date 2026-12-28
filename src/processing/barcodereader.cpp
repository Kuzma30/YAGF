#include "barcodereader.h"

#include <QLibrary>
#include <QMutex>

#include <algorithm>

namespace yagf::processing {
namespace {

// ZBar's C interface (zbar.h), resolved at run time.
struct ZBar {
    struct Scanner;
    struct Image;
    struct Symbol;
    QLibrary library;
    Scanner *(*scannerCreate)() = nullptr;
    void (*scannerDestroy)(Scanner *) = nullptr;
    int (*scannerConfig)(Scanner *, int, int, int) = nullptr;
    Image *(*imageCreate)() = nullptr;
    void (*imageDestroy)(Image *) = nullptr;
    void (*imageFormat)(Image *, unsigned long) = nullptr;
    void (*imageSize)(Image *, unsigned, unsigned) = nullptr;
    void (*imageData)(Image *, const void *, unsigned long, void (*)(Image *)) = nullptr;
    int (*scan)(Scanner *, Image *) = nullptr;
    const Symbol *(*first)(const Image *) = nullptr;
    const Symbol *(*next)(const Symbol *) = nullptr;
    int (*type)(const Symbol *) = nullptr;
    const char *(*data)(const Symbol *) = nullptr;
    unsigned (*length)(const Symbol *) = nullptr;
    const char *(*name)(int) = nullptr;
    unsigned (*points)(const Symbol *) = nullptr;
    int (*pointX)(const Symbol *, unsigned) = nullptr;
    int (*pointY)(const Symbol *, unsigned) = nullptr;

    ZBar()
    {
        for (const auto &[file, version] : {std::pair{"zbar", 0}, std::pair{"zbar", -1}, std::pair{"libzbar-0", -1}}) {
            if (version >= 0) library.setFileNameAndVersion(file, version);
            else library.setFileName(file);
            if (library.load()) break;
        }
        if (!library.isLoaded()) return;
        const auto get = [this](auto &function, const char *symbol) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(library.resolve(symbol));
        };
        get(scannerCreate, "zbar_image_scanner_create");
        get(scannerDestroy, "zbar_image_scanner_destroy");
        get(scannerConfig, "zbar_image_scanner_set_config");
        get(imageCreate, "zbar_image_create");
        get(imageDestroy, "zbar_image_destroy");
        get(imageFormat, "zbar_image_set_format");
        get(imageSize, "zbar_image_set_size");
        get(imageData, "zbar_image_set_data");
        get(scan, "zbar_scan_image");
        get(first, "zbar_image_first_symbol");
        get(next, "zbar_symbol_next");
        get(type, "zbar_symbol_get_type");
        get(data, "zbar_symbol_get_data");
        get(length, "zbar_symbol_get_data_length");
        get(name, "zbar_get_symbol_name");
        get(points, "zbar_symbol_get_loc_size");
        get(pointX, "zbar_symbol_get_loc_x");
        get(pointY, "zbar_symbol_get_loc_y");
    }
    bool usable() const
    {
        return scannerCreate && scannerDestroy && scannerConfig && imageCreate && imageDestroy && imageFormat &&
               imageSize && imageData && scan && first && next && type && data && length && name;
    }
};

ZBar &zbar()
{
    static ZBar shared;
    return shared;
}
QMutex &zbarLock()	// ZBar's scanners are not shared between threads; one at a time is enough
{
    static QMutex lock;
    return lock;
}

} // namespace

bool barcodeReaderAvailable() { return zbar().usable(); }

std::expected<QVector<Barcode>, QString> readBarcodes(const QImage &image)
{
    ZBar &z = zbar();
    if (!z.usable())
        return std::unexpected(QStringLiteral("Barcode blocks need ZBar: install libzbar0 (Ubuntu, Debian) or zbar."));
    if (image.isNull()) return QVector<Barcode>{};
    QMutexLocker guard(&zbarLock());
    // grey, a byte a pixel, rows packed: ZBar's "Y800"
    const QImage grey = image.convertToFormat(QImage::Format_Grayscale8);
    QByteArray pixels(qsizetype(grey.width()) * grey.height(), Qt::Uninitialized);
    for (int y = 0; y < grey.height(); ++y)
        std::copy_n(grey.constScanLine(y), grey.width(), pixels.data() + qsizetype(y) * grey.width());
    auto *scanner = z.scannerCreate();
    auto *picture = z.imageCreate();
    z.scannerConfig(scanner, 0, 0, 1);	// every symbology on (ZBAR_NONE, ZBAR_CFG_ENABLE)
    z.imageFormat(picture, 0x30303859ul);	// 'Y800'
    z.imageSize(picture, unsigned(grey.width()), unsigned(grey.height()));
    z.imageData(picture, pixels.constData(), static_cast<unsigned long>(pixels.size()), nullptr);
    QVector<Barcode> found;
    if (z.scan(scanner, picture) > 0) {
        for (auto *symbol = z.first(picture); symbol; symbol = z.next(symbol)) {
            Barcode code;
            code.format = QString::fromLatin1(z.name(z.type(symbol)));
            code.text = QString::fromUtf8(z.data(symbol), int(z.length(symbol)));
            if (z.points && z.pointX && z.pointY) {
                int left = grey.width(), top = grey.height(), right = -1, bottom = -1;
                for (unsigned i = 0; i < z.points(symbol); ++i) {
                    left = std::min(left, z.pointX(symbol, i)); right = std::max(right, z.pointX(symbol, i));
                    top = std::min(top, z.pointY(symbol, i)); bottom = std::max(bottom, z.pointY(symbol, i));
                }
                if (right >= left && bottom >= top) code.bounds = QRect(QPoint(left, top), QPoint(right, bottom));
            }
            found.append(std::move(code));
        }
    }
    z.imageDestroy(picture);
    z.scannerDestroy(scanner);
    std::ranges::stable_sort(found, [](const Barcode &a, const Barcode &b) {
        return a.bounds.top() != b.bounds.top() ? a.bounds.top() < b.bounds.top() : a.bounds.left() < b.bounds.left();
    });
    return found;
}

} // namespace yagf::processing
