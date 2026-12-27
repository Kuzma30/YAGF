#include "tiffimageplugin.h"

#include <QImage>
#include <QIODevice>
#include <QSize>
#include <QVariant>

#include <tiffio.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace yagf::core {

namespace {

// A TIFF file read from memory: libtiff reads, YAGF has the bytes.
struct MemoryFile {
    QByteArray bytes;
    toff_t position = 0;
};

tmsize_t readProc(thandle_t handle, void *buffer, tmsize_t size)
{
    auto *m = static_cast<MemoryFile *>(handle);
    if (size < 0 || m->position >= toff_t(m->bytes.size())) return 0;
    const tmsize_t n = std::min<tmsize_t>(size, tmsize_t(m->bytes.size() - m->position));
    std::memcpy(buffer, m->bytes.constData() + m->position, size_t(n));
    m->position += toff_t(n);
    return n;
}

tmsize_t writeProc(thandle_t, void *, tmsize_t) { return 0; }

toff_t seekProc(thandle_t handle, toff_t offset, int whence)
{
    auto *m = static_cast<MemoryFile *>(handle);
    toff_t base = whence == SEEK_CUR ? m->position : whence == SEEK_END ? toff_t(m->bytes.size()) : 0;
    m->position = base + offset;
    return m->position;
}

int closeProc(thandle_t) { return 0; }
toff_t sizeProc(thandle_t handle) { return toff_t(static_cast<MemoryFile *>(handle)->bytes.size()); }
int mapProc(thandle_t, void **, toff_t *) { return 0; }
void unmapProc(thandle_t, void *, toff_t) {}

void quiet(const char *, const char *, va_list) {}

// Bigger is not a scan: refuse it rather than ask for gigabytes.
constexpr qint64 kMaxPixels = 400LL * 1000 * 1000;

} // namespace

struct TiffImageHandler::State {
    MemoryFile file;
    TIFF *tiff = nullptr;
    bool opened = false;
    bool failed = false;
    int count = 0;
    int current = 0;
};

TiffImageHandler::TiffImageHandler() : state(new State) {}

TiffImageHandler::~TiffImageHandler()
{
    if (state->tiff) TIFFClose(state->tiff);
    delete state;
}

bool TiffImageHandler::canRead(QIODevice *device)
{
    if (!device) return false;
    const QByteArray head = device->peek(4);
    return head == QByteArray("II*\0", 4) || head == QByteArray("MM\0*", 4)	// TIFF
        || head == QByteArray("II+\0", 4) || head == QByteArray("MM\0+", 4);	// BigTIFF
}

bool TiffImageHandler::canRead() const
{
    if (state->opened ? state->failed || state->current >= state->count : !canRead(device())) return false;
    const_cast<TiffImageHandler *>(this)->setFormat("tiff");
    return true;
}

bool TiffImageHandler::open() const
{
    if (state->opened) return !state->failed;
    state->opened = true;
    state->failed = true;
    if (!device()) return false;
    TIFFSetErrorHandler(quiet);
    TIFFSetWarningHandler(quiet);
    state->file.bytes = device()->readAll();
    state->tiff = TIFFClientOpen("yagf", "rm", &state->file, readProc, writeProc, seekProc, closeProc, sizeProc,
                                 mapProc, unmapProc);
    if (!state->tiff) return false;
    state->count = int(TIFFNumberOfDirectories(state->tiff));
    state->failed = state->count <= 0;
    return !state->failed;
}

bool TiffImageHandler::read(QImage *image)
{
    if (!open() || state->current >= state->count) return false;
    TIFF *tif = state->tiff;
    if (!TIFFSetDirectory(tif, tdir_t(state->current))) return false;
    uint32_t width = 0, height = 0;
    uint16_t bits = 1, samples = 1, photometric = PHOTOMETRIC_MINISWHITE, planar = PLANARCONFIG_CONTIG,
             orientation = ORIENTATION_TOPLEFT, extra = 0, *extraTypes = nullptr;
    TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height);
    TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bits);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &samples);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PLANARCONFIG, &planar);
    TIFFGetFieldDefaulted(tif, TIFFTAG_ORIENTATION, &orientation);
    TIFFGetFieldDefaulted(tif, TIFFTAG_EXTRASAMPLES, &extra, &extraTypes);
    const bool hasPhotometric = TIFFGetField(tif, TIFFTAG_PHOTOMETRIC, &photometric);
    if (!width || !height || qint64(width) * height > kMaxPixels || width > uint32_t(std::numeric_limits<int>::max()))
        return false;

    const bool grey = hasPhotometric ? photometric == PHOTOMETRIC_MINISWHITE || photometric == PHOTOMETRIC_MINISBLACK
                                     : samples == 1;
    const bool whiteIsZero = !hasPhotometric || photometric == PHOTOMETRIC_MINISWHITE;
    const bool plain = grey && samples == 1 && !TIFFIsTiled(tif) && orientation == ORIENTATION_TOPLEFT;
    QImage result;
    if (plain && bits == 1) {
        // a bilevel scan stays one bit a pixel
        result = QImage(int(width), int(height), QImage::Format_Mono);
        if (result.isNull()) return false;
        result.setColorTable(whiteIsZero ? QList<QRgb>{qRgb(255, 255, 255), qRgb(0, 0, 0)}
                                         : QList<QRgb>{qRgb(0, 0, 0), qRgb(255, 255, 255)});
        if (TIFFScanlineSize(tif) > result.bytesPerLine()) return false;
        for (uint32_t y = 0; y < height; ++y)
            if (TIFFReadScanline(tif, result.scanLine(int(y)), y) < 0) return false;
    } else if (plain && bits == 8) {
        result = QImage(int(width), int(height), QImage::Format_Grayscale8);
        if (result.isNull()) return false;
        if (TIFFScanlineSize(tif) > result.bytesPerLine()) return false;
        for (uint32_t y = 0; y < height; ++y) {
            uchar *line = result.scanLine(int(y));
            if (TIFFReadScanline(tif, line, y) < 0) return false;
            if (whiteIsZero)
                for (uint32_t x = 0; x < width; ++x) line[x] = uchar(255 - line[x]);
        }
    } else {
        // everything else (colour, palettes, 16 bits, tiles, JPEG, turned
        // pages) through libtiff's RGBA reader
        const bool alpha = extra > 0 && extraTypes &&
            (extraTypes[0] == EXTRASAMPLE_ASSOCALPHA || extraTypes[0] == EXTRASAMPLE_UNASSALPHA);
        std::vector<uint32_t> raster(size_t(width) * height);
        if (!TIFFReadRGBAImageOriented(tif, width, height, raster.data(), ORIENTATION_TOPLEFT, 0)) return false;
        // turned pages (orientation 5 to 8) come out with width and height as stored
        result = QImage(int(width), int(height), alpha ? QImage::Format_ARGB32 : QImage::Format_RGB32);
        if (result.isNull()) return false;
        for (uint32_t y = 0; y < height; ++y) {
            auto *line = reinterpret_cast<QRgb *>(result.scanLine(int(y)));
            const uint32_t *source = raster.data() + size_t(y) * width;
            for (uint32_t x = 0; x < width; ++x)
                line[x] = qRgba(int(TIFFGetR(source[x])), int(TIFFGetG(source[x])), int(TIFFGetB(source[x])),
                                alpha ? int(TIFFGetA(source[x])) : 255);
        }
    }
    float xres = 0, yres = 0;
    uint16_t unit = RESUNIT_INCH;
    TIFFGetFieldDefaulted(tif, TIFFTAG_RESOLUTIONUNIT, &unit);
    if (TIFFGetField(tif, TIFFTAG_XRESOLUTION, &xres) && xres > 0) {
        if (!TIFFGetField(tif, TIFFTAG_YRESOLUTION, &yres) || yres <= 0) yres = xres;
        const double perMeter = unit == RESUNIT_CENTIMETER ? 100.0 : unit == RESUNIT_NONE ? 0.0 : 1 / 0.0254;
        if (perMeter > 0) {
            result.setDotsPerMeterX(qRound(xres * perMeter));
            result.setDotsPerMeterY(qRound(yres * perMeter));
        }
    }
    *image = std::move(result);
    return true;
}

bool TiffImageHandler::supportsOption(ImageOption option) const
{
    return option == Size || option == ImageFormat;
}

QVariant TiffImageHandler::option(ImageOption option) const
{
    if (!open() || state->current >= state->count || !TIFFSetDirectory(state->tiff, tdir_t(state->current)))
        return {};
    uint32_t width = 0, height = 0;
    uint16_t bits = 1, samples = 1;
    TIFFGetField(state->tiff, TIFFTAG_IMAGEWIDTH, &width);
    TIFFGetField(state->tiff, TIFFTAG_IMAGELENGTH, &height);
    if (option == Size) return QSize(int(width), int(height));
    if (option == ImageFormat) {
        TIFFGetFieldDefaulted(state->tiff, TIFFTAG_BITSPERSAMPLE, &bits);
        TIFFGetFieldDefaulted(state->tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
        return samples == 1 && bits == 1 ? QImage::Format_Mono
             : samples == 1 && bits == 8 ? QImage::Format_Grayscale8 : QImage::Format_RGB32;
    }
    return {};
}

int TiffImageHandler::imageCount() const { return open() ? state->count : 0; }
int TiffImageHandler::currentImageNumber() const { return state->current; }

bool TiffImageHandler::jumpToImage(int imageNumber)
{
    if (!open() || imageNumber < 0 || imageNumber >= state->count) return false;
    state->current = imageNumber;
    return true;
}

bool TiffImageHandler::jumpToNextImage() { return jumpToImage(state->current + 1); }

QImageIOPlugin::Capabilities TiffImagePlugin::capabilities(QIODevice *device, const QByteArray &format) const
{
    if (format == "tiff" || format == "tif") return CanRead;
    if (!format.isEmpty() || !device || !device->isOpen() || !device->isReadable()) return {};
    return TiffImageHandler::canRead(device) ? CanRead : Capabilities{};
}

QImageIOHandler *TiffImagePlugin::create(QIODevice *device, const QByteArray &format) const
{
    auto *handler = new TiffImageHandler;
    handler->setDevice(device);
    handler->setFormat(format.isEmpty() ? QByteArray("tiff") : format);
    return handler;
}

} // namespace yagf::core
