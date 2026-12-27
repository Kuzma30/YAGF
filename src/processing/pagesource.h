#pragma once

#include <QString>
#include <QStringList>

namespace yagf::processing {

// A TIFF of several pages is a paged source; of one page, an image
enum class PageSourceKind { Image, Pdf, DjVu, Tiff };
PageSourceKind pageSourceKind(const QString &path);
bool isPagedSource(const QString &path);
// Its pages are drawn at a chosen resolution (PDF, DjVu); a TIFF's pages
// are images at their own, as a single image is
bool rendersAtDpi(const QString &path);
// The pages of a TIFF file, 0 if it is none (read once a file version)
int tiffPageCount(const QString &path);
// A page (from 1) of a TIFF to a PNG file, or a thumbnail of 160 pixels
bool writeTiffPage(const QString &path, int page, const QString &output, bool thumbnail = false);

// A TIFF's commands have no program: YAGF reads the file itself
// (tiffPageCount, writeTiffPage), to the same outputPath
struct SourceCommand {
    QString program;
    QStringList arguments;
    QString outputPath;
};

SourceCommand pageCountCommand(const QString &path);
SourceCommand pageRenderCommand(const QString &path, int page, const QString &outputPrefix,
                               bool thumbnail = false, int dpi = 150);

} // namespace yagf::processing
