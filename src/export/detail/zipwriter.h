#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace yagf::processing::detail {

// A ZIP archive of stored (uncompressed) entries, as office formats are
// packaged: enough for XLSX, which every reader opens stored or deflated.
class ZipWriter {
public:
    void add(const QString &name, const QByteArray &data);
    // The whole archive.
    [[nodiscard]] QByteArray finish() const;

private:
    struct Entry {
        QByteArray name, data;
        quint32 crc = 0, offset = 0;
    };
    QVector<Entry> entries;
    QByteArray body;
};

quint32 crc32(const QByteArray &data);

} // namespace yagf::processing::detail
