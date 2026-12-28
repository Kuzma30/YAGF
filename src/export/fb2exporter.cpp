#include "fb2exporter.h"
#include "exportpage.h"
#include "tableexporter.h"

#include <QBuffer>
#include <QDate>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>
#include <QUuid>

namespace yagf::processing {
namespace {

ExportResult failure(const QString &message) { return {.status = ExportResult::Status::Error, .error = message}; }

QString xml(const QString &text)
{
    QString out = text.toHtmlEscaped();
    out.removeIf([](QChar c) { return c.unicode() < 0x20 && c != '\t' && c != '\n' && c != '\r'; });
    return out;
}

// The book's language as FictionBook wants it (ISO 639-1), from the OCR language.
QString bookLanguage(const core::OcrDocument &document)
{
    QString code = document.language;
    if (code.isEmpty() || code == "auto")
        for (const auto &page : document.pages)
            if (!page.language.isEmpty() && page.language != "auto") { code = page.language; break; }
    code = code.section('+', 0, 0).toLower();
    if (code == "ruseng") return QStringLiteral("ru");
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    const auto language = QLocale::codeToLanguage(code);
    if (language != QLocale::AnyLanguage && language != QLocale::C) {
        const QString shortCode = QLocale::languageToCode(language, QLocale::ISO639Part1);
        if (!shortCode.isEmpty()) return shortCode;
    }
#endif
    return code.size() == 2 ? code : QStringLiteral("en");
}

QString tableXml(const ExportTable &table)
{
    QString out = QStringLiteral("<table>");
    for (int r = 0; r < table.rowCount; ++r) {
        out += QStringLiteral("<tr>");
        for (const auto &cell : table.cells) {
            if (cell.row != r) continue;
            const QString tag = cell.header ? QStringLiteral("th") : QStringLiteral("td");
            out += '<' + tag;
            if (cell.columns > 1) out += QStringLiteral(" colspan=\"%1\"").arg(cell.columns);
            if (cell.rows > 1) out += QStringLiteral(" rowspan=\"%1\"").arg(cell.rows);
            out += '>' + xml(cell.text) + QStringLiteral("</") + tag + '>';
        }
        out += QStringLiteral("</tr>");
    }
    return out + QStringLiteral("</table>");
}

} // namespace

QString Fb2Exporter::reflow(const QString &lines)
{
    QString out;
    for (const auto &raw : lines.split('\n')) {
        const QString line = raw.trimmed();
        if (line.isEmpty()) continue;
        if (out.isEmpty()) out = line;
        else if (out.endsWith('-') && out.size() > 1 && out.at(out.size() - 2).isLetter() && line.at(0).isLower())
            out = out.chopped(1) + line;	// a word broken at the line's end
        else out += ' ' + line;
    }
    return out;
}

ExportResult Fb2Exporter::write(const core::OcrDocument &document, const QString &destination,
                                const std::atomic_bool &cancelled, const ExportProgress &progress)
{
    QTemporaryDir temporary;
    if (!temporary.isValid()) return failure(QStringLiteral("Could not create temporary export directory."));
    const auto tables = documentTables(document);
    QString title = QFileInfo(document.sourcePath).completeBaseName();
    if (title.isEmpty()) title = QStringLiteral("Document");
    const QString today = QDate::currentDate().toString(Qt::ISODate);
    QString body, binaries;
    int figures = 0;
    for (qsizetype n = 0; n < document.pages.size(); ++n) {
        const auto &page = document.pages[n];
        if (!hasExportContent(page)) continue;
        QImage image;
        int tableIndex = 0;
        QString section;
        for (const auto &region : exportRegions(page)) {
            if (cancelled.load()) return {.status = ExportResult::Status::Cancelled};
            const QString text = exportRegionText(region, page);
            if (region.isFigure()) {
                if (image.isNull()) {
                    auto rendered = readExportPage(document, page.number, temporary, cancelled);
                    if (!rendered) return rendered.error();
                    image = std::move(*rendered);
                }
                if (!image.rect().contains(region.bounds))
                    return failure(QStringLiteral("Figure outside page %1.").arg(page.number));
                QBuffer png;
                if (!png.open(QIODevice::WriteOnly) || !image.copy(region.bounds).save(&png, "PNG"))
                    return failure(QStringLiteral("Could not encode figure on page %1.").arg(page.number));
                const QString id = QStringLiteral("figure%1.png").arg(++figures);
                section += QStringLiteral("<image l:href=\"#%1\"/>").arg(id);
                binaries += QStringLiteral("<binary id=\"%1\" content-type=\"image/png\">%2</binary>\n")
                                .arg(id, QString::fromLatin1(png.data().toBase64()));
                continue;
            }
            if (region.type == QStringLiteral("table")) {
                ++tableIndex;
                for (const auto &table : tables)
                    if (table.page == page.number && table.index == tableIndex) section += tableXml(table);
                continue;
            }
            if (region.type == QStringLiteral("barcode")) {	// a code a line, kept as read
                for (const auto &code : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
                    section += QStringLiteral("<p><code>%1</code></p>").arg(xml(code.trimmed()));
                continue;
            }
            for (const auto &paragraph : text.split(QStringLiteral("\n\n"), Qt::SkipEmptyParts)) {
                const QString line = reflow(paragraph);
                if (line.isEmpty()) continue;
                if (region.type == "heading" || region.type == "sectionheader" || region.type == "title")
                    section += QStringLiteral("<subtitle>%1</subtitle>").arg(xml(line));
                else if (region.type == "equation" || region.type == "formula" || region.type == "code")
                    section += QStringLiteral("<p><code>%1</code></p>").arg(xml(paragraph.trimmed()));
                else if (region.type == "caption")
                    section += QStringLiteral("<p><emphasis>%1</emphasis></p>").arg(xml(line));
                else section += QStringLiteral("<p>%1</p>").arg(xml(line));
            }
        }
        // a section must hold something: a page of pictures alone still has its images
        if (!section.isEmpty()) body += QStringLiteral("<section>") + section + QStringLiteral("</section>\n");
        if (progress) progress(n + 1, document.pages.size());
    }
    if (body.isEmpty()) return failure(QStringLiteral("The document has no recognized text to export."));
    const QString book = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<FictionBook xmlns=\"http://www.gribuser.ru/xml/fictionbook/2.0\" xmlns:l=\"http://www.w3.org/1999/xlink\">\n"
        "<description><title-info><genre>nonfiction</genre><author><nickname>YAGF</nickname></author>"
        "<book-title>%1</book-title><lang>%2</lang></title-info>"
        "<document-info><author><nickname>YAGF</nickname></author><program-used>YAGF</program-used>"
        "<date value=\"%3\">%3</date><id>%4</id><version>1.0</version></document-info></description>\n"
        "<body>\n%5</body>\n%6</FictionBook>\n")
        .arg(xml(title), bookLanguage(document), today, QUuid::createUuid().toString(QUuid::WithoutBraces), body, binaries);
    if (cancelled.load()) return {.status = ExportResult::Status::Cancelled};
    QSaveFile file(destination);
    const QByteArray data = book.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) return failure(file.errorString());
    if (!file.commit()) return failure(file.errorString());
    return {.status = ExportResult::Status::Success};
}

} // namespace yagf::processing
