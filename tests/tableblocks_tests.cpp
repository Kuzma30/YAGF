// Table blocks: a block marked "table" is read by Cuneiform's table reader
// (cuneiform --table -f cells) whatever engine reads the page; the page's
// words in it give way to one table region with its cells' layout.
#include "documentprocessor.h"
#include "ocrdocument.h"
#include "recognitionadapter.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace yagf::processing;

namespace {

// Reads a word left of the table and one inside it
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
        page.words.append({options.pageNumber, 1, 1, 1, QRect(10, 10, 40, 12),
                           QStringLiteral("Title"), QStringLiteral("Title"), 90});
        page.words.append({options.pageNumber, 2, 1, 1, QRect(110, 60, 40, 12),
                           QStringLiteral("Season"), QStringLiteral("Season"), 90});
        page.rebuildHierarchy();
        return recognitionFromPage(page);
    }
};

void writeFile(const QString &path, const QByteArray &body, bool executable = false)
{
    QFile file(path);
    assert(file.open(QIODevice::WriteOnly) && file.write(body) == body.size());
    file.close();
    if (executable)
        assert(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
}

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
    QTemporaryDir directory;
    assert(directory.isValid());
    // A stand-in cuneiform with --table: lists the cells format and answers
    // a table run with two rows, the first a header over two columns; it
    // checks that it gets the block's crop (100 x 80 pixels, a BMP)
    writeFile(directory.filePath("result.cells"),
        "page\ttable\trow\tcol\trows\tcols\tleft\ttop\twidth\theight\ttext\n"
        "1\t1\t0\t0\t1\t2\t5\t5\t90\t10\tSeason\n"
        "1\t1\t1\t0\t1\t1\t5\t30\t40\t10\tSpring\n"
        "1\t1\t1\t1\t1\t1\t55\t30\t40\t10\t1250\n");
    writeFile(directory.filePath("cuneiform"),
        "#!/bin/sh\n"
        "if [ $# = 0 ]; then echo 'Usage: cuneiform [--table --deskew auto|off --orientation auto|off] imagefile'; exit 0; fi\n"
        "if [ \"$1\" = -f ] && [ $# = 1 ]; then printf 'Supported formats:\\n    cells  table cells\\n'; [ -n \"$TEST_NO_CELLS\" ] && printf '    tsv  words\\n' >&2; exit 1; fi\n"
        "[ -n \"$TEST_NO_CELLS\" ] && exit 9\n"
        "[ \"$4\" = cells ] && [ \"$7\" = --table ] || exit 5\n"
        "[ \"$(head -c 2 \"${12}\")\" = BM ] && [ \"$(od -An -tu4 -j18 -N8 \"${12}\" | tr -s ' ')\" = ' 100 80' ] || exit 6\n"
        "cp \"$TEST_CELLS_FILE\" \"$6\"\n", true);
    qputenv("PATH", QFile::encodeName(directory.path()) + ':' + qgetenv("PATH"));
    qputenv("TEST_CELLS_FILE", QFile::encodeName(directory.filePath("result.cells")));

    QImage image(300, 200, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        // ink under the words (words over blank paper are dropped)
        QPainter painter(&image);
        painter.fillRect(10, 10, 40, 12, Qt::black);
        painter.fillRect(110, 60, 40, 12, Qt::black);
    }
    const QString imagePath = directory.filePath("page.png");
    assert(image.save(imagePath));

    yagf::core::OcrDocument book;
    book.sourcePath = imagePath;
    book.useRawOcrOutput = true;
    yagf::core::OcrPage page;
    page.width = page.sourceWidth = image.width();
    page.height = page.sourceHeight = image.height();
    yagf::core::ImageRegion table{QStringLiteral("table-block"), QRect(100, 50, 100, 80)};
    table.content = QStringLiteral("table");
    page.imageRegions = {table};
    book.replacePage(page);
    DocumentProcessor processor(nullptr, &book);
    processor.setEngine(std::make_unique<PageEngine>());

    auto read = run(processor, imagePath);
    if (!read.done) qFatal("table block: %s", qPrintable(read.failure));
    // the word outside stays; the one inside gives way to the table
    const auto &words = read.page.words;
    assert(words.size() == 2 && words[0].text == QStringLiteral("Title"));
    assert(words[1].layoutBlock && words[1].bounds == QRect(100, 50, 100, 80));
    assert(words[1].text == QStringLiteral("Season\nSpring\t1250"));
    const auto region = std::ranges::find_if(read.page.regions, [](const auto &r) { return r.type == QStringLiteral("table"); });
    assert(region != read.page.regions.end());
    assert(yagf::core::OcrRegion::validTableLayout(region->tableLayout) && region->tableLayout.size() == 2);
    assert(region->tableLayout[0].toArray()[0].toObject()["colspan"].toInt() == 2);
    assert(region->tableLayout[1].toArray().size() == 2);
    // the block stays a table block
    for (const auto &block : read.page.imageRegions)
        if (block.id == table.id) assert(block.content == QStringLiteral("table") && !block.notText);
    // the table survives a save and a reload of the project
    yagf::core::OcrDocument saved;
    saved.sourcePath = imagePath;
    saved.replacePage(read.page);
    yagf::core::OcrDocument reloaded;
    QString error;
    assert(yagf::core::OcrDocument::fromJson(saved.toJson(), &reloaded, &error));
    const auto *again = reloaded.page(1);
    assert(again && std::ranges::any_of(again->regions, [](const auto &r) { return r.type == QStringLiteral("table") && r.tableLayout.size() == 2; }));

    // The same in YAGF's corrected layout mode (the default)
    book.useRawOcrOutput = false;
    book.replacePage(page);
    auto corrected = run(processor, imagePath);
    if (!corrected.done) qFatal("table block, corrected layout: %s", qPrintable(corrected.failure));
    assert(std::ranges::any_of(corrected.page.words, [](const auto &w) { return w.text == QStringLiteral("Title"); }));
    assert(std::ranges::none_of(corrected.page.words, [](const auto &w) { return w.text == QStringLiteral("Season"); }));
    assert(std::ranges::any_of(corrected.page.regions, [](const auto &r) { return r.type == QStringLiteral("table") && r.tableLayout.size() == 2; }));
    for (const auto &block : corrected.page.imageRegions)
        if (block.id == table.id) assert(block.content == QStringLiteral("table") && !block.notText);
    book.useRawOcrOutput = true;

    // A cuneiform without table cells: a warning, and the block read as text
    qputenv("TEST_NO_CELLS", "1");
    writeFile(directory.filePath("cuneiform"),
        "#!/bin/sh\n"
        "if [ $# = 0 ]; then echo 'Usage: cuneiform imagefile'; exit 0; fi\n"
        "if [ \"$1\" = -f ]; then printf 'Supported formats:\\n    tsv  words\\n'; exit 1; fi\n"
        "exit 9\n", true);
    // (a new path: the format probe is per executable)
    QTemporaryDir other;
    QFile::copy(directory.filePath("cuneiform"), other.filePath("cuneiform"));
    QFile(other.filePath("cuneiform")).setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner);
    qputenv("PATH", QFile::encodeName(other.path()) + ":/usr/bin:/bin");
    book.replacePage(page);
    auto plain = run(processor, imagePath);
    assert(plain.done && plain.page.words.size() == 2 && plain.page.words[1].text == QStringLiteral("Season"));
    assert(std::ranges::none_of(plain.page.regions, [](const auto &r) { return r.type == QStringLiteral("table"); }));
    assert(std::ranges::any_of(plain.warnings, [](const auto &w) { return w.contains(QStringLiteral("Table blocks need Cuneiform")); }));
    return 0;
}
