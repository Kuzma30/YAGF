// Batch pages read several at once by Cuneiform (--jobs) are what each page
// gives read by itself.
//
// With a real cuneiform: YAGF_TEST_CUNEIFORM=its directory, and the page
// images or one document in the arguments. It prints the time of both ways.
#include "documentprocessor.h"
#include "cuneiformengine.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace yagf;
using namespace yagf::processing;

namespace {

struct Outcome {
    QVector<core::OcrPage> pages;
    QString error;
    bool cancelled = false, finished = false;
};

// cancelAt: the stage (its beginning) to stop the batch at
Outcome recognizeBatch(core::OcrDocument &document, const QVector<BatchPageOptions> &pages, bool prepares = false,
                       const QString &cancelAt = {})
{
    DocumentProcessor processor(nullptr, &document);
    processor.setEngine(std::make_unique<CuneiformEngine>());
    processor.setCuneiformPreprocessing(prepares);
    Outcome outcome;
    QEventLoop loop;
    QObject::connect(&processor, &DocumentProcessor::batchPageRecognized, &loop,
        [&](core::OcrPage page, const QSize &) { outcome.pages.append(std::move(page)); });
    QObject::connect(&processor, &DocumentProcessor::failed, &loop, [&](const QString &message) { outcome.error = message; loop.quit(); });
    QObject::connect(&processor, &DocumentProcessor::cancelled, &loop, [&] { outcome.cancelled = true; loop.quit(); });
    QObject::connect(&processor, &DocumentProcessor::batchFinished, &loop, [&] { outcome.finished = true; loop.quit(); });
    QObject::connect(&processor, &DocumentProcessor::recognitionStage, &loop, [&](int, const QString &stage, int, int) {
        if (!cancelAt.isEmpty() && stage.startsWith(cancelAt)) processor.cancel();
    });
    QTimer::singleShot(600'000, &loop, [&] { outcome.error = QStringLiteral("timed out"); loop.quit(); });
    processor.recognizePages(pages);
    loop.exec();
    assert(!processor.isBusy());
    return outcome;
}

void writeExecutable(const QString &path, const QByteArray &body)
{
    QFile script(path);
    assert(script.open(QIODevice::WriteOnly));
    assert(script.write(body) == body.size());
    script.close();
    assert(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
}

// The runs that read or prepared pages, one a line, since the last call
QStringList runs(const QString &log)
{
    QFile file(log);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    file.close();
    QFile::remove(log);
    return lines;
}

void samePages(const Outcome &a, const Outcome &b)
{
    if (!a.error.isEmpty() || !b.error.isEmpty()) QTextStream(stderr) << a.error << " / " << b.error << Qt::endl;
    assert(a.finished && b.finished && a.pages.size() == b.pages.size());
    for (qsizetype n = 0; n < a.pages.size(); ++n) {
        const auto &x = a.pages[n], &y = b.pages[n];
        assert(x.number == y.number && x.language == y.language && x.engineId == y.engineId);
        assert(x.width == y.width && x.height == y.height && x.renderDpi == y.renderDpi);
        assert(x.sourceWidth == y.sourceWidth && x.sourceHeight == y.sourceHeight);
        assert(x.preprocessing == y.preprocessing);
        assert(x.words.size() == y.words.size());
        for (qsizetype k = 0; k < x.words.size(); ++k) {
            const auto &v = x.words[k], &w = y.words[k];
            assert(v.id == w.id && v.text == w.text && v.bounds == w.bounds && v.confidence == w.confidence);
            assert(v.block == w.block && v.paragraph == w.paragraph && v.line == w.line && v.fontSizePt == w.fontSizePt);
        }
    }
}

int realCuneiform(const QString &directory, const QStringList &files)
{
    // the same cuneiform without --jobs in its usage
    QTemporaryDir plain;
    writeExecutable(plain.filePath(QStringLiteral("cuneiform")), "#!/bin/sh\n[ $# = 0 ] && { \"" + QFile::encodeName(directory) +
        "/cuneiform\" 2>&1 | grep -v -e --jobs; exit 1; }\nexec \"" + QFile::encodeName(directory) + "/cuneiform\" \"$@\"\n");
    const QByteArray path = qgetenv("PATH");
    core::OcrDocument document;
    document.sourcePath = files.first();
    document.totalPages = files.size();
    if (files.size() > 1) for (const auto &file : files) document.pageSources.append({file, 1});
    else document.totalPages = qEnvironmentVariableIntValue("YAGF_TEST_PAGES");
    QVector<BatchPageOptions> pages;
    for (int n = 1; n <= document.totalPages; ++n) pages.append({n, QStringLiteral("eng"), {}});
    for (const bool prepares : {false, true}) {
        Outcome outcomes[2];
        for (const int k : {0, 1}) {
            qputenv("PATH", QFile::encodeName(k ? directory : plain.path()) + ':' + path);
            assert((CuneiformEngine::pagesAtOnce() > 1) == bool(k));
            QElapsedTimer timer;
            timer.start();
            outcomes[k] = recognizeBatch(document, pages, prepares);
            QTextStream(stdout) << (k ? "at once" : "one by one") << (prepares ? ", prepared by Cuneiform: " : ": ")
                                << timer.elapsed() / 1000.0 << " s, " << outcomes[k].pages.size() << " pages" << Qt::endl;
        }
        samePages(outcomes[0], outcomes[1]);
    }
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    if (const auto real = qEnvironmentVariable("YAGF_TEST_CUNEIFORM"); !real.isEmpty() && argc > 1)
        return realCuneiform(real, app.arguments().mid(1));

    // One TSV of several pages is one for each; a page left out is not guessed
    const QByteArray header = "level\tpage_num\tblock_num\n";
    const auto split = CuneiformEngine::splitTsv(header + "1\t1\t0\n5\t1\ta\n1\t2\t0\n1\t3\t0\n5\t3\tb\n", 3);
    assert(split && split->size() == 3);
    assert((*split)[0] == header + "1\t1\t0\n5\t1\ta\n" && (*split)[1] == header + "1\t1\t0\n" && (*split)[2] == header + "1\t1\t0\n5\t1\tb\n");
    assert(!CuneiformEngine::splitTsv(header + "1\t1\t0\n1\t2\t0\n", 3));
    assert(!CuneiformEngine::splitTsv(header + "1\t1\t0\n1\t3\t0\n", 2));
    assert(!CuneiformEngine::splitTsv(header + "5\t1\ta\n", 1));
    assert(!CuneiformEngine::splitTsv("no tsv", 1) && !CuneiformEngine::splitTsv({}, 1));

    // Stand-in cuneiforms: the word of a page is the checksum of its image.
    // One has no --jobs; one fails when it is given several pages.
    QTemporaryDir dir;
    assert(dir.isValid());
    const QString log = dir.filePath(QStringLiteral("log"));
    qputenv("TEST_LOG", QFile::encodeName(log));
    const auto standIn = [&](const QString &name, const QByteArray &usage, const QByteArray &before) {
        QDir(dir.path()).mkdir(name);
        writeExecutable(dir.filePath(name + QStringLiteral("/cuneiform")),
            "#!/bin/sh\n"
            "[ $# = 0 ] && { echo '" + usage + "'; exit 1; }\n"
            "[ $# = 1 ] && { echo 'Supported languages: eng ukr.'; echo '  auto  found by reading'; exit 1; }\n"
            "jobs=1; prefix=; out=; prepare=; language=\n"
            "while [ $# -gt 0 ]; do case \"$1\" in\n"
            "  --prepare-only) prepare=1;; --char-confs) ;;\n"
            "  --jobs) jobs=$2; shift;; --save-pages) prefix=$2; shift;; -o) out=$2; shift;;\n"
            "  -l) language=$2; shift;;\n"
            "  -*) shift;; *) break;; esac; shift; done\n"
            "[ -n \"$language\" ] || exit 9\n"	// else it would look for the language first
            "echo \"${prepare:+prepare }jobs $jobs files $#\" >> \"$TEST_LOG\"\n" + before +
            "[ -n \"$out\" ] && printf 'level\\tpage_num\\tblock_num\\tpar_num\\tline_num\\tword_num\\tleft\\ttop\\twidth\\theight\\tconf\\ttext\\n' > \"$out\"\n"
            "n=0; for f in \"$@\"; do n=$((n+1)); [ $# -gt 1 ] && echo \"$f: Page 1 of 1\"\n"
            "  if [ -n \"$prepare\" ]; then cp \"$TEST_BW\" \"$prefix-00$n.png\"\n"
            "    [ $n = 2 ] && [ \"$prefix\" = turned ] && echo \"$f: turned 180 degrees\"\n"
            "  else sum=$(cksum < \"$f\" | cut -d' ' -f1)\n"
            "    printf '1\\t%d\\t0\\t0\\t0\\t0\\t0\\t0\\t200\\t100\\t-1\\t\\n5\\t%d\\t1\\t1\\t1\\t1\\t10\\t20\\t120\\t12\\t99\\tw%s\\n' $n $n $sum >> \"$out\"; fi\n"
            "done; exit 0\n");
    };
    standIn(QStringLiteral("jobs"), "--prepare-only --jobs N", {});
    standIn(QStringLiteral("plain"), "--prepare-only", {});
    standIn(QStringLiteral("fails"), "--prepare-only --jobs N", "[ $# -gt 1 ] && { echo 'no' >&2; exit 1; }\n");
    const QByteArray path = qgetenv("PATH");
    const auto use = [&](const QString &name) { qputenv("PATH", QFile::encodeName(dir.filePath(name)) + ':' + path); };
    {
        QImage bw(200, 100, QImage::Format_Mono);
        bw.fill(1);
        bw.setPixel(3, 4, 0);
        assert(bw.save(dir.filePath(QStringLiteral("bw.png"))));
        qputenv("TEST_BW", QFile::encodeName(dir.filePath(QStringLiteral("bw.png"))));
    }

    core::OcrDocument document;
    document.totalPages = 5;
    QVector<BatchPageOptions> pages;
    for (int n = 1; n <= 5; ++n) {
        QImage image(200, 100, QImage::Format_RGB32);
        image.fill(qRgb(255 - n, 255, 255));
        const QString file = dir.filePath(QStringLiteral("page%1.png").arg(n));
        assert(image.save(file));
        document.pageSources.append({file, 1});
        pages.append({n, QStringLiteral("eng"), {}});
    }
    document.sourcePath = document.pageSources.first().path;
    pages[3].preprocessing.quarterTurns = 2;	// a page YAGF prepares

    use(QStringLiteral("plain"));
    assert(CuneiformEngine::pagesAtOnce() == 1);
    const auto single = recognizeBatch(document, pages);
    assert(runs(log) == QStringList(5, QStringLiteral("jobs 1 files 1")));
    assert(single.pages.size() == 5 && single.pages[0].words.first().text != single.pages[1].words.first().text);

    use(QStringLiteral("jobs"));
    const int atOnce = CuneiformEngine::pagesAtOnce();
    if (atOnce >= 3) {	// (a computer of one processor reads them one by one)
        const QString together = QStringLiteral("jobs %1 files 5").arg(std::min(atOnce, 5));
        samePages(single, recognizeBatch(document, pages));
        assert(runs(log) == QStringList(together));

        // prepared by Cuneiform: all but the page YAGF prepares
        use(QStringLiteral("plain"));
        const auto prepared = recognizeBatch(document, pages, true);
        runs(log);
        use(QStringLiteral("jobs"));
        const auto ahead = recognizeBatch(document, pages, true);
        const QString preparing = QStringLiteral("prepare jobs %1 files 4").arg(std::min(atOnce, 4));
        assert(runs(log) == QStringList({preparing, preparing, together}));
        assert(ahead.pages[1].preprocessing.quarterTurns == 2 && ahead.pages[0].preprocessing.quarterTurns == 0);
        assert(ahead.pages[3].preprocessing == pages[3].preprocessing);
        for (qsizetype n = 0; n < 5; ++n) {
            assert(ahead.pages[n].words.first().bounds == single.pages[n].words.first().bounds);
            // (the single pages' stand-in turns none: its page is never the second)
            if (n != 1) assert(ahead.pages[n].words.first().text == prepared.pages[n].words.first().text);
        }

        // a language found by reading: each page has its own
        auto found = pages;
        for (auto &page : found) page.language = QStringLiteral("auto");
        assert(recognizeBatch(document, found).finished);
        assert(runs(log) == QStringList(5, QStringLiteral("jobs 1 files 1")));

        // pages of two languages are not read together
        auto two = pages;
        two[3].language = two[4].language = QStringLiteral("ukr");
        const auto both = recognizeBatch(document, two);
        assert(both.pages[2].language == QStringLiteral("eng") && both.pages[3].language == QStringLiteral("ukr"));
        assert(runs(log) == QStringList({QStringLiteral("jobs 3 files 3"), QStringLiteral("jobs 2 files 2")}));

        // stopped while the pages are read together
        const auto stopped = recognizeBatch(document, pages, false, QStringLiteral("Reading pages"));
        assert(stopped.cancelled && !stopped.finished && stopped.pages.isEmpty() && stopped.error.isEmpty());
        runs(log);

        // several pages fail: one by one
        use(QStringLiteral("fails"));
        samePages(single, recognizeBatch(document, pages));
        assert(runs(log) == QStringList({together}) + QStringList(5, QStringLiteral("jobs 1 files 1")));

        // a page that cannot be read stops the batch at its turn, as before
        use(QStringLiteral("jobs"));
        QFile::remove(document.pageSources[2].path);
        const auto broken = recognizeBatch(document, pages);
        assert(!broken.finished && broken.pages.size() == 2 && broken.error.contains(QLatin1Char('3')));
    }
    qputenv("PATH", path);
    return 0;
}
