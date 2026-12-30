#pragma once
#include "iocrengine.h"
#include <QElapsedTimer>
#include <future>
#include <mutex>

namespace yagf::processing {
class RecognitionRecorder {
    mutable std::mutex mutex;
    core::RecognitionHistory history;
    QHash<QString,QByteArray> images;
    struct Encoded { QByteArray png; QString hash; };
    QHash<qint64,std::shared_future<Encoded>> encoded; // by QImage::cacheKey
    QHash<QString,std::shared_future<Encoded>> inputs; // by the id of a run begun
public:
    const QString session, sourceHash;
    const QJsonObject preprocessing;
    RecognitionRecorder(QString sourceHash,QJsonObject preprocessing);
    // The run has its input image (inputPng, inputHash) when it is finished.
    core::RecognitionRun begin(const QString &engine,const QString &model,const QImage &image,const OcrOptions &options);
    core::RecognitionRun finish(core::RecognitionRun run,qint64 elapsed,const QString &status,const QString &error,
        QJsonObject output={},QJsonObject runtime={},QStringList warnings={});
    core::RecognitionHistory snapshot() const;
};
QString recognitionSourceHash(const QString &path,std::stop_token stop);
}
