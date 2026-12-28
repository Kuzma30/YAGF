#pragma once

#include "documentprocessor.h"
#include "exporttypes.h"
#include "ocrdocument.h"

#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QHash>
#include <QSet>
#include <QObject>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <memory>

namespace yagf::processing {

// A watched folder: every image, PDF, DjVu or TIFF that lands in the input
// folder is recognized, exported to the output folder in the chosen
// formats, and moved to the input folder's "processed" (or "failed")
// folder, one file at a time. A file counts as landed once its size and
// time have held still over a check (a copy still under way is left be).
// It has its own DocumentProcessor: the document open in the window is
// not touched.
class HotFolder : public QObject {
    Q_OBJECT
public:
    // The formats an export can be made in, by file suffix
    static QStringList formats();	// txt pdf docx odt rtf epub fb2 xlsx csv html json

    struct Settings {
        QString input;
        QString output;
        QStringList formats{QStringLiteral("txt")};
        QString language = QStringLiteral("eng");
    };

    explicit HotFolder(QObject *parent = nullptr);
    ~HotFolder() override;
    // Starts watching; an error if a folder is missing or the same as the other
    std::expected<void, QString> start(const Settings &settings);
    void stop();
    bool isRunning() const { return running; }
    bool isBusy() const { return !current.isEmpty(); }
    const Settings &settings() const { return config; }
    // The engine for the files' pages (the processor's own Tesseract when unset)
    void setEngineFactory(std::function<std::unique_ptr<IOcrEngine>()> factory);
    // How often the input folder is looked through (2 s)
    void setCheckInterval(int milliseconds);

signals:
    void fileStarted(const QString &path);
    // outputs: the files written; a failed file's outputs are empty
    void fileFinished(const QString &path, const QStringList &outputs, const QString &error);
    void runningChanged(bool running);

private:
    void scan();
    void startNext();
    void recognizeAll(int pageCount);
    void exportCurrent();
    void finish(const QStringList &outputs, const QString &error);
    static bool accepts(const QString &path);

    struct Seen { qint64 size = -1; qint64 modified = 0; };
    Settings config;
    bool running = false;
    QFileSystemWatcher watcher;
    QTimer timer;
    QHash<QString, Seen> seen;	// candidates: as they were at the last check
    QStringList queue;
    QSet<QString> stuck;	// finished but could not be moved: not read again
    QString current;
    core::OcrDocument book;
    std::unique_ptr<DocumentProcessor> processor;
    std::function<std::unique_ptr<IOcrEngine>()> engineFactory;
    QFutureWatcher<QPair<QStringList, QString>> exporting;
    QStringList warnings;
};

} // namespace yagf::processing
