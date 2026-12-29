#include <cmath>
#include "cuneiformengine.h"
#include "ocrservices.h"

#include <QCoreApplication>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace yagf::processing;

namespace {

// Cuneiform's TSV: Tesseract's columns; a word it did not rate has conf -1
const QByteArray tsv =
    "level\tpage_num\tblock_num\tpar_num\tline_num\tword_num\tleft\ttop\twidth\theight\tconf\ttext\n"
    "1\t1\t0\t0\t0\t0\t0\t0\t200\t100\t-1\t\n"
    "2\t1\t1\t0\t0\t0\t10\t20\t120\t12\t-1\t\n"
    "3\t1\t1\t1\t0\t0\t10\t20\t120\t12\t-1\t\n"
    "4\t1\t1\t1\t1\t0\t10\t20\t120\t12\t-1\t\n"
    "5\t1\t1\t1\t1\t1\t10\t20\t50\t12\t99\tПривіт\n"
    "5\t1\t1\t1\t1\t2\t70\t20\t60\t12\t-1\tсвіте\n";

// Cuneiform's cells of a table read with --table: a header over two
// columns, a cell over two rows (row 2 starts no cell: it goes), an empty
// cell, and text with an escaped tab and new line
const QByteArray cells =
    "page\ttable\trow\tcol\trows\tcols\tleft\ttop\twidth\theight\ttext\n"
    "1\t1\t0\t0\t1\t2\t5\t5\t90\t10\tЗерно\n"
    "1\t1\t1\t0\t3\t1\t5\t20\t40\t10\tПівнічне\\nполе\n"
    "1\t1\t1\t1\t1\t1\t-1\t-1\t-1\t-1\t\n"
    "1\t1\t3\t1\t1\t1\t50\t50\t40\t10\t4200\\t т\n";

OcrOptions options(const QString &language)
{
    OcrOptions result;
    result.language = language;
    result.pageNumber = 1;
    return result;
}

void writeExecutable(const QString &path, const QByteArray &body)
{
    QFile script(path);
    assert(script.open(QIODevice::WriteOnly));
    assert(script.write(body) == body.size());
    script.close();
    assert(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
}

// With a real cuneiform (YAGF_TEST_CUNEIFORM=its directory): it reads a
// rendered line back.
void realCuneiform(const QByteArray &directory)
{
    qputenv("PATH", directory + ':' + qgetenv("PATH"));
    QImage image(1400, 200, QImage::Format_RGB32);
    image.fill(Qt::white);
    image.setDotsPerMeterX(11811);
    image.setDotsPerMeterY(11811);
    {
        QPainter painter(&image);
        QFont font(QStringLiteral("DejaVu Serif"));
        font.setPixelSize(60);
        painter.setFont(font);
        painter.setPen(Qt::black);
        painter.drawText(QRect(40, 40, 1340, 120), Qt::AlignVCenter, QStringLiteral("Hello brave new world"));
    }
    CuneiformEngine engine;
    std::stop_source stop;
    auto page = engine.recognize(image, options(QStringLiteral("en")), stop.get_token());
    if (!page) qFatal("cuneiform: %s", qPrintable(page.error().message));
    QStringList words;
    for (const auto &word : page->words) words.append(word.text);
    qInfo("cuneiform read: %s", qPrintable(words.join(' ')));
    assert(words.join(' ') == QStringLiteral("Hello brave new world"));
    assert(page->engineId == QStringLiteral("cuneiform"));
    for (const auto &word : page->words)
        assert(image.rect().contains(word.bounds) && word.bounds.height() > 20);

    // -l auto, when this cuneiform finds the language: a Russian text
    if (CuneiformEngine::findsLanguage()) {
        QImage russian(1600, 700, QImage::Format_RGB32);
        russian.fill(Qt::white);
        russian.setDotsPerMeterX(11811);
        russian.setDotsPerMeterY(11811);
        {
            QPainter painter(&russian);
            QFont serif(QStringLiteral("DejaVu Serif"));
            serif.setPixelSize(44);
            painter.setFont(serif);
            painter.setPen(Qt::black);
            painter.drawText(QRect(40, 30, 1520, 640), Qt::AlignLeft | Qt::TextWordWrap,
                QStringLiteral("Здание предназначается для картинной галереи, библиотеки и театра, "
                               "о чём свидетельствуют сметы и щиты по строительству, а также "
                               "своеобразная внутренняя планировка помещений. После смерти "
                               "владельца усадьба перешла к его сыну, который продал её казне."));
        }
        auto found = engine.recognize(russian, options(QStringLiteral("auto")), stop.get_token());
        if (!found) qFatal("cuneiform -l auto: %s", qPrintable(found.error().message));
        qInfo("cuneiform -l auto found: %s", qPrintable(found->language));
        assert(found->language == QStringLiteral("rus") && found->words.size() > 20);
    }

    // A ruled table of three rows and three columns, read as a table block
    assert(CuneiformEngine::readsTables());
    QImage grid(1500, 600, QImage::Format_RGB32);
    grid.fill(Qt::white);
    grid.setDotsPerMeterX(11811);
    grid.setDotsPerMeterY(11811);
    const QStringList texts{"Season", "Flour", "Price", "Spring", "1250", "12.50", "Winter", "420", "14.20"};
    {
        QPainter painter(&grid);
        painter.setPen(QPen(Qt::black, 4));
        for (int i = 0; i <= 3; ++i) {
            painter.drawLine(50, 50 + i * 160, 1450, 50 + i * 160);
            painter.drawLine(50 + i * 466, 50, 50 + i * 466, 530);
        }
        QFont font(QStringLiteral("DejaVu Serif"));
        font.setPixelSize(56);
        painter.setFont(font);
        for (int i = 0; i < 9; ++i)
            painter.drawText(QRect(80 + (i % 3) * 466, 60 + (i / 3) * 160, 420, 140), Qt::AlignVCenter, texts[i]);
    }
    auto table = engine.recognizeTable(grid, options(QStringLiteral("en")), stop.get_token());
    if (!table) qFatal("cuneiform table: %s", qPrintable(table.error().message));
    qInfo("cuneiform table: %s", qPrintable(QString(table->text).replace('\t', " | ").replace('\n', " / ")));
    assert(table->rows == 3 && table->columns == 3 && table->layout.size() == 3);
    const auto rows = table->text.split('\n');
    assert(rows.size() == 3 && rows[0].split('\t') == QStringList({"Season", "Flour", "Price"}));
    assert(rows[2].split('\t').first() == QStringLiteral("Winter"));
}

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (const auto real = qgetenv("YAGF_TEST_CUNEIFORM"); !real.isEmpty()) {
        realCuneiform(real);
        return 0;
    }

    QTemporaryDir directory;
    assert(directory.isValid());
    const QString fixturePath = directory.filePath(QStringLiteral("result.tsv"));
    QFile fixture(fixturePath);
    assert(fixture.open(QIODevice::WriteOnly) && fixture.write(tsv) == tsv.size());
    fixture.close();
    // A stand-in cuneiform: lists four languages; straightens and turns
    // pages (its usage says so), which YAGF turns off; recognizes by copying
    // the fixture to -o after checking the arguments and that the image exists
    writeExecutable(directory.filePath(QStringLiteral("cuneiform")),
        "#!/bin/sh\n"
        "if [ $# = 0 ]; then echo 'Usage: cuneiform [-l language -f format --deskew auto|off --orientation auto|off] imagefile'; exit 0; fi\n"
        "if [ \"$1\" = -l ] && [ $# = 1 ]; then echo 'Supported languages: eng ger rus ukr ruseng.'; exit 1; fi\n"
        "if [ \"$1\" = -f ] && [ $# = 1 ]; then printf 'Supported formats:\\n    tsv    words\\n    cells  table cells\\n'; exit 1; fi\n"
        "if [ \"$4\" = cells ]; then [ \"$2\" = \"$TEST_LANGUAGE\" ] && [ \"$7\" = --table ] && [ \"$8\" = --deskew ] && [ -s \"${12}\" ] || exit 5;"
        " cp \"$TEST_CELLS_FILE\" \"$6\"; exit 0; fi\n"
        "[ \"$1\" = -l ] && [ \"$2\" = \"$TEST_LANGUAGE\" ] && [ \"$3\" = -f ] && [ \"$4\" = tsv ] && [ \"$5\" = -o ] || exit 2\n"
        "[ \"$7\" = --deskew ] && [ \"$8\" = off ] && [ \"$9\" = --orientation ] && [ \"${10}\" = off ] || exit 4\n"
        "[ -s \"${11}\" ] || exit 3\n"
        "[ \"$TEST_FAIL\" = 1 ] && { echo 'Cannot open image' >&2; exit 1; }\n"
        "cp \"$TEST_TSV_FILE\" \"$6\"\n");
    qputenv("PATH", QFile::encodeName(directory.path()) + ':' + qgetenv("PATH"));
    qputenv("TEST_TSV_FILE", QFile::encodeName(fixturePath));
    const QString cellsPath = directory.filePath(QStringLiteral("result.cells"));
    QFile cellsFixture(cellsPath);
    assert(cellsFixture.open(QIODevice::WriteOnly) && cellsFixture.write(cells) == cells.size());
    cellsFixture.close();
    qputenv("TEST_CELLS_FILE", QFile::encodeName(cellsPath));

    const auto languages = installedCuneiformLanguages();
    assert(languages && *languages == QStringList({"eng", "ger", "rus", "ukr", "ruseng"}));
    assert(cuneiformLanguageName(QStringLiteral("ukr")) == QStringLiteral("Ukrainian"));
    assert(installedCuneiformCombinations().isEmpty());	// an older cuneiform lists none

    // The service registry makes the engine and keeps it in the settings
    OcrService service;
    service.provider = QStringLiteral("cuneiform");
    service.label = ocrProviderLabel(service.provider);
    service.language = QStringLiteral("ukr");
    assert(localOcrProvider(service.provider) && service.key() == QStringLiteral("local-cuneiform"));
    assert(service.supportsText());
    auto made = makeOcrServiceEngine(service);
    assert(made && (*made)->id() == QStringLiteral("cuneiform"));
    const auto saved = readOcrServices(ocrServicesJson({service}));
    assert(saved.size() == 1 && saved[0].provider == QStringLiteral("cuneiform") && saved[0].ready);
    assert(saved[0].language == QStringLiteral("ukr") && saved[0].url.isEmpty());

    // Language settings from YAGF and Tesseract to Cuneiform's codes
    assert(CuneiformEngine::modelLanguage(QStringLiteral("auto")) == QStringLiteral("eng"));
    assert(CuneiformEngine::modelLanguage({}) == QStringLiteral("eng"));
    assert(CuneiformEngine::modelLanguage(QStringLiteral("uk")) == QStringLiteral("ukr"));
    assert(CuneiformEngine::modelLanguage(QStringLiteral("deu")) == QStringLiteral("ger"));
    assert(CuneiformEngine::modelLanguage(QStringLiteral("rus+eng")) == QStringLiteral("ruseng"));
    assert(CuneiformEngine::modelLanguage(QStringLiteral("eng+rus")) == QStringLiteral("ruseng"));
    assert(CuneiformEngine::modelLanguage(QStringLiteral("jpn+ukr")) == QStringLiteral("ukr"));
    // French is a Cuneiform language, but not of this installation
    assert(CuneiformEngine::modelLanguage(QStringLiteral("fra")) == QStringLiteral("eng"));
    // this one reads one language a page
    assert(!CuneiformEngine::readsSeveralLanguages());
    assert(CuneiformEngine::modelLanguage(QStringLiteral("ukr+eng")) == QStringLiteral("ukr"));
    assert(CuneiformEngine::modelLanguage(QStringLiteral("ukr+rus+eng")) == QStringLiteral("ruseng"));

    // The TSV parser keeps the unrated word, at confidence -1
    auto parsed = CuneiformEngine::parseTsv(tsv, QSize(200, 100), options(QStringLiteral("ukr")));
    assert(parsed && parsed->words.size() == 2);
    assert(parsed->engineId == QStringLiteral("cuneiform"));
    assert(parsed->words[0].text == QStringLiteral("Привіт") && parsed->words[0].bounds == QRect(10, 20, 50, 12));
    assert(parsed->words[1].confidence < 0);
    // --char-confs: each letter's confidence, in a 13th field kept out of the text
    const QByteArray rated = "level\tpage_num\tblock_num\tpar_num\tline_num\tword_num\tleft\ttop\twidth\theight\tconf\ttext\tchar_confs\n"
        "5\t1\t1\t1\t1\t1\t10\t20\t50\t12\t31\tПривіт\t95,90,31,99,99,99\n"
        "5\t1\t1\t1\t1\t2\t70\t20\t40\t12\t-1\tсвіте\t\n";
    parsed = CuneiformEngine::parseTsv(rated, QSize(200, 100), options(QStringLiteral("ukr")));
    assert(parsed && parsed->words.size() == 2 && parsed->words[0].text == QStringLiteral("Привіт"));
    assert(parsed->words[0].characterConfidence == (QVector<qint8>{95, 90, 31, 99, 99, 99}));
    assert(parsed->words[0].uncertainCharacters(70) == (QVector<QPair<int, int>>{{2, 31}}));
    assert(parsed->words[1].text == QStringLiteral("світе") && parsed->words[1].characterConfidence.isEmpty());
    auto edited = parsed->words[0];
    edited.text = QStringLiteral("Привітт");	// corrected: the letters no longer say
    assert(edited.uncertainCharacters(70).isEmpty());
    assert(!CuneiformEngine::parseTsv({}, QSize(200, 100), options(QStringLiteral("eng"))));
    const auto old = CuneiformEngine::parseTsv("Привіт світе\n", QSize(200, 100), options(QStringLiteral("eng")));
    assert(!old && old.error().message.contains(QStringLiteral("tsv format")));

    // Table cells to YAGF's table: a line a row, tabs between its cells,
    // the spans in the layout; the row no cell starts in is left out
    auto parsedTable = CuneiformEngine::parseCells(cells);
    assert(parsedTable && parsedTable->rows == 3 && parsedTable->columns == 2);
    assert(parsedTable->text == QStringLiteral("Зерно\nПівнічне поле\t\n4200 т"));
    assert(yagf::core::OcrRegion::validTableLayout(parsedTable->layout));
    const auto layout = parsedTable->layout;
    assert(layout.size() == 3 && layout[0].toArray()[0].toObject()["colspan"].toInt() == 2);
    assert(layout[1].toArray().size() == 2 && layout[1].toArray()[0].toObject()["rowspan"].toInt() == 2);
    assert(layout[2].toArray()[0].toObject()["rowspan"].toInt() == 1);
    assert(!CuneiformEngine::parseCells("level\tpage_num\n"));
    assert(!CuneiformEngine::parseCells("page\ttable\trow\tcol\trows\tcols\tleft\ttop\twidth\theight\ttext\n"));
    assert(!CuneiformEngine::parseCells("page\ttable\trow\tcol\trows\tcols\tleft\ttop\twidth\theight\ttext\n1\t1\t0\t0\t0\t1\t0\t0\t1\t1\tx\n"));
    assert(CuneiformEngine::readsTables());

    // A run through the subprocess
    QImage image(200, 100, QImage::Format_ARGB32);
    image.fill(Qt::white);
    CuneiformEngine engine;
    assert(engine.id() == QStringLiteral("cuneiform") && engine.capabilities().supportsConfidence);
    std::stop_source stop;
    qputenv("TEST_LANGUAGE", "ukr");
    auto page = engine.recognize(image, options(QStringLiteral("uk")), stop.get_token());
    assert(page && page->words.size() == 2 && page->words[1].text == QStringLiteral("світе"));
    assert(engine.lastStructuredOutput()[QStringLiteral("language")].toString() == QStringLiteral("ukr"));
    assert(engine.lastStructuredOutput()[QStringLiteral("format")].toString() == QStringLiteral("tesseract-tsv"));
    // a table block: cuneiform --table -f cells
    auto read = engine.recognizeTable(image, options(QStringLiteral("uk")), stop.get_token());
    assert(read && read->rows == 3 && read->text.startsWith(QStringLiteral("Зерно\n")));
    assert(engine.lastStructuredOutput()[QStringLiteral("format")].toString() == QStringLiteral("cuneiform-cells"));
    // a wrong language reaches the stand-in as a failure
    qputenv("TEST_LANGUAGE", "eng");
    assert(!engine.recognize(image, options(QStringLiteral("uk")), stop.get_token()));
    // cuneiform's own error is reported
    qputenv("TEST_LANGUAGE", "rus");
    qputenv("TEST_FAIL", "1");
    auto failed = engine.recognize(image, options(QStringLiteral("rus")), stop.get_token());
    assert(!failed && failed.error().message.contains(QStringLiteral("Cannot open image")));
    qunsetenv("TEST_FAIL");
    // cancelled before the start
    stop.request_stop();
    auto cancelled = engine.recognize(image, options(QStringLiteral("rus")), stop.get_token());
    assert(!cancelled && cancelled.error().cancelled);
    // A cuneiform that finds the language: -l lists auto, and with -l auto
    // it says what it found
    assert(!CuneiformEngine::findsLanguage());
    QTemporaryDir finder;
    assert(finder.isValid());
    writeExecutable(finder.filePath(QStringLiteral("cuneiform")),
        "#!/bin/sh\n"
        "if [ \"$1\" = -l ] && [ $# = 1 ]; then printf 'Supported languages: eng ger rus ukr ruseng.\\n  auto   found by reading\\n'; exit 1; fi\n"
        "[ \"$1\" = -l ] && [ \"$2\" = auto ] && [ \"$3\" = -f ] && [ \"$4\" = tsv ] && [ \"$5\" = -o ] || exit 2\n"
        "echo 'Cuneiform for Linux 1.2.0'; echo 'Language rus (Russian, found by reading; -l gives it).'\n"
        "cp \"$TEST_TSV_FILE\" \"$6\"\n");
    const auto plainPath = qgetenv("PATH");
    qputenv("PATH", QFile::encodeName(finder.path()) + ':' + plainPath);
    assert(CuneiformEngine::findsLanguage());
    assert(CuneiformEngine::modelLanguage(QStringLiteral("auto")) == QStringLiteral("auto"));
    qputenv("PATH", plainPath);
    // A cuneiform that reads several languages: -l lists A+B
    QTemporaryDir several;
    assert(several.isValid());
    writeExecutable(several.filePath(QStringLiteral("cuneiform")),
        "#!/bin/sh\n"
        "if [ \"$1\" = -l ] && [ $# = 1 ]; then printf 'Supported languages: eng ger rus ukr ruseng.\\nCombined languages: ukr+eng ukr+rus (any languages join with +).\\n  auto   found by reading\\n  A+B    a page in several languages\\n'; exit 1; fi\n"
        "exit 2\n");
    qputenv("PATH", QFile::encodeName(several.path()) + ':' + plainPath);
    assert(CuneiformEngine::readsSeveralLanguages());
    assert(installedCuneiformCombinations() == QStringList({"ukr+eng", "ukr+rus"}));
    assert(cuneiformLanguageName(QStringLiteral("ukr+eng")) == QStringLiteral("Ukrainian + English"));
    assert(cuneiformChosenLanguages(QStringLiteral("uk+en")) == QStringList({"ukr", "eng"}));
    assert(cuneiformChosenLanguages(QStringLiteral("rus+eng")) == QStringList({"rus", "eng"}));
    assert(cuneiformChosenLanguages(QStringLiteral("ruseng")) == QStringList({"ruseng"}));
    assert(CuneiformEngine::modelLanguage(QStringLiteral("uk+en")) == QStringLiteral("ukr+eng"));
    assert(CuneiformEngine::modelLanguage(QStringLiteral("rus+eng")) == QStringLiteral("ruseng"));
    assert(CuneiformEngine::modelLanguage(QStringLiteral("ukr+jpn+rus")) == QStringLiteral("ukr+rus"));
    qputenv("PATH", QFile::encodeName(finder.path()) + ':' + plainPath);
    assert(CuneiformEngine::modelLanguage({}) == QStringLiteral("eng"));
    assert(cuneiformLanguageName(QStringLiteral("auto")) == QStringLiteral("Automatic"));
    {
        std::stop_source again;
        auto found = engine.recognize(image, options(QStringLiteral("auto")), again.get_token());
        assert(found && found->words.size() == 2 && found->language == QStringLiteral("rus"));
        assert(engine.lastStructuredOutput()[QStringLiteral("language")].toString() == QStringLiteral("rus"));
        assert(engine.lastStructuredOutput()[QStringLiteral("language_found")].toBool());
    }
    qputenv("PATH", plainPath);
    // A cuneiform that prepares pages: the turn and skew it finds, and the
    // page black and white as it is
    {
        QTemporaryDir preparer;
        assert(preparer.isValid());
        QImage bw(image.size(), QImage::Format_Mono);
        bw.fill(1);
        const QString bwPath = preparer.filePath(QStringLiteral("bw.png"));
        assert(bw.save(bwPath, "PNG"));
        writeExecutable(preparer.filePath(QStringLiteral("cuneiform")),
            "#!/bin/sh\n"
            "[ $# = 0 ] && { echo '  --save-pages PREFIX'; echo '  --prepare-only'; exit 1; }\n"
            "prefix=; on=; only=\n"
            "while [ $# -gt 0 ]; do\n"
            "  case \"$1\" in --save-pages) prefix=$2; shift;; --deskew) [ \"$2\" = on ] && on=1; shift;; --prepare-only) only=1;; esac\n"
            "  shift\n"
            "done\n"
            "[ -n \"$only\" ] && [ -n \"$prefix\" ] || exit 2\n"
            "cp \"$TEST_BW_FILE\" \"$prefix-001.png\"\n"
            "[ -n \"$on\" ] && echo 'skew of 3.04 degrees straightened, turned 90 degrees'\n"
            "echo \"Saved $prefix-001.png\"\n");
        qputenv("TEST_BW_FILE", QFile::encodeName(bwPath));
        qputenv("PATH", QFile::encodeName(preparer.path()) + ':' + plainPath);
        assert(CuneiformEngine::preparesPages());
        std::stop_source preparing;
        auto prepared = CuneiformEngine::preparePage(image, QStringLiteral("eng"), preparing.get_token());
        assert(prepared);
        assert(prepared->settings.quarterTurns == 1);
        assert(std::abs(prepared->settings.deskewDegrees + 3.0) < 1e-9);
        assert(!prepared->settings.restoredPng.isEmpty());
        assert(prepared->settings.restorationGeometry.sourceSize == QSizeF(image.size()));
        assert(prepared->note.contains(QStringLiteral("90")) && prepared->note.contains(QStringLiteral("3.0")));
        qputenv("PATH", plainPath);
    }
    // without cuneiform
    qputenv("PATH", "/nonexistent");
    std::stop_source fresh;
    auto missing = engine.recognize(image, options(QStringLiteral("rus")), fresh.get_token());
    assert(!missing && missing.error().message.contains(QStringLiteral("not installed")));
    return 0;
}
