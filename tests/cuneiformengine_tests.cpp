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
        "[ \"$1\" = -l ] && [ \"$2\" = \"$TEST_LANGUAGE\" ] && [ \"$3\" = -f ] && [ \"$4\" = tsv ] && [ \"$5\" = -o ] || exit 2\n"
        "[ \"$7\" = --deskew ] && [ \"$8\" = off ] && [ \"$9\" = --orientation ] && [ \"${10}\" = off ] || exit 4\n"
        "[ -s \"${11}\" ] || exit 3\n"
        "[ \"$TEST_FAIL\" = 1 ] && { echo 'Cannot open image' >&2; exit 1; }\n"
        "cp \"$TEST_TSV_FILE\" \"$6\"\n");
    qputenv("PATH", QFile::encodeName(directory.path()) + ':' + qgetenv("PATH"));
    qputenv("TEST_TSV_FILE", QFile::encodeName(fixturePath));

    const auto languages = installedCuneiformLanguages();
    assert(languages && *languages == QStringList({"eng", "ger", "rus", "ukr", "ruseng"}));
    assert(cuneiformLanguageName(QStringLiteral("ukr")) == QStringLiteral("Ukrainian"));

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

    // The TSV parser keeps the unrated word, at confidence -1
    auto parsed = CuneiformEngine::parseTsv(tsv, QSize(200, 100), options(QStringLiteral("ukr")));
    assert(parsed && parsed->words.size() == 2);
    assert(parsed->engineId == QStringLiteral("cuneiform"));
    assert(parsed->words[0].text == QStringLiteral("Привіт") && parsed->words[0].bounds == QRect(10, 20, 50, 12));
    assert(parsed->words[1].confidence < 0);
    assert(!CuneiformEngine::parseTsv({}, QSize(200, 100), options(QStringLiteral("eng"))));
    const auto old = CuneiformEngine::parseTsv("Привіт світе\n", QSize(200, 100), options(QStringLiteral("eng")));
    assert(!old && old.error().message.contains(QStringLiteral("tsv format")));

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
    // without cuneiform
    qputenv("PATH", "/nonexistent");
    std::stop_source fresh;
    auto missing = engine.recognize(image, options(QStringLiteral("rus")), fresh.get_token());
    assert(!missing && missing.error().message.contains(QStringLiteral("not installed")));
    return 0;
}
