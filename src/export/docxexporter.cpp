#include "docxexporter.h"
#include "detail/exportcommand.h"
#include "latexdocumentexporter.h"

#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTemporaryDir>

namespace yagf::processing {

QString DocxExporter::suffix(Format format)
{
    switch (format) {
    case Format::Odt: return QStringLiteral("odt");
    case Format::Rtf: return QStringLiteral("rtf");
    case Format::Epub: return QStringLiteral("epub");
    case Format::Docx: break;
    }
    return QStringLiteral("docx");
}

ExportResult DocxExporter::write(const core::OcrDocument &document, const QString &destination,
                                 const std::atomic_bool &cancelled, const ExportProgress &progress, Format format)
{
    const auto failure = [](const QString &error) {
        return ExportResult{.status = ExportResult::Status::Error, .error = error};
    };
    if (cancelled.load()) return {.status = ExportResult::Status::Cancelled};
    if (QStandardPaths::findExecutable("pandoc").isEmpty())
        return failure(QStringLiteral("Install Pandoc to export a document as .%1.").arg(suffix(format)));

    QTemporaryDir work;
    if (!work.isValid()) return failure(work.errorString());
    const auto prepared = LatexDocumentExporter::write(document, work.filePath("document.tex"), cancelled, progress);
    if (prepared.status != ExportResult::Status::Success) return prepared;

    if (!QFile::copy(":/export/docx.lua", work.filePath("docx.lua")))
        return failure(QStringLiteral("Could not prepare the Word export filter."));
    const QString target = format == Format::Epub ? QStringLiteral("epub3") : suffix(format);
    const QString made = QStringLiteral("document.") + suffix(format);
    QStringList arguments{"--from=latex+raw_tex", "--to=" + target, "--fail-if-warnings", "--lua-filter=docx.lua",
                          "--output=" + made};
    if (format == Format::Rtf) {
        // RTF has no equations: Pandoc keeps them as TeX, with a warning that is no failure
        arguments.removeAll(QStringLiteral("--fail-if-warnings"));
        arguments << "--standalone";
    }
    if (format == Format::Epub) {
        // an e-book needs a title: the source file's name
        QString title = QFileInfo(document.sourcePath).completeBaseName();
        arguments << "--mathml";	// equations as MathML, which EPUB 3 readers show
        arguments << "--metadata=title:" + (title.isEmpty() ? QStringLiteral("Document") : title);
    }
    arguments << "document.tex";
    const auto converted = detail::runExportCommand("pandoc", arguments, cancelled, work.path());
    if (converted.status != ExportResult::Status::Success) return converted;

    QFile source(work.filePath(made));
    if (!source.open(QIODevice::ReadOnly)) return failure(source.errorString());
    if (source.size() == 0) return failure(QStringLiteral("Pandoc produced an empty %1 file.").arg(suffix(format)));
    QSaveFile output(destination);
    if (!output.open(QIODevice::WriteOnly)) return failure(output.errorString());
    char buffer[64 * 1024];
    while (!source.atEnd()) {
        if (cancelled.load()) return {.status = ExportResult::Status::Cancelled};
        const auto size = source.read(buffer, sizeof buffer);
        if (size <= 0) return failure(source.errorString());
        if (output.write(buffer, size) != size) return failure(output.errorString());
    }
    if (cancelled.load()) return {.status = ExportResult::Status::Cancelled};
    if (!output.commit()) return failure(output.errorString());
    return {.status = ExportResult::Status::Success};
}

} // namespace yagf::processing
