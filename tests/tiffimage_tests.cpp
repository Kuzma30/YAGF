// TIFF through libtiff (src/core/tiffimageplugin.cpp): written here with
// libtiff, read back through QImageReader as YAGF reads every image.
#include <QBuffer>
#include <QImageReader>
#include <QTemporaryDir>
#include <QtPlugin>
#include <QtTest>

#include <tiffio.h>

#include "documentprocessor.h"
#include "pagesource.h"

#include <vector>

Q_IMPORT_PLUGIN(TiffImagePlugin)

namespace {

struct Page {
    uint32_t width, height;
    uint16_t bits, samples, photometric, compression;
    float dpi;
    bool tiled = false;
    uint16_t orientation = ORIENTATION_TOPLEFT;
};

// The page's pixel (x, y): a black square at 10..19 on white, in the
// page's own encoding.
bool ink(uint32_t x, uint32_t y) { return x >= 10 && x < 20 && y >= 10 && y < 20; }

bool writeTiff(const QString &path, const std::vector<Page> &pages)
{
    TIFF *tif = TIFFOpen(path.toLocal8Bit().constData(), "w");
    if (!tif) return false;
    for (const Page &p : pages) {
        TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, p.width);
        TIFFSetField(tif, TIFFTAG_IMAGELENGTH, p.height);
        TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, p.bits);
        TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, p.samples);
        TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, p.photometric);
        TIFFSetField(tif, TIFFTAG_COMPRESSION, p.compression);
        TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
        TIFFSetField(tif, TIFFTAG_ORIENTATION, p.orientation);
        TIFFSetField(tif, TIFFTAG_XRESOLUTION, p.dpi);
        TIFFSetField(tif, TIFFTAG_YRESOLUTION, p.dpi);
        TIFFSetField(tif, TIFFTAG_RESOLUTIONUNIT, RESUNIT_INCH);
        if (pages.size() > 1) TIFFSetField(tif, TIFFTAG_SUBFILETYPE, FILETYPE_PAGE);
        const bool white0 = p.photometric == PHOTOMETRIC_MINISWHITE;
        auto pixel = [&](uint32_t x, uint32_t y, uint8_t *rgb) {
            const bool black = ink(x, y);
            for (int s = 0; s < p.samples; ++s) rgb[s] = black ? 0 : 255;
            if (p.samples == 1 && white0) rgb[0] = uint8_t(255 - rgb[0]);
        };
        if (p.tiled) {
            const uint32_t tile = 16;
            TIFFSetField(tif, TIFFTAG_TILEWIDTH, tile);
            TIFFSetField(tif, TIFFTAG_TILELENGTH, tile);
            std::vector<uint8_t> buffer(size_t(TIFFTileSize(tif)));
            for (uint32_t ty = 0; ty < p.height; ty += tile)
                for (uint32_t tx = 0; tx < p.width; tx += tile) {
                    for (uint32_t y = 0; y < tile; ++y)
                        for (uint32_t x = 0; x < tile; ++x)
                            pixel(tx + x, ty + y, &buffer[(size_t(y) * tile + x) * p.samples]);
                    if (TIFFWriteTile(tif, buffer.data(), tx, ty, 0, 0) < 0) return false;
                }
        } else {
            TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, p.height);
            std::vector<uint8_t> line(size_t(TIFFScanlineSize(tif)));
            for (uint32_t y = 0; y < p.height; ++y) {
                std::fill(line.begin(), line.end(), 0);
                for (uint32_t x = 0; x < p.width; ++x) {
                    if (p.bits == 1) {
                        uint8_t v;
                        pixel(x, y, &v);
                        if (v) line[x / 8] |= uint8_t(0x80 >> (x % 8));
                    } else {
                        pixel(x, y, &line[size_t(x) * p.samples]);
                    }
                }
                if (TIFFWriteScanline(tif, line.data(), y, 0) < 0) return false;
            }
        }
        if (!TIFFWriteDirectory(tif)) return false;
    }
    TIFFClose(tif);
    return true;
}

bool blackAt(const QImage &image, int x, int y) { return qGray(image.pixel(x, y)) < 128; }

} // namespace

class TiffImageTests : public QObject
{
    Q_OBJECT
private slots:
    void readsEncodings_data()
    {
        QTest::addColumn<int>("bits");
        QTest::addColumn<int>("samples");
        QTest::addColumn<int>("photometric");
        QTest::addColumn<int>("compression");
        QTest::addColumn<bool>("tiled");
        QTest::addColumn<int>("format");
        QTest::newRow("bilevel G4") << 1 << 1 << int(PHOTOMETRIC_MINISWHITE) << int(COMPRESSION_CCITTFAX4) << false
                                    << int(QImage::Format_Mono);
        QTest::newRow("bilevel black=0") << 1 << 1 << int(PHOTOMETRIC_MINISBLACK) << int(COMPRESSION_PACKBITS) << false
                                         << int(QImage::Format_Mono);
        QTest::newRow("grey LZW") << 8 << 1 << int(PHOTOMETRIC_MINISBLACK) << int(COMPRESSION_LZW) << false
                                  << int(QImage::Format_Grayscale8);
        QTest::newRow("grey white=0") << 8 << 1 << int(PHOTOMETRIC_MINISWHITE) << int(COMPRESSION_NONE) << false
                                      << int(QImage::Format_Grayscale8);
        QTest::newRow("colour deflate") << 8 << 3 << int(PHOTOMETRIC_RGB) << int(COMPRESSION_ADOBE_DEFLATE) << false
                                        << int(QImage::Format_RGB32);
        QTest::newRow("colour tiled") << 8 << 3 << int(PHOTOMETRIC_RGB) << int(COMPRESSION_LZW) << true
                                      << int(QImage::Format_RGB32);
    }
    void readsEncodings()
    {
        QFETCH(int, bits);
        QFETCH(int, samples);
        QFETCH(int, photometric);
        QFETCH(int, compression);
        QFETCH(bool, tiled);
        QFETCH(int, format);
        QTemporaryDir dir;
        const QString path = dir.filePath("page.tif");
        QVERIFY(writeTiff(path, {{64, 48, uint16_t(bits), uint16_t(samples), uint16_t(photometric),
                                  uint16_t(compression), 300, tiled}}));
        QImageReader reader(path);
        QVERIFY(reader.canRead());
        QCOMPARE(reader.format(), QByteArray("tiff"));
        QCOMPARE(reader.size(), QSize(64, 48));
        const QImage image = reader.read();
        QVERIFY2(!image.isNull(), qPrintable(reader.errorString()));
        QCOMPARE(int(image.format()), format);
        QCOMPARE(image.size(), QSize(64, 48));
        QVERIFY(blackAt(image, 15, 15));
        QVERIFY(!blackAt(image, 5, 5));
        QVERIFY(!blackAt(image, 30, 30));
        QCOMPARE(qRound(image.dotsPerMeterX() * 0.0254), 300);
    }

    // a multi-page file: every page, each with its own size and resolution
    void readsEveryPage()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("book.tiff");
        QVERIFY(writeTiff(path, {{40, 30, 1, 1, PHOTOMETRIC_MINISWHITE, COMPRESSION_CCITTFAX4, 300},
                                 {50, 36, 8, 1, PHOTOMETRIC_MINISBLACK, COMPRESSION_LZW, 200},
                                 {60, 44, 8, 3, PHOTOMETRIC_RGB, COMPRESSION_LZW, 150}}));
        QImageReader reader(path);
        QCOMPARE(reader.imageCount(), 3);
        const QList<QSize> sizes{{40, 30}, {50, 36}, {60, 44}};
        const QList<int> dpis{300, 200, 150};
        for (int n = 0; n < 3; ++n) {
            QVERIFY(reader.jumpToImage(n));
            QCOMPARE(reader.currentImageNumber(), n);
            const QImage image = reader.read();
            QVERIFY(!image.isNull());
            QCOMPARE(image.size(), sizes[n]);
            QCOMPARE(qRound(image.dotsPerMeterY() * 0.0254), dpis[n]);
            QVERIFY(blackAt(image, 12, 12));
        }
        QVERIFY(!reader.jumpToImage(3));
    }

    // A TIFF of several pages opens as a document of pages, like a PDF;
    // a TIFF of one page stays an image
    void opensPagesOfATiff()
    {
        using namespace yagf::processing;
        QTemporaryDir dir;
        const QString book = dir.filePath("book.tif"), single = dir.filePath("single.tif");
        QVERIFY(writeTiff(book, {{40, 30, 1, 1, PHOTOMETRIC_MINISWHITE, COMPRESSION_CCITTFAX4, 300},
                                 {50, 36, 8, 1, PHOTOMETRIC_MINISBLACK, COMPRESSION_LZW, 200},
                                 {60, 44, 8, 3, PHOTOMETRIC_RGB, COMPRESSION_LZW, 150}}));
        QVERIFY(writeTiff(single, {{40, 30, 1, 1, PHOTOMETRIC_MINISWHITE, COMPRESSION_CCITTFAX4, 300}}));
        QCOMPARE(tiffPageCount(book), 3);
        QCOMPARE(tiffPageCount(single), 1);
        QCOMPARE(tiffPageCount(dir.filePath("missing.tif")), 0);
        QVERIFY(pageSourceKind(book) == PageSourceKind::Tiff);
        QVERIFY(isPagedSource(book) && !rendersAtDpi(book));
        QVERIFY(pageSourceKind(single) == PageSourceKind::Image && !isPagedSource(single));

        DocumentProcessor processor;
        QSignalSpy opened(&processor, &DocumentProcessor::documentOpened);
        QSignalSpy rendered(&processor, &DocumentProcessor::pageRendered);
        QSignalSpy thumbnails(&processor, &DocumentProcessor::thumbnailReady);
        QSignalSpy failed(&processor, &DocumentProcessor::failed);
        processor.openDocument(book);
        QTRY_COMPARE(opened.size(), 1);
        QCOMPARE(opened.first().first().toInt(), 3);
        // every page as it is: its size and resolution, not drawn at 150 dpi
        const QList<QSize> sizes{{40, 30}, {50, 36}, {60, 44}};
        const QList<int> dpis{300, 200, 150};
        for (int n = 1; n <= 3; ++n) {
            processor.renderDocumentPage(n);
            QTRY_COMPARE(rendered.size(), n);
            QCOMPARE(rendered.last().at(0).toInt(), n);
            const QImage page(rendered.last().at(1).toString());
            QCOMPARE(page.size(), sizes[n - 1]);
            QCOMPARE(qRound(page.dotsPerMeterY() * 0.0254), dpis[n - 1]);
            QVERIFY(blackAt(page, 12, 12));
            QCOMPARE(processor.renderedDpi(n), 150);
        }
        processor.startThumbnails(3);
        QTRY_COMPARE(thumbnails.size(), 3);
        for (const auto &thumbnail : thumbnails) {
            const QImage image(thumbnail.at(1).toString());
            QVERIFY(!image.isNull() && std::max(image.width(), image.height()) == 160);
        }
        QVERIFY(failed.isEmpty());
        // a page the file does not have
        processor.renderDocumentPage(1);
        QTRY_COMPARE(rendered.size(), 4);	// already there
        QVERIFY(!writeTiffPage(book, 4, dir.filePath("none.png")));
        QVERIFY(!QFile::exists(dir.filePath("none.png")));
    }

    // found by its content, without a name: from memory, as for clipboard data
    void readsFromMemoryByContent()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("scan.dat");
        QVERIFY(writeTiff(path, {{32, 32, 8, 1, PHOTOMETRIC_MINISBLACK, COMPRESSION_NONE, 300}}));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QByteArray bytes = file.readAll();
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        QImageReader reader(&buffer);
        const QImage image = reader.read();
        QVERIFY(!image.isNull());
        QVERIFY(blackAt(image, 15, 15));
    }

    // a page stored turned (orientation tag) comes out upright
    void turnsByOrientation()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("turned.tif");
        Page page{64, 48, 8, 1, PHOTOMETRIC_MINISBLACK, COMPRESSION_NONE, 300};
        page.orientation = ORIENTATION_BOTLEFT;	// stored bottom row first
        QVERIFY(writeTiff(path, {page}));
        const QImage image = QImageReader(path).read();
        QVERIFY(!image.isNull());
        QVERIFY(blackAt(image, 15, 48 - 1 - 15));
        QVERIFY(!blackAt(image, 15, 15));
    }

    void refusesOtherFiles()
    {
        QByteArray bytes("not a TIFF file at all");
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        QImageReader reader(&buffer, "tiff");
        QVERIFY(reader.read().isNull());
        QByteArray truncated("II*\0\x08\0\0\0", 8);
        QBuffer cut(&truncated);
        QVERIFY(cut.open(QIODevice::ReadOnly));
        QVERIFY(QImageReader(&cut).read().isNull());
    }

    void listedAsSupported()
    {
        QVERIFY(QImageReader::supportedImageFormats().contains("tiff"));
        QVERIFY(QImageReader::supportedImageFormats().contains("tif"));
    }
};

QTEST_MAIN(TiffImageTests)
#include "tiffimage_tests.moc"
