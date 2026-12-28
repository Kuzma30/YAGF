#include "tableexporter.h"
#include "detail/zipwriter.h"
#include "exportpage.h"

#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

namespace yagf::processing {
namespace {

ExportResult failure(const QString &message) { return {.status = ExportResult::Status::Error, .error = message}; }

// A table's text and layout on its grid; rows a merged cell covers are skipped as they come.
ExportTable layTable(const QString &text, const QJsonArray &layout)
{
    ExportTable table;
    const QStringList rows = text.split('\n');
    QSet<quint64> taken;
    const auto key = [](int r, int c) { return quint64(quint32(r)) << 32 | quint32(c); };
    for (int r = 0; r < rows.size(); ++r) {
        const QStringList cells = rows[r].split('\t');
        const QJsonArray formats = layout.size() == rows.size() ? layout[r].toArray() : QJsonArray{};
        int column = 0;
        for (int j = 0; j < cells.size(); ++j) {
            const QJsonObject format = formats.size() == cells.size() ? formats[j].toObject() : QJsonObject{};
            while (taken.contains(key(r, column))) ++column;
            ExportTable::Cell cell{r, column, std::max(1, format.value("rowspan").toInt(1)),
                                   std::max(1, format.value("colspan").toInt(1)), cells[j].trimmed(),
                                   format.value("header").toBool()};
            for (int dr = 0; dr < cell.rows; ++dr)
                for (int dc = 0; dc < cell.columns; ++dc) taken.insert(key(r + dr, column + dc));
            table.rowCount = std::max(table.rowCount, r + cell.rows);
            table.columnCount = std::max(table.columnCount, column + cell.columns);
            column += cell.columns;
            table.cells.append(std::move(cell));
        }
    }
    return table;
}

QString csvField(const QString &text)
{
    if (!text.contains(QRegularExpression(QStringLiteral("[\",\\r\\n]"))) && text.trimmed() == text) return text;
    return '"' + QString(text).replace('"', QStringLiteral("\"\"")) + '"';
}

QString columnName(int column)
{
    QString name;
    for (int c = column + 1; c > 0; c = (c - 1) / 26) name.prepend(QChar('A' + (c - 1) % 26));
    return name;
}

QString cellName(int row, int column) { return columnName(column) + QString::number(row + 1); }

QString xml(const QString &text)
{
    QString out = text.toHtmlEscaped();
    // characters XML 1.0 has no place for
    out.removeIf([](QChar c) { return c.unicode() < 0x20 && c != '\t' && c != '\n' && c != '\r'; });
    return out;
}

// A number as a spreadsheet takes it: digits with one '.' or ',' and an optional sign.
bool numeric(const QString &text, QString &value)
{
    static const QRegularExpression number(QStringLiteral("^[-+]?\\d+([.,]\\d+)?$"));
    if (!number.match(text).hasMatch() || (text.size() > 1 && text.startsWith('0') && text.at(1).isDigit())) return false;
    value = QString(text).replace(',', '.');
    if (value.startsWith('+')) value.remove(0, 1);
    return true;
}

QByteArray sheetXml(const ExportTable &table)
{
    QHash<int, QVector<const ExportTable::Cell *>> rows;
    for (const auto &cell : table.cells) rows[cell.row].append(&cell);
    QString out = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">");
    if (table.rowCount > 0 && table.columnCount > 0)
        out += QStringLiteral("<dimension ref=\"A1:%1\"/>").arg(cellName(table.rowCount - 1, table.columnCount - 1));
    out += QStringLiteral("<sheetData>");
    for (int r = 0; r < table.rowCount; ++r) {
        if (!rows.contains(r)) continue;
        out += QStringLiteral("<row r=\"%1\">").arg(r + 1);
        for (const auto *cell : rows.value(r)) {
            if (cell->text.isEmpty()) continue;
            const QString ref = cellName(r, cell->column), style = cell->header ? QStringLiteral(" s=\"1\"") : QString();
            QString value;
            if (numeric(cell->text, value))
                out += QStringLiteral("<c r=\"%1\"%2><v>%3</v></c>").arg(ref, style, value);
            else
                out += QStringLiteral("<c r=\"%1\" t=\"inlineStr\"%2><is><t xml:space=\"preserve\">%3</t></is></c>")
                           .arg(ref, style, xml(cell->text));
        }
        out += QStringLiteral("</row>");
    }
    out += QStringLiteral("</sheetData>");
    QStringList merges;
    for (const auto &cell : table.cells)
        if (cell.rows > 1 || cell.columns > 1)
            merges.append(QStringLiteral("<mergeCell ref=\"%1:%2\"/>").arg(cellName(cell.row, cell.column),
                          cellName(cell.row + cell.rows - 1, cell.column + cell.columns - 1)));
    if (!merges.isEmpty())
        out += QStringLiteral("<mergeCells count=\"%1\">%2</mergeCells>").arg(merges.size()).arg(merges.join(QString()));
    out += QStringLiteral("</worksheet>");
    return out.toUtf8();
}

QByteArray xlsx(const QVector<ExportTable> &tables)
{
    detail::ZipWriter zip;
    QString types = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
        "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
        "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
        "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
        "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>");
    QString sheets, relations = QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
    for (int i = 0; i < tables.size(); ++i) {
        const int n = i + 1;
        types += QStringLiteral("<Override PartName=\"/xl/worksheets/sheet%1.xml\" "
            "ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>").arg(n);
        // "Page 3", or "Page 3 (2)" for the second table of a page: at most 31 characters
        const QString name = tables[i].index > 1 ? QStringLiteral("Page %1 (%2)").arg(tables[i].page).arg(tables[i].index)
                                                 : QStringLiteral("Page %1").arg(tables[i].page);
        sheets += QStringLiteral("<sheet name=\"%1\" sheetId=\"%2\" r:id=\"rId%2\"/>").arg(xml(name)).arg(n);
        relations += QStringLiteral("<Relationship Id=\"rId%1\" "
            "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" "
            "Target=\"worksheets/sheet%1.xml\"/>").arg(n);
        zip.add(QStringLiteral("xl/worksheets/sheet%1.xml").arg(n), sheetXml(tables[i]));
    }
    relations += QStringLiteral("<Relationship Id=\"rId%1\" "
        "Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
        "</Relationships>").arg(tables.size() + 1);
    types += QStringLiteral("</Types>");
    zip.add(QStringLiteral("[Content_Types].xml"), types.toUtf8());
    zip.add(QStringLiteral("_rels/.rels"), QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
        "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" "
        "Target=\"xl/workbook.xml\"/></Relationships>"));
    zip.add(QStringLiteral("xl/workbook.xml"), (QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
        "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\"><sheets>")
        + sheets + QStringLiteral("</sheets></workbook>")).toUtf8());
    zip.add(QStringLiteral("xl/_rels/workbook.xml.rels"), relations.toUtf8());
    // two cell styles: plain, and bold for header cells
    zip.add(QStringLiteral("xl/styles.xml"), QByteArray("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<fonts count=\"2\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font>"
        "<font><b/><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts>"
        "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill></fills>"
        "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
        "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
        "<cellXfs count=\"2\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\" xfId=\"0\"/>"
        "<xf numFmtId=\"0\" fontId=\"1\" fillId=\"0\" borderId=\"0\" xfId=\"0\" applyFont=\"1\"/></cellXfs>"
        "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>"
        "</styleSheet>"));
    return zip.finish();
}

QByteArray csv(const QVector<ExportTable> &tables)
{
    QString out(QChar(0xFEFF));	// a byte order mark: spreadsheets then read it as UTF-8
    for (int i = 0; i < tables.size(); ++i) {
        if (i > 0) out += QStringLiteral("\r\n");
        const auto &table = tables[i];
        QVector<QStringList> grid(table.rowCount, QStringList(table.columnCount));
        for (const auto &cell : table.cells) grid[cell.row][cell.column] = cell.text;
        for (const auto &row : grid) {
            QStringList fields;
            for (const auto &text : row) fields.append(csvField(text));
            out += fields.join(',') + QStringLiteral("\r\n");
        }
    }
    return out.toUtf8();
}

} // namespace

QVector<ExportTable> documentTables(const core::OcrDocument &document)
{
    QVector<ExportTable> tables;
    for (const auto &page : document.pages) {
        int index = 0;
        for (const auto &region : exportRegions(page)) {
            if (region.type != QStringLiteral("table")) continue;
            ExportTable table = layTable(exportRegionText(region, page), region.tableLayout);
            if (table.cells.isEmpty()) continue;
            table.page = page.number;
            table.index = ++index;
            tables.append(std::move(table));
        }
    }
    return tables;
}

ExportResult TableExporter::write(const core::OcrDocument &document, const QString &destination, Format format,
                                  const std::atomic_bool &cancelled)
{
    if (cancelled.load()) return {.status = ExportResult::Status::Cancelled};
    const auto tables = documentTables(document);
    if (tables.isEmpty())
        return failure(QStringLiteral("The recognized pages have no tables: mark a block as Table and recognize it."));
    const QByteArray data = format == Format::Xlsx ? xlsx(tables) : csv(tables);
    if (cancelled.load()) return {.status = ExportResult::Status::Cancelled};
    QSaveFile file(destination);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) return failure(file.errorString());
    if (!file.commit()) return failure(file.errorString());
    return {.status = ExportResult::Status::Success};
}

} // namespace yagf::processing
