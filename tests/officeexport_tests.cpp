// Tables to CSV and XLSX, the document to FictionBook 2; and the ZIP
// writer under XLSX, read back with unzip when it is installed.
#include "fb2exporter.h"
#include "tableexporter.h"
#include "detail/zipwriter.h"

#include <QCoreApplication>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <cstdio>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace yagf;

namespace {
QByteArray read(const QString &path)
{
    QFile file(path);
    assert(file.open(QIODevice::ReadOnly));
    return file.readAll();
}
QByteArray unzipped(const QString &archive, const QString &member)
{
    QProcess unzip;
    unzip.start("unzip", {"-p", archive, member});
    assert(unzip.waitForFinished() && unzip.exitCode() == 0);
    return unzip.readAllStandardOutput();
}
bool wellFormed(const QByteArray &data)
{
    QXmlStreamReader reader(data);
    while (!reader.atEnd()) reader.readNext();
    return !reader.hasError();
}
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir directory;
    assert(directory.isValid());
    assert(processing::detail::crc32("123456789") == 0xCBF43926u);	// the check value of CRC-32

    core::OcrDocument book;
    book.sourcePath = directory.filePath("scan.png");
    book.language = "ukr";
    QImage image(300, 300, QImage::Format_RGB32);
    image.fill(Qt::white);
    image.setPixelColor(25, 205, Qt::blue);
    assert(image.save(book.sourcePath));
    core::OcrPage page;
    page.number = 1;
    page.width = page.sourceWidth = 300;
    page.height = page.sourceHeight = 300;
    const QStringList text{"Зміст", "Перший рядок пере-\nнесено, далі текст.", "Сезон\tБорошно\tЦіна\nВесна\t1250\t12,50\nЛіто\t007\t\"дешево\", дуже",
                           "[Picture]", "Друга таблиця\nx\ty", "4820024700016\nhttps://example.org/a&b"};
    for (int i = 0; i < text.size(); ++i) {
        const QRect bounds = i == 3 ? QRect(20, 200, 60, 40) : QRect(10, 5 + i * 35, 250, 30);
        page.words.append({1, i + 1, 1, 1, bounds, text[i], text[i], 90});
        page.words.last().layoutBlock = true;
    }
    page.rebuildHierarchy();
    const QStringList types{"heading", "text", "table", "picture", "table", "barcode"};
    for (int i = 0; i < types.size(); ++i) page.regions[i].type = types[i];
    // a header row, then "Весна" over two rows
    page.regions[2].tableLayout = {QJsonArray{QJsonObject{{"header", true}, {"rowspan", 1}, {"colspan", 1}},
                                              QJsonObject{{"header", true}, {"rowspan", 1}, {"colspan", 1}},
                                              QJsonObject{{"header", true}, {"rowspan", 1}, {"colspan", 1}}},
                                   QJsonArray{QJsonObject{{"header", false}, {"rowspan", 2}, {"colspan", 1}},
                                              QJsonObject{}, QJsonObject{}},
                                   QJsonArray{QJsonObject{}, QJsonObject{}, QJsonObject{}}};
    page.regions[4].tableLayout = {QJsonArray{QJsonObject{{"header", false}, {"rowspan", 1}, {"colspan", 2}}},
                                   QJsonArray{QJsonObject{}, QJsonObject{}}};
    book.replacePage(page);

    // the tables on their grids
    const auto tables = processing::documentTables(book);
    assert(tables.size() == 2 && tables[0].page == 1 && tables[0].index == 1 && tables[1].index == 2);
    assert(tables[0].rowCount == 3 && tables[0].columnCount == 4);	// "Літо" moved right of "Весна"
    assert(tables[0].cells[3].text == "Весна" && tables[0].cells[3].rows == 2);
    assert(tables[0].cells[6].text == "Літо" && tables[0].cells[6].row == 2 && tables[0].cells[6].column == 1);
    assert(tables[1].columnCount == 2 && tables[1].cells[0].columns == 2);

    std::atomic_bool cancelled = false;
    const QString csvPath = directory.filePath("tables.csv");
    auto result = processing::TableExporter::write(book, csvPath, processing::TableExporter::Format::Csv, cancelled);
    assert(result.status == processing::ExportResult::Status::Success);
    const QString csv = QString::fromUtf8(read(csvPath));
    assert(read(csvPath).startsWith("\xEF\xBB\xBF"));	// a byte order mark
    assert(csv.contains("Сезон,Борошно,Ціна,\r\n") && csv.contains("Весна,1250,\"12,50\",\r\n"));
    assert(csv.contains(",Літо,007,\"\"\"дешево\"\", дуже\"\r\n") && csv.contains("\r\n\r\nДруга таблиця,\r\nx,y\r\n"));

    const QString xlsxPath = directory.filePath("tables.xlsx");
    result = processing::TableExporter::write(book, xlsxPath, processing::TableExporter::Format::Xlsx, cancelled);
    assert(result.status == processing::ExportResult::Status::Success && read(xlsxPath).startsWith("PK\003\004"));
    if (!QStandardPaths::findExecutable("unzip").isEmpty()) {
        QProcess test;
        test.start("unzip", {"-tq", xlsxPath});
        assert(test.waitForFinished() && test.exitCode() == 0);
        const QByteArray workbook = unzipped(xlsxPath, "xl/workbook.xml"), sheet = unzipped(xlsxPath, "xl/worksheets/sheet1.xml");
        assert(wellFormed(workbook) && wellFormed(sheet) && wellFormed(unzipped(xlsxPath, "\\[Content_Types\\].xml")));
        assert(workbook.contains("name=\"Page 1\"") && workbook.contains("name=\"Page 1 (2)\""));
        assert(sheet.contains("<c r=\"B2\"><v>1250</v></c>") && sheet.contains("<c r=\"C2\"><v>12.50</v></c>"));
        assert(sheet.contains("<mergeCell ref=\"A2:A3\"/>") && sheet.contains("s=\"1\"><is><t xml:space=\"preserve\">Сезон"));
        assert(sheet.contains(QString("<t xml:space=\"preserve\">007</t>").toUtf8()));	// a leading zero stays text
        assert(unzipped(xlsxPath, "xl/worksheets/sheet2.xml").contains("<mergeCell ref=\"A1:B1\"/>"));
    }
    // no tables: said so, the file not made
    core::OcrDocument plain = book;
    plain.page(1)->regions[2].type = plain.page(1)->regions[4].type = "text";
    result = processing::TableExporter::write(plain, directory.filePath("none.csv"), processing::TableExporter::Format::Csv, cancelled);
    assert(result.status == processing::ExportResult::Status::Error && !QFile::exists(directory.filePath("none.csv")));

    // FictionBook
    assert(processing::Fb2Exporter::reflow("Перший рядок пере-\nнесено, далі") == "Перший рядок перенесено, далі");
    assert(processing::Fb2Exporter::reflow("число 5-\nГрупа") == "число 5- Група");
    const QString fb2Path = directory.filePath("book.fb2");
    result = processing::Fb2Exporter::write(book, fb2Path, cancelled);
    if (result.status != processing::ExportResult::Status::Success) qFatal("%s", qPrintable(result.error));
    const QByteArray fb2 = read(fb2Path);
    assert(wellFormed(fb2));
    const QString book2 = QString::fromUtf8(fb2);
    assert(book2.contains("<lang>uk</lang>") && book2.contains("<book-title>scan</book-title>"));
    assert(book2.contains("<subtitle>Зміст</subtitle>") && book2.contains("<p>Перший рядок перенесено, далі текст.</p>"));
    assert(book2.contains("<th>Сезон</th>") && book2.contains("<td rowspan=\"2\">Весна</td>") && book2.contains("<td colspan=\"2\">Друга таблиця</td>"));
    assert(book2.contains("<p><code>4820024700016</code></p><p><code>https://example.org/a&amp;b</code></p>"));
    assert(book2.contains("<image l:href=\"#figure1.png\"/>") && book2.contains("<binary id=\"figure1.png\" content-type=\"image/png\">"));
    const int start = book2.indexOf("content-type=\"image/png\">") + 25;
    const QImage figure = QImage::fromData(QByteArray::fromBase64(book2.mid(start, book2.indexOf("</binary>") - start).toLatin1()), "PNG");
    assert(figure.size() == QSize(60, 40) && figure.pixelColor(5, 5) == Qt::blue);
    std::puts("officeexport tests passed");
    return 0;
}
