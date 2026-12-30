#include "cuneiformahead.h"
#include "imageprocessor.h"

#include <QCryptographicHash>
#include <QImageReader>
#include <QTemporaryDir>
#include <QtConcurrent>

namespace yagf::processing {

namespace {

struct Work {
    CuneiformAheadPage page;
    CuneiformAheadReading reading;
    CuneiformEngine::PageFile file;
    bool ok = false;
};

// The page as DocumentProcessor gives it to its recognition
QImage loadPage(const CuneiformAheadPage &page)
{
    QImageReader reader(page.path);
    reader.setAutoTransform(true);
    const QImage source = reader.read();
    if (source.isNull()) return {};
    auto processed = ImageProcessor::apply(source, page.preprocessing);
    return processed ? *processed : QImage{};
}

bool save(Work &work, const QImage &image)
{
    work.file.size = image.size();
    return CuneiformEngine::savePage(image, work.file.path);
}

// The pages there are still, in their order
QVector<qsizetype> remaining(const QVector<Work> &works)
{
    QVector<qsizetype> indices;
    for (qsizetype n = 0; n < works.size(); ++n) if (works[n].ok) indices.append(n);
    return indices;
}

} // namespace

QByteArray ocrImageKey(const QImage &image)
{
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(QByteArray::number(image.width()) + 'x' + QByteArray::number(image.height()) + ' ' +
                 QByteArray::number(int(image.format())) + ' ' + QByteArray::number(image.dotsPerMeterX()) + ' ' +
                 QByteArray::number(image.dotsPerMeterY()));
    for (const QRgb colour : image.colorTable()) hash.addData(QByteArray::number(colour, 16));
    // (without the ends of the lines, whose bits are anything)
    const qsizetype bits = qsizetype(image.width()) * image.depth();
    for (int y = 0; y < image.height(); ++y) {
        const auto *line = reinterpret_cast<const char *>(image.constScanLine(y));
        hash.addData(QByteArrayView(line, bits / 8));
        for (int x = int(bits / 8 * 8 / std::max(1, image.depth())); bits % 8 && x < image.width(); ++x)
            hash.addData(QByteArrayView(image.pixelIndex(x, y) ? "1" : "0", 1));
    }
    return hash.result();
}

CuneiformAhead readCuneiformAhead(const QVector<CuneiformAheadPage> &pages, const QString &language,
                                  std::stop_token stop, const OcrProgress &progress)
{
    CuneiformAhead ahead;
    QTemporaryDir temporary;
    if (pages.size() < 2 || !temporary.isValid()) return ahead;	// one page gains nothing
    QVector<Work> works;
    bool prepares = false;
    for (const auto &page : pages) {
        works.append({page, {}, {temporary.filePath(QStringLiteral("page-%1.bmp").arg(page.number)), {}}, true});
        prepares |= page.prepare;
    }
    if (prepares) {
        if (progress) progress(QStringLiteral("Preparing pages with Cuneiform"), 0, 0);
        QtConcurrent::blockingMap(works, [&stop](Work &work) {
            if (!work.page.prepare || stop.stop_requested()) return;
            const QImage image = loadPage(work.page);
            work.reading.pageKey = ocrImageKey(image);
            work.ok = !image.isNull() && save(work, image);
        });
        QVector<qsizetype> indices;
        QVector<CuneiformEngine::PageFile> files;
        for (const auto n : remaining(works)) if (works[n].page.prepare) {
            indices.append(n);
            files.append(works[n].file);
        }
        if (stop.stop_requested()) return ahead;
        if (!files.isEmpty()) {
            const auto prepared = CuneiformEngine::preparePages(files, language, stop);
            for (qsizetype k = 0; k < indices.size(); ++k) {
                Work &work = works[indices[k]];
                if (prepared) work.reading.preparation = (*prepared)[k];
                work.ok = work.reading.preparation.has_value();
            }
        }
    }
    if (progress) progress(QStringLiteral("Reading pages with Cuneiform"), 0, int(works.size()));
    QtConcurrent::blockingMap(works, [&stop](Work &work) {
        if (!work.ok || stop.stop_requested()) return;
        work.ok = false;
        QImage image = loadPage(work.page);
        if (image.isNull()) return;
        if (work.reading.preparation) {
            const auto &settings = work.reading.preparation->settings;
            if (!ImageProcessor::coordinatePipeline(image.size(), settings, work.page.pdfDpi)) return;
            auto turned = ImageProcessor::apply(image, settings);
            if (!turned) return;
            image = std::move(*turned);
        }
        if (work.page.dpi > 0) {
            image.setDotsPerMeterX(qRound(work.page.dpi / 0.0254));
            image.setDotsPerMeterY(qRound(work.page.dpi / 0.0254));
        }
        work.reading.readKey = ocrImageKey(image);
        work.ok = save(work, image);
    });
    if (stop.stop_requested()) return ahead;
    const auto indices = remaining(works);
    QVector<CuneiformEngine::PageFile> files;
    for (const auto n : indices) files.append(works[n].file);
    const auto read = CuneiformEngine::readPages(files, language, stop, progress);
    for (qsizetype k = 0; k < indices.size(); ++k) {
        Work &work = works[indices[k]];
        if (read) work.reading.output = (*read)[k];
        ahead.insert(work.page.number, std::move(work.reading));
    }
    return ahead;
}

} // namespace yagf::processing
