#pragma once

#include <QImageIOHandler>
#include <QImageIOPlugin>

// TIFF through libtiff, built into YAGF: Qt reads TIFF only with the qtiff
// plugin of qt6-image-formats-plugins, which is often not installed. Every
// QImageReader reads TIFF with it, every page of a multi-page file
// (imageCount, jumpToImage), with the file's resolution.
namespace yagf::core {

class TiffImageHandler : public QImageIOHandler
{
public:
    TiffImageHandler();
    ~TiffImageHandler() override;

    bool canRead() const override;
    bool read(QImage *image) override;
    bool supportsOption(ImageOption option) const override;
    QVariant option(ImageOption option) const override;
    int imageCount() const override;
    int currentImageNumber() const override;
    bool jumpToImage(int imageNumber) override;
    bool jumpToNextImage() override;

    static bool canRead(QIODevice *device);

private:
    bool open() const;	// reads the device once

    struct State;
    State *state;
};

class TiffImagePlugin : public QImageIOPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QImageIOHandlerFactoryInterface_iid FILE "tiffimageplugin.json")
public:
    Capabilities capabilities(QIODevice *device, const QByteArray &format) const override;
    QImageIOHandler *create(QIODevice *device, const QByteArray &format = QByteArray()) const override;
};

} // namespace yagf::core
