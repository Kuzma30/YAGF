// The watched folder: a picture copied into the input folder is read once it
// holds still, exported in each chosen format, and moved to "processed"; a
// file that cannot be read goes to "failed"; other files are left alone.
#include "hotfolder.h"
#include "recognitionadapter.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace yagf::processing;

namespace {

class PageEngine final : public IOcrEngine {
public:
    [[nodiscard]] QString id() const override { return QStringLiteral("fake"); }
    [[nodiscard]] EngineCapabilities capabilities() const override
    { return {.supportsRegions = true, .supportsWordBoxes = true}; }
    std::expected<yagf::core::RecognitionResult, OcrError> recognizeResult(
        const QImage &image, const OcrOptions &options, std::stop_token) override
    {
        yagf::core::OcrPage page;
        page.number = options.pageNumber;
        page.width = page.sourceWidth = image.width();
        page.height = page.sourceHeight = image.height();
        page.engineId = id();
        page.language = options.language;
        page.words.append({options.pageNumber, 1, 1, 1, QRect(10, 10, 60, 14), "Hello", "Hello", 95});
        page.words.append({options.pageNumber, 1, 1, 1, QRect(80, 10, 60, 14), "folder", "folder", 95});
        page.rebuildHierarchy();
        return recognitionFromPage(page);
    }
};

struct Finished { QString path; QStringList outputs; QString error; };

QVector<Finished> waitFor(HotFolder &folder, int count)
{
    QVector<Finished> done;
    QEventLoop loop;
    const auto c = QObject::connect(&folder, &HotFolder::fileFinished, &loop,
        [&](const QString &path, const QStringList &outputs, const QString &error) {
            done.append({path, outputs, error});
            if (done.size() >= count) loop.quit();
        });
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    loop.exec();
    QObject::disconnect(c);
    return done;
}

QImage pageImage()
{
    QImage image(200, 60, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.fillRect(10, 10, 60, 14, Qt::black);
    painter.fillRect(80, 10, 60, 14, Qt::black);
    return image;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir directory;
    assert(directory.isValid());
    const QString input = directory.filePath("in"), output = directory.filePath("out");
    assert(QDir().mkpath(input));

    HotFolder folder;
    folder.setEngineFactory([] { return std::make_unique<PageEngine>(); });
    folder.setCheckInterval(100);
    // the folders checked
    assert(!folder.start({.input = directory.filePath("missing"), .output = output}));
    assert(!folder.start({.input = input, .output = input}));
    assert(!folder.start({.input = input, .output = output, .formats = {"doc"}}));
    assert(!folder.isRunning());

    // a page there before the start is read too; a text file is left alone
    assert(pageImage().save(QDir(input).filePath("first.png")));
    QFile note(QDir(input).filePath("notes.txt"));
    assert(note.open(QIODevice::WriteOnly) && note.write("keep") == 4);
    note.close();
    assert(folder.start({.input = input, .output = output, .formats = {"txt", "fb2", "xlsx", "TXT"}}));
    assert(folder.isRunning() && QDir(output).exists());
    auto done = waitFor(folder, 1);
    assert(done.size() == 1 && done[0].path == QDir(input).filePath("first.png"));
    if (!done[0].error.isEmpty()) qFatal("%s", qPrintable(done[0].error));
    // txt and fb2; no xlsx without tables; the format named twice made once
    assert(done[0].outputs == QStringList({QDir(output).filePath("first.txt"), QDir(output).filePath("first.fb2")}));
    QFile text(QDir(output).filePath("first.txt"));
    assert(text.open(QIODevice::ReadOnly) && text.readAll().contains("Hello folder"));
    assert(QFile::exists(QDir(input).filePath("processed/first.png")) && !QFile::exists(QDir(input).filePath("first.png")));
    assert(QFile::exists(QDir(input).filePath("notes.txt")));

    // a page that arrives while it watches; a name already taken in the output
    // folder is kept and the new file numbered
    assert(pageImage().save(QDir(input).filePath("first.jpg")));
    done = waitFor(folder, 1);
    assert(done.size() == 1 && done[0].error.isEmpty());
    assert(done[0].outputs.first() == QDir(output).filePath("first (2).txt"));
    assert(QFile::exists(QDir(input).filePath("processed/first.jpg")));

    // a broken picture: to "failed", with the reason
    QFile broken(QDir(input).filePath("broken.png"));
    assert(broken.open(QIODevice::WriteOnly) && broken.write("not a picture") > 0);
    broken.close();
    done = waitFor(folder, 1);
    assert(done.size() == 1 && done[0].outputs.isEmpty() && !done[0].error.isEmpty());
    assert(QFile::exists(QDir(input).filePath("failed/broken.png")));

    // stopped: nothing more is read
    folder.stop();
    assert(!folder.isRunning());
    assert(pageImage().save(QDir(input).filePath("later.png")));
    done = waitFor(folder, 1);
    assert(done.isEmpty() && QFile::exists(QDir(input).filePath("later.png")));
    std::puts("hotfolder tests passed");
    return 0;
}
