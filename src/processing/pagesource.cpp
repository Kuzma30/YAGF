#include "pagesource.h"
#include "rendersettings.h"

#include "tiffimageplugin.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QMutex>

namespace yagf::processing {

PageSourceKind pageSourceKind(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == "pdf") return PageSourceKind::Pdf;
    if (suffix == "djvu" || suffix == "djv") return PageSourceKind::DjVu;
    if ((suffix == "tif" || suffix == "tiff") && tiffPageCount(path) > 1) return PageSourceKind::Tiff;
    return PageSourceKind::Image;
}

bool isPagedSource(const QString &path) { return pageSourceKind(path) != PageSourceKind::Image; }

bool rendersAtDpi(const QString &path)
{
    const auto kind = pageSourceKind(path);
    return kind == PageSourceKind::Pdf || kind == PageSourceKind::DjVu;
}

int tiffPageCount(const QString &path)
{
    const QFileInfo info(path);
    if (!info.isFile()) return 0;
    struct Known { qint64 size; QDateTime modified; int pages; };
    static QHash<QString, Known> known;
    static QMutex mutex;
    const QString key = info.absoluteFilePath();
    {
        QMutexLocker lock(&mutex);
        const auto found = known.constFind(key);
        if (found != known.cend() && found->size == info.size() && found->modified == info.lastModified())
            return found->pages;
    }
    QFile file(path);
    int pages = 0;
    if (file.open(QIODevice::ReadOnly)) {
        core::TiffImageHandler handler;
        handler.setDevice(&file);
        if (handler.canRead()) pages = std::max(0, handler.imageCount());
    }
    QMutexLocker lock(&mutex);
    known.insert(key, {info.size(), info.lastModified(), pages});
    return pages;
}

bool writeTiffPage(const QString &path, int page, const QString &output, bool thumbnail)
{
    QFile file(path);
    if (page < 1 || !file.open(QIODevice::ReadOnly)) return false;
    core::TiffImageHandler handler;
    handler.setDevice(&file);
    QImage image;
    if (!handler.canRead() || !handler.jumpToImage(page - 1) || !handler.read(&image) || image.isNull())
        return false;
    if (thumbnail) image = image.scaled(160, 160, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    // written whole or not at all: a half page is never taken for one
    const QString partial = output + QStringLiteral(".part");
    if (!image.save(partial, "PNG")) { QFile::remove(partial); return false; }
    QFile::remove(output);
    return QFile::rename(partial, output);
}

SourceCommand pageCountCommand(const QString &path)
{
    if (pageSourceKind(path) == PageSourceKind::Tiff) return {};
    if (pageSourceKind(path) == PageSourceKind::DjVu) return {"djvused", {path, "-e", "n"}, {}};
    return {"pdfinfo", {path}, {}};
}

SourceCommand pageRenderCommand(const QString &path, int page, const QString &prefix, bool thumbnail, int dpi)
{
    if (!core::validRenderDpi(dpi)) dpi = 150;
    if (pageSourceKind(path) == PageSourceKind::Tiff)
        return {{}, {}, prefix + (thumbnail ? QStringLiteral("-thumb.png") : QStringLiteral(".png"))};
    if (pageSourceKind(path) == PageSourceKind::DjVu) {
        const QString output = prefix + ".ppm";
        return {"ddjvu", {"-format=ppm", "-page=" + QString::number(page),
                          thumbnail ? QStringLiteral("-size=160x160") : QStringLiteral("-scale=%1").arg(dpi),
                          path, output}, output};
    }
    QStringList arguments{"-f", QString::number(page), "-l", QString::number(page), "-singlefile"};
    arguments += thumbnail ? QStringList{"-scale-to", "160"} : QStringList{"-r", QString::number(dpi)};
    arguments += QStringList{"-png", path, prefix};
    return {"pdftoppm", arguments, prefix + ".png"};
}

} // namespace yagf::processing
