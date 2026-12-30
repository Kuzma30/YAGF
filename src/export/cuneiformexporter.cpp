#include "cuneiformexporter.h"
#include "cuneiformengine.h"
#include "exportpage.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryDir>

namespace yagf::processing {

namespace {

ExportResult failure(const QString &error)
{
    return {.status = ExportResult::Status::Error, .error = error};
}

ExportResult withStatus(ExportResult::Status status)
{
    ExportResult result;
    result.status = status;
    return result;
}

ExportResult cancelled()
{
    return withStatus(ExportResult::Status::Cancelled);
}

QString formatName(CuneiformExporter::Format format)
{
    switch (format) {
    case CuneiformExporter::Format::Pdf: return QStringLiteral("pdf");
    case CuneiformExporter::Format::Docx: return QStringLiteral("docx");
    case CuneiformExporter::Format::Latex: return QStringLiteral("latex");
    }
    return {};
}

// The formats `cuneiform -f` lists, one a line: "pdf  searchable PDF: ..."
QStringList cuneiformFormats(const QString &executable)
{
    QProcess process;
    process.start(executable, {QStringLiteral("-f")});
    if (!process.waitForFinished(5000)) {
        process.kill();
        process.waitForFinished();
        return {};
    }
    QStringList formats;
    static const QRegularExpression line(QStringLiteral("^\\s*([a-z0-9]+)\\s"), QRegularExpression::MultilineOption);
    const QString output = QString::fromUtf8(process.readAllStandardOutput() + process.readAllStandardError());
    for (auto it = line.globalMatch(output); it.hasNext();) formats.append(it.next().captured(1));
    return formats;
}

// Whether this cuneiform straightens and turns pages itself (--deskew and
// --orientation in the usage it prints without arguments)
bool turnsPages(const QString &executable)
{
    QProcess process;
    process.start(executable, {});
    if (!process.waitForFinished(5000)) {
        process.kill();
        process.waitForFinished();
        return false;
    }
    return (process.readAllStandardOutput() + process.readAllStandardError()).contains("--deskew");
}

} // namespace

QString CuneiformExporter::suffix(Format format)
{
    return format == Format::Latex ? QStringLiteral("tex") : formatName(format);
}

std::optional<QString> CuneiformExporter::unavailable(Format format)
{
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
    if (executable.isEmpty()) return QStringLiteral("cuneiform is not installed or is not on PATH.");
    if (!cuneiformFormats(executable).contains(formatName(format)))
        return QStringLiteral("This cuneiform cannot write %1: cuneiform-ai 1.2 or later can.").arg(formatName(format));
    return std::nullopt;
}

QString CuneiformExporter::language(const core::OcrDocument &document)
{
    QHash<QString, int> count;
    for (const auto &page : document.pages)
        if (!page.language.isEmpty() && page.language != QStringLiteral("auto"))
            ++count[CuneiformEngine::modelLanguage(page.language)];
    QString best;
    for (auto it = count.cbegin(); it != count.cend(); ++it)
        if (best.isEmpty() || it.value() > count.value(best) || (it.value() == count.value(best) && it.key() < best))
            best = it.key();
    return best.isEmpty() ? CuneiformEngine::modelLanguage(document.language) : best;
}

ExportResult CuneiformExporter::write(const core::OcrDocument &document, const QString &destination, Format format,
                                      const std::atomic_bool &stop, const ExportProgress &progress,
                                      std::optional<int> onlyPage)
{
    if (stop.load()) return cancelled();
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("cuneiform"));
    if (executable.isEmpty()) return failure(QStringLiteral("cuneiform is not installed or is not on PATH."));
    QVector<int> numbers;
    if (onlyPage) numbers.append(*onlyPage);
    else
        for (int n = 1; n <= std::max<int>(document.totalPages, document.pages.isEmpty() ? 0 : document.pages.last().number); ++n)
            numbers.append(n);
    if (numbers.isEmpty()) return failure(QStringLiteral("The document has no pages."));
    QTemporaryDir temporary;
    if (!temporary.isValid()) return failure(QStringLiteral("Could not create temporary export files."));
    // Half of the progress: the page images; the other half: Cuneiform's pages
    const qsizetype total = numbers.size() * 2;
    QStringList images;
    for (qsizetype k = 0; k < numbers.size(); ++k) {
        if (stop.load()) return cancelled();
        auto image = readExportPage(document, numbers[k], temporary, stop, true);
        if (!image) return image.error();
        // Cuneiform reads BMP whatever it was built with; no alpha; it sizes
        // letters by the resolution (QImage's default 72 dpi is no scan's)
        QImage page = image->hasAlphaChannel() || image->depth() > 24
            ? (image->allGray() ? image->convertToFormat(QImage::Format_Grayscale8)
                                : image->convertToFormat(QImage::Format_RGB888))
            : *image;
        if (page.dotsPerMeterX() < 3937) {
            page.setDotsPerMeterX(11811);
            page.setDotsPerMeterY(11811);
        }
        const QString path = temporary.filePath(QStringLiteral("page-%1.bmp").arg(numbers[k], 5, 10, QLatin1Char('0')));
        if (!page.save(path, "BMP")) return failure(QStringLiteral("Could not prepare page %1 for Cuneiform.").arg(numbers[k]));
        images.append(path);
        if (progress) progress(k + 1, total);
    }
    // PDF and DOCX are written beside the images, then moved; a LaTeX
    // result goes straight to its place, as its pictures folder is named
    // after it (<name>_files)
    const bool direct = format == Format::Latex;
    const QString output = direct ? destination : temporary.filePath(QStringLiteral("result.") + suffix(format));
    QStringList arguments{QStringLiteral("-l"), language(document), QStringLiteral("-f"), formatName(format),
                          QStringLiteral("-o"), output};
    // the pages are as YAGF straightened and turned them
    if (turnsPages(executable))
        arguments << QStringLiteral("--deskew") << QStringLiteral("off")
                  << QStringLiteral("--orientation") << QStringLiteral("off");
    // the pages several at once, for a cuneiform with --jobs
    if (const int atOnce = CuneiformEngine::pagesAtOnce(); atOnce > 1 && images.size() > 1)
        arguments << QStringLiteral("--jobs") << QString::number(std::min<qsizetype>(atOnce, images.size()));
    arguments += images;
    QProcess process;
    process.setWorkingDirectory(temporary.path());
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start(executable, arguments);
    if (!process.waitForStarted(10'000))
        return failure(QStringLiteral("Could not start cuneiform: %1").arg(process.errorString()));
    QElapsedTimer timer;
    timer.start();
    // a page takes seconds; give each two minutes
    const qint64 timeout = 60'000 + 120'000 * qint64(numbers.size());
    qsizetype done = 0;
    QByteArray pending;
    while (process.state() != QProcess::NotRunning) {
        if (stop.load() || timer.elapsed() > timeout) {
            process.kill();
            process.waitForFinished(2000);
            if (direct) QFile::remove(destination);
            return stop.load() ? cancelled() : failure(QStringLiteral("Cuneiform timed out."));
        }
        process.waitForReadyRead(100);
        pending += process.readAllStandardOutput();
        // "page-00001.bmp: Page 1 of 1" a page when there are several inputs
        for (qsizetype nl; (nl = pending.indexOf('\n')) >= 0; pending.remove(0, nl + 1))
            if (pending.left(nl).contains("Page ") && done < numbers.size() && progress)
                progress(numbers.size() + ++done, total);
    }
    const QString diagnostics = QString::fromUtf8(process.readAllStandardError()).trimmed();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 || !QFileInfo(output).isFile()) {
        if (direct) QFile::remove(destination);
        return failure(QStringLiteral("Cuneiform failed: %1").arg(diagnostics.isEmpty()
            ? QStringLiteral("no %1 was written").arg(formatName(format)) : diagnostics.right(2048)));
    }
    if (!direct) {
        if (stop.load()) return cancelled();
        const QString part = destination + QStringLiteral(".part");
        QFile::remove(part);
        if (!QFile::copy(output, part)) return failure(QStringLiteral("Could not write %1.").arg(destination));
        QFile::remove(destination);
        if (!QFile::rename(part, destination)) {
            QFile::remove(part);
            return failure(QStringLiteral("Could not write %1.").arg(destination));
        }
    }
    if (progress) progress(total, total);
    return withStatus(ExportResult::Status::Success);
}

} // namespace yagf::processing
