// Barcode blocks: a block marked "barcode" is read with ZBar whatever engine
// reads the page; the page's words in it give way to one "barcode" region
// with its codes, a line each. Skipped (77) without ZBar.
#include "barcodereader.h"
#include "documentprocessor.h"
#include "ocrdocument.h"
#include "recognitionadapter.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace yagf::processing;

namespace {

// Reads a title over the codes, and some noise where the codes are
class PageEngine final : public IOcrEngine {
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("fake"); }
    [[nodiscard]] EngineCapabilities capabilities() const override
    { return {.supportsRegions = true, .supportsWordBoxes = true}; }
    std::expected<yagf::core::RecognitionResult, OcrError> recognizeResult(
        const QImage &image, const OcrOptions &options, std::stop_token) override
    {
        yagf::core::OcrPage page;
        page.number = options.pageNumber;
        page.width = page.sourceWidth = image.width();
        page.height = page.sourceHeight = image.height();
        page.engineId = id();
        page.language = options.language;
        if (image.width() != 420) return recognitionFromPage(page);	// a piece of the page: nothing
        page.words.append({options.pageNumber, 1, 1, 1, QRect(10, 10, 60, 14), "Invoice", "Invoice", 90});
        page.words.append({options.pageNumber, 2, 1, 1, QRect(40, 100, 60, 14), "|||ll|", "|||ll|", 20});
        page.rebuildHierarchy();
        return recognitionFromPage(page);
    }
};

struct Outcome { bool done = false; yagf::core::OcrPage page; QStringList warnings; QString failure; };

Outcome run(DocumentProcessor &processor, const QString &imagePath)
{
    Outcome outcome;
    QEventLoop loop;
    const auto a = QObject::connect(&processor, &DocumentProcessor::recognized, &loop,
        [&](const yagf::core::OcrPage &page, const QPoint &, const QRect &) { outcome.page = page; outcome.done = true; loop.quit(); });
    const auto b = QObject::connect(&processor, &DocumentProcessor::failed, &loop,
        [&](const QString &message) { outcome.failure = message; loop.quit(); });
    const auto c = QObject::connect(&processor, &DocumentProcessor::specialistWarning, &loop,
        [&](const QString &message) { outcome.warnings.append(message); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    processor.recognize(imagePath, QStringLiteral("eng"), 1);
    loop.exec();
    QObject::disconnect(a); QObject::disconnect(b); QObject::disconnect(c);
    return outcome;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (!barcodeReaderAvailable()) {
        std::puts("SKIP: ZBar (libzbar0) is not installed");
        assert(!readBarcodes(QImage(10, 10, QImage::Format_RGB32)));
        return 77;
    }
    QImage image(QStringLiteral(YAGF_TEST_DATA "/barcodes.png"));
    assert(!image.isNull());
    // the codes on the page, top to bottom, left to right
    auto codes = readBarcodes(image);
    assert(codes && codes->size() == 3);
    assert((*codes)[0].format == "EAN-13" && (*codes)[0].text == "4820024700016");
    assert((*codes)[1].format == "QR-Code" && (*codes)[1].text == QStringLiteral("https://example.org/книга"));
    assert((*codes)[2].format == "CODE-128" && (*codes)[2].text == "YAGF-2026");
    assert(image.rect().contains((*codes)[2].bounds) && (*codes)[2].bounds.top() > 200);
    QImage blank(200, 100, QImage::Format_RGB32);
    blank.fill(Qt::white);
    assert(readBarcodes(blank) && readBarcodes(blank)->isEmpty());

    QTemporaryDir directory;
    assert(directory.isValid());
    image = image.convertToFormat(QImage::Format_RGB32);
    {
        QPainter painter(&image);	// ink under the title (words over blank paper are dropped)
        painter.fillRect(10, 10, 60, 14, Qt::black);
    }
    const QString imagePath = directory.filePath("page.png");
    assert(image.save(imagePath));
    yagf::core::OcrDocument book;
    book.sourcePath = imagePath;
    book.useRawOcrOutput = true;
    yagf::core::OcrPage page;
    page.width = page.sourceWidth = image.width();
    page.height = page.sourceHeight = image.height();
    yagf::core::ImageRegion codesBlock{QStringLiteral("codes"), QRect(0, 50, 420, 160)};
    codesBlock.content = QStringLiteral("barcode");
    yagf::core::ImageRegion empty{QStringLiteral("empty"), QRect(300, 250, 100, 60)};
    empty.content = QStringLiteral("barcode");
    page.imageRegions = {codesBlock, empty};
    book.replacePage(page);
    DocumentProcessor processor(nullptr, &book);
    processor.setEngine(std::make_unique<PageEngine>());
    for (const bool raw : {true, false}) {
        book.useRawOcrOutput = raw;
        book.replacePage(page);
        auto read = run(processor, imagePath);
        if (!read.done) qFatal("barcode block: %s", qPrintable(read.failure));
        const auto &words = read.page.words;
        assert(std::ranges::any_of(words, [](const auto &w) { return w.text == "Invoice"; }));
        assert(std::ranges::none_of(words, [](const auto &w) { return w.text == "|||ll|"; }));
        const auto code = std::ranges::find_if(words, [](const auto &w) { return w.layoutBlock; });
        assert(code != words.end() && code->text == QStringLiteral("4820024700016\nhttps://example.org/книга"));
        assert(code->bounds == QRect(0, 50, 420, 160) && code->confidence == 100);
        assert(std::ranges::any_of(read.page.regions, [](const auto &r) { return r.type == QStringLiteral("barcode"); }));
        // the block with no code in it says so
        assert(std::ranges::any_of(read.warnings, [](const auto &w) { return w.contains("No barcode"); }));
        for (const auto &block : read.page.imageRegions)
            if (block.id == "codes" || block.id == "empty") assert(block.content == QStringLiteral("barcode") && !block.notText);
        // and the region survives a save and a reload
        yagf::core::OcrDocument saved;
        saved.sourcePath = imagePath;
        saved.replacePage(read.page);
        yagf::core::OcrDocument reloaded;
        QString error;
        assert(yagf::core::OcrDocument::fromJson(saved.toJson(), &reloaded, &error));
        assert(std::ranges::any_of(reloaded.page(1)->regions, [](const auto &r) { return r.type == QStringLiteral("barcode"); }));
        assert(std::ranges::any_of(reloaded.page(1)->imageRegions, [](const auto &b) { return b.id == "codes" && b.content == QStringLiteral("barcode"); }));
    }
    std::puts("barcodeblocks tests passed");
    return 0;
}
