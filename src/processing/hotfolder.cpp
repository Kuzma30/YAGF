#include "hotfolder.h"

#include "docxexporter.h"
#include "fb2exporter.h"
#include "pagesource.h"
#include "pdfexporter.h"
#include "tableexporter.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonDocument>
#include <QSaveFile>
#include <QtConcurrent>

namespace yagf::processing {
namespace {

QString freeName(const QDir &folder, const QString &base, const QString &suffix)
{
    QString name = base + QLatin1Char('.') + suffix;
    for (int n = 2; folder.exists(name); ++n) name = QStringLiteral("%1 (%2).%3").arg(base).arg(n).arg(suffix);
    return folder.filePath(name);
}

ExportResult writeText(const QString &path, const QByteArray &data)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        return {.error = file.errorString()};
    return {.status = ExportResult::Status::Success};
}

// One format, in the worker thread
ExportResult exportAs(const core::OcrDocument &book, const QString &path, const QString &format)
{
    static const std::atomic_bool never = false;
    if (format == "txt") return writeText(path, book.plainText().toUtf8());
    if (format == "html") return writeText(path, book.layoutHtml().toUtf8());
    if (format == "json") return writeText(path, QJsonDocument(book.toJson(false)).toJson(QJsonDocument::Indented));
    if (format == "pdf") return PdfExporter::write(book, path, false, never);
    if (format == "docx") return DocxExporter::write(book, path, never, {}, DocxExporter::Format::Docx);
    if (format == "odt") return DocxExporter::write(book, path, never, {}, DocxExporter::Format::Odt);
    if (format == "rtf") return DocxExporter::write(book, path, never, {}, DocxExporter::Format::Rtf);
    if (format == "epub") return DocxExporter::write(book, path, never, {}, DocxExporter::Format::Epub);
    if (format == "fb2") return Fb2Exporter::write(book, path, never);
    if (format == "xlsx" || format == "csv") {
        if (documentTables(book).isEmpty()) return {.status = ExportResult::Status::Cancelled};	// nothing to write
        return TableExporter::write(book, path, format == "xlsx" ? TableExporter::Format::Xlsx : TableExporter::Format::Csv, never);
    }
    return {.error = QStringLiteral("Unknown export format: %1").arg(format)};
}

} // namespace

QStringList HotFolder::formats()
{
    return {"txt", "pdf", "docx", "odt", "rtf", "epub", "fb2", "xlsx", "csv", "html", "json"};
}

HotFolder::HotFolder(QObject *parent) : QObject(parent)
{
    timer.setInterval(2000);
    connect(&timer, &QTimer::timeout, this, &HotFolder::scan);
    connect(&watcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        if (!timer.isActive()) return;
        QTimer::singleShot(300, this, &HotFolder::scan);	// let the first check of a new file come soon
    });
    connect(&exporting, &QFutureWatcher<QPair<QStringList, QString>>::finished, this, [this] {
        const auto [outputs, error] = exporting.result();
        finish(outputs, error);
    });
}

HotFolder::~HotFolder()
{
    if (processor) processor->cancel();
    exporting.waitForFinished();
}

void HotFolder::setEngineFactory(std::function<std::unique_ptr<IOcrEngine>()> factory) { engineFactory = std::move(factory); }
void HotFolder::setCheckInterval(int milliseconds) { timer.setInterval(std::max(50, milliseconds)); }

bool HotFolder::accepts(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "pdf" || suffix == "djvu" || suffix == "djv" || suffix == "tif" || suffix == "tiff") return true;
    return !suffix.isEmpty() && QImageReader::supportedImageFormats().contains(suffix.toLatin1()) && suffix != "svg" && suffix != "svgz";
}

std::expected<void, QString> HotFolder::start(const Settings &settings)
{
    const QFileInfo input(settings.input), output(settings.output);
    if (settings.input.isEmpty() || !input.isDir()) return std::unexpected(tr("Choose an input folder that exists."));
    if (settings.output.isEmpty()) return std::unexpected(tr("Choose an output folder."));
    if (!QDir().mkpath(settings.output)) return std::unexpected(tr("The output folder could not be made: %1").arg(settings.output));
    if (QFileInfo(settings.output).canonicalFilePath() == input.canonicalFilePath())
        return std::unexpected(tr("Choose an output folder other than the input folder."));
    QStringList chosen;
    for (const auto &format : settings.formats)
        if (formats().contains(format.toLower()) && !chosen.contains(format.toLower())) chosen.append(format.toLower());
    if (chosen.isEmpty()) return std::unexpected(tr("Choose at least one export format."));
    if (running) stop();
    config = settings;
    config.formats = chosen;
    if (config.language.trimmed().isEmpty()) config.language = QStringLiteral("eng");
    seen.clear();
    queue.clear();
    watcher.addPath(input.absoluteFilePath());
    running = true;
    timer.start();
    emit runningChanged(true);
    scan();
    return {};
}

void HotFolder::stop()
{
    if (!running) return;
    running = false;
    timer.stop();
    if (!watcher.directories().isEmpty()) watcher.removePaths(watcher.directories());
    queue.clear();
    seen.clear();
    // a file under way finishes; nothing new starts
    emit runningChanged(false);
}

void HotFolder::scan()
{
    if (!running) return;
    const QDir folder(config.input);
    QSet<QString> present;
    for (const QFileInfo &file : folder.entryInfoList(QDir::Files | QDir::Readable, QDir::Name)) {
        const QString path = file.absoluteFilePath();
        if (!accepts(path) || file.fileName().startsWith(QLatin1Char('.')) || path == current || queue.contains(path) || stuck.contains(path)) continue;
        present.insert(path);
        const Seen now{file.size(), file.lastModified().toMSecsSinceEpoch()};
        const auto before = seen.constFind(path);
        if (before != seen.cend() && before->size == now.size && before->modified == now.modified && now.size > 0) {
            seen.remove(path);
            queue.append(path);	// held still over a check: landed
        } else seen.insert(path, now);
    }
    for (auto it = seen.begin(); it != seen.end();) it = present.contains(it.key()) ? std::next(it) : seen.erase(it);
    startNext();
}

void HotFolder::startNext()
{
    if (!current.isEmpty() || queue.isEmpty() || !running) return;
    current = queue.takeFirst();
    if (!QFileInfo::exists(current)) { current.clear(); startNext(); return; }
    warnings.clear();
    book = core::OcrDocument{};
    book.sourcePath = current;
    book.language = config.language;
    processor = std::make_unique<DocumentProcessor>(nullptr, &book);
    if (engineFactory) processor->setEngine(engineFactory());
    book.engine = processor->engineId();
    connect(processor.get(), &DocumentProcessor::documentOpened, this, &HotFolder::recognizeAll);
    connect(processor.get(), &DocumentProcessor::batchPageRecognized, this, [this](core::OcrPage page, const QSize &) {
        book.replacePage(std::move(page));
    });
    connect(processor.get(), &DocumentProcessor::specialistWarning, this, [this](const QString &w) { warnings.append(w); });
    connect(processor.get(), &DocumentProcessor::batchFinished, this, &HotFolder::exportCurrent);
    connect(processor.get(), &DocumentProcessor::failed, this, [this](const QString &message) { finish({}, message); });
    connect(processor.get(), &DocumentProcessor::cancelled, this, [this] { finish({}, tr("Cancelled")); });
    emit fileStarted(current);
    if (isPagedSource(current)) processor->openDocument(current);
    else QMetaObject::invokeMethod(this, [this] { recognizeAll(1); }, Qt::QueuedConnection);
}

void HotFolder::recognizeAll(int pageCount)
{
    if (current.isEmpty()) return;
    book.totalPages = pageCount;
    QVector<BatchPageOptions> pages;
    for (int number = 1; number <= pageCount; ++number) pages.append({.number = number, .language = config.language});
    processor->recognizePages(pages);
}

void HotFolder::exportCurrent()
{
    if (current.isEmpty()) return;
    if (book.pages.isEmpty()) { finish({}, tr("No page could be recognized.")); return; }
    const core::OcrDocument snapshot = book;
    const QDir output(config.output);
    const QString base = QFileInfo(current).completeBaseName();
    const QStringList chosen = config.formats;
    exporting.setFuture(QtConcurrent::run([snapshot, output, base, chosen]() -> QPair<QStringList, QString> {
        QStringList written, errors;
        for (const QString &format : chosen) {
            const QString path = freeName(output, base, format);
            const auto result = exportAs(snapshot, path, format);
            if (result.status == ExportResult::Status::Success) written.append(path);
            else if (result.status == ExportResult::Status::Error) errors.append(QStringLiteral("%1: %2").arg(format, result.error));
        }
        return {written, errors.join(QLatin1Char('\n'))};
    }));
}

void HotFolder::finish(const QStringList &outputs, const QString &error)
{
    if (current.isEmpty()) return;
    const QString path = current;
    // processed when something was written, failed when nothing was
    const QDir input(QFileInfo(path).absolutePath());
    const QString folder = outputs.isEmpty() ? QStringLiteral("failed") : QStringLiteral("processed");
    input.mkpath(folder);
    const QFileInfo file(path);
    const QString moved = freeName(QDir(input.filePath(folder)), file.completeBaseName(), file.suffix());
    QString message = error;
    if (!QFile::rename(path, moved) && (stuck.insert(path), true))
        message += (message.isEmpty() ? QString() : QStringLiteral("\n")) + tr("Could not move the file to %1.").arg(folder);
    if (processor) processor.release()->deleteLater();	// it may be in one of its own signals
    current.clear();
    emit fileFinished(path, outputs, message);
    QMetaObject::invokeMethod(this, &HotFolder::startNext, Qt::QueuedConnection);
}

} // namespace yagf::processing
