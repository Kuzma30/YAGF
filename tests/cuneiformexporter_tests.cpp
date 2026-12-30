#include "cuneiformengine.h"
#include "cuneiformexporter.h"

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

using namespace yagf;
using processing::CuneiformExporter;
using Status = processing::ExportResult::Status;

namespace {

QString page(const QTemporaryDir &dir, const QString &name, const QString &text)
{
    QImage image(1400, 200, QImage::Format_RGB32);
    image.fill(Qt::white);
    image.setDotsPerMeterX(11811);
    image.setDotsPerMeterY(11811);
    QPainter painter(&image);
    QFont font(QStringLiteral("DejaVu Serif"));
    font.setPixelSize(60);
    painter.setFont(font);
    painter.setPen(Qt::black);
    painter.drawText(QRect(40, 40, 1340, 120), Qt::AlignVCenter, text);
    painter.end();
    const QString path = dir.filePath(name);
    assert(image.save(path, "PNG"));
    return path;
}

void writeExecutable(const QString &path, const QByteArray &body)
{
    QFile script(path);
    assert(script.open(QIODevice::WriteOnly) && script.write(body) == body.size());
    script.close();
    assert(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
}

QByteArray read(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

core::OcrDocument twoPages(const QTemporaryDir &dir)
{
    core::OcrDocument document;
    document.sourcePath = page(dir, QStringLiteral("one.png"), QStringLiteral("Hello brave new world"));
    document.pageSources = {{document.sourcePath, 1},
                            {page(dir, QStringLiteral("two.png"), QStringLiteral("Second page here")), 1}};
    document.totalPages = 2;
    document.language = QStringLiteral("eng");
    return document;
}

// With a real cuneiform (YAGF_TEST_CUNEIFORM=its directory)
void realCuneiform(const QByteArray &directory)
{
    qputenv("PATH", directory + ':' + qgetenv("PATH"));
    QTemporaryDir dir;
    const auto document = twoPages(dir);
    std::atomic_bool stop = false;
    for (auto format : {CuneiformExporter::Format::Pdf, CuneiformExporter::Format::Docx, CuneiformExporter::Format::Latex}) {
        assert(!CuneiformExporter::unavailable(format));
        const QString out = dir.filePath(QStringLiteral("book.") + CuneiformExporter::suffix(format));
        qsizetype last = 0, total = 0;
        auto result = CuneiformExporter::write(document, out, format, stop,
                                               [&](qsizetype done, qsizetype all) { last = done; total = all; });
        if (result.status != Status::Success) qFatal("cuneiform export: %s", qPrintable(result.error));
        assert(last == total && total == 4);
        const QByteArray data = read(out);
        if (format == CuneiformExporter::Format::Pdf) assert(data.startsWith("%PDF-"));
        if (format == CuneiformExporter::Format::Docx) assert(data.startsWith("PK"));
        if (format == CuneiformExporter::Format::Latex) {
            assert(data.contains("Hello brave new world") && data.contains("Second page here"));
            assert(data.contains("\\begin{document}"));
        }
        qInfo("%s: %lld bytes", qPrintable(out), static_cast<long long>(data.size()));
    }
    // one page only
    const QString single = dir.filePath(QStringLiteral("second.tex"));
    auto result = CuneiformExporter::write(document, single, CuneiformExporter::Format::Latex, stop, {}, 2);
    assert(result.status == Status::Success);
    assert(read(single).contains("Second page here") && !read(single).contains("Hello"));
}

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (const auto real = qgetenv("YAGF_TEST_CUNEIFORM"); !real.isEmpty()) {
        realCuneiform(real);
        return 0;
    }
    QTemporaryDir dir;
    assert(dir.isValid());
    // A stand-in cuneiform: -f lists formats ($TEST_FORMATS); a run checks
    // its arguments and its BMP inputs, reports pages and writes the result
    writeExecutable(dir.filePath(QStringLiteral("cuneiform")),
        "#!/bin/sh\n"
        "if [ $# = 0 ]; then [ \"$TEST_TURNS\" = 1 ] && echo 'Usage: cuneiform [--deskew auto|off --orientation auto|off] imagefile'; exit 0; fi\n"
        "if [ \"$1\" = -f ] && [ $# = 1 ]; then echo 'Cuneiform for Linux 1.2.0'; echo 'Supported formats:';"
        " for f in $TEST_FORMATS; do echo \"    $f         a format\"; done; exit 1; fi\n"
        "[ \"$1\" = -l ] && [ \"$2\" = \"$TEST_LANGUAGE\" ] && [ \"$3\" = -f ] && [ \"$5\" = -o ] || exit 2\n"
        "format=$4; out=$6; shift 6\n"
        "if [ \"$TEST_TURNS\" = 1 ]; then [ \"$1 $2 $3 $4\" = '--deskew off --orientation off' ] || exit 5; shift 4; fi\n"
        "[ $# = \"$TEST_PAGES\" ] || exit 3\n"
        "for i in \"$@\"; do [ \"$(head -c 2 \"$i\")\" = BM ] || exit 4; echo \"$(basename \"$i\"): Page 1 of 1\"; done\n"
        "[ \"$TEST_FAIL\" = 1 ] && { echo 'Cannot recognize' >&2; exit 1; }\n"
        "echo \"FAKE $format $*\" > \"$out\"\n");
    qputenv("PATH", QFile::encodeName(dir.path()) + ':' + qgetenv("PATH"));
    qputenv("TEST_FORMATS", "text pdf latex");
    qputenv("TEST_LANGUAGE", "eng");
    qputenv("TEST_PAGES", "2");

    assert(!CuneiformExporter::unavailable(CuneiformExporter::Format::Pdf));
    const auto docx = CuneiformExporter::unavailable(CuneiformExporter::Format::Docx);
    assert(docx && docx->contains(QStringLiteral("cannot write docx")));
    assert(CuneiformExporter::suffix(CuneiformExporter::Format::Latex) == QStringLiteral("tex"));

    auto document = twoPages(dir);
    std::atomic_bool stop = false;
    QVector<qsizetype> steps;
    const QString pdf = dir.filePath(QStringLiteral("out.pdf"));
    auto result = CuneiformExporter::write(document, pdf, CuneiformExporter::Format::Pdf, stop,
                                           [&](qsizetype done, qsizetype total) { assert(total == 4); steps.append(done); });
    assert(result.status == Status::Success);
    assert(read(pdf).startsWith("FAKE pdf"));
    assert(steps.first() == 1 && steps.last() == 4);
    assert(!QFile::exists(pdf + QStringLiteral(".part")));

    // LaTeX goes straight to its place (its pictures folder is named after it)
    const QString tex = dir.filePath(QStringLiteral("book.tex"));
    result = CuneiformExporter::write(document, tex, CuneiformExporter::Format::Latex, stop);
    assert(result.status == Status::Success && read(tex).startsWith("FAKE latex"));

    // one page
    qputenv("TEST_PAGES", "1");
    result = CuneiformExporter::write(document, pdf, CuneiformExporter::Format::Pdf, stop, {}, 2);
    assert(result.status == Status::Success && read(pdf).startsWith("FAKE pdf"));

    // a cuneiform that straightens and turns pages is told not to: YAGF did
    qputenv("TEST_TURNS", "1");
    result = CuneiformExporter::write(document, pdf, CuneiformExporter::Format::Pdf, stop, {}, 2);
    assert(result.status == Status::Success && read(pdf).startsWith("FAKE pdf"));
    qunsetenv("TEST_TURNS");

    // Cuneiform's error is reported; an existing destination stays
    qputenv("TEST_PAGES", "2");
    qputenv("TEST_FAIL", "1");
    result = CuneiformExporter::write(document, pdf, CuneiformExporter::Format::Pdf, stop);
    assert(result.status == Status::Error && result.error.contains(QStringLiteral("Cannot recognize")));
    assert(read(pdf).startsWith("FAKE pdf"));
    qunsetenv("TEST_FAIL");

    // a cuneiform with --jobs reads the pages at once (one processor: does not)
    {
        QTemporaryDir several;
        writeExecutable(several.filePath(QStringLiteral("cuneiform")),
            "#!/bin/sh\n[ $# = 0 ] && { echo '  -j, --jobs N|auto'; exit 1; }\n"
            "while [ $# -gt 0 ]; do [ \"$1\" = -o ] && out=$2; [ \"$1\" = --jobs ] && jobs=$2; shift; done\n"
            "echo \"JOBS $jobs\" > \"$out\"\n");
        const QByteArray path = qgetenv("PATH");
        qputenv("PATH", QFile::encodeName(several.path()) + ':' + path);
        const bool atOnce = yagf::processing::CuneiformEngine::pagesAtOnce() > 1;
        result = CuneiformExporter::write(document, pdf, CuneiformExporter::Format::Pdf, stop);
        assert(result.status == Status::Success && read(pdf).trimmed() == (atOnce ? "JOBS 2" : "JOBS"));
        result = CuneiformExporter::write(document, pdf, CuneiformExporter::Format::Pdf, stop, {}, 2);
        assert(result.status == Status::Success && read(pdf).trimmed() == "JOBS");
        qputenv("PATH", path);
    }

    // the language: what most recognized pages have, mapped to Cuneiform's code
    core::OcrPage p1, p2, p3;
    p1.number = 1; p1.language = QStringLiteral("uk");
    p2.number = 2; p2.language = QStringLiteral("ukr");
    document.pages = {p1, p2};
    assert(CuneiformExporter::language(document) == QStringLiteral("ukr"));
    p3.number = 3; p3.language = QStringLiteral("rus+eng");
    document.pages = {p3};
    assert(CuneiformExporter::language(document) == QStringLiteral("ruseng"));
    document.pages.clear();
    document.language = QStringLiteral("deu");
    assert(CuneiformExporter::language(document) == QStringLiteral("ger"));

    // cancelled
    stop = true;
    result = CuneiformExporter::write(twoPages(dir), pdf, CuneiformExporter::Format::Pdf, stop);
    assert(result.status == Status::Cancelled);
    stop = false;

    // without cuneiform
    qputenv("PATH", "/nonexistent");
    assert(CuneiformExporter::unavailable(CuneiformExporter::Format::Pdf));
    result = CuneiformExporter::write(twoPages(dir), pdf, CuneiformExporter::Format::Pdf, stop);
    assert(result.status == Status::Error && result.error.contains(QStringLiteral("not installed")));
    return 0;
}
