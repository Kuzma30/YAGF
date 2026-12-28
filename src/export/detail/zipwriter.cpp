#include "zipwriter.h"

#include <array>

namespace yagf::processing::detail {
namespace {
void put16(QByteArray &out, quint32 v)
{
    out.append(char(v & 0xFF));
    out.append(char((v >> 8) & 0xFF));
}
void put32(QByteArray &out, quint32 v)
{
    put16(out, v & 0xFFFF);
    put16(out, v >> 16);
}
const quint32 kDosTime = 0, kDosDate = (1 << 5) | 1;	// 1980-01-01: archives come out the same every time
}

quint32 crc32(const QByteArray &data)
{
    static const auto table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    quint32 c = 0xFFFFFFFFu;
    for (const char byte : data) c = table[(c ^ quint8(byte)) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void ZipWriter::add(const QString &name, const QByteArray &data)
{
    Entry entry{name.toUtf8(), data, crc32(data), quint32(body.size())};
    put32(body, 0x04034b50);	// local file header
    put16(body, 20);	// version needed
    put16(body, 1 << 11);	// the name is UTF-8
    put16(body, 0);	// stored
    put16(body, kDosTime);
    put16(body, kDosDate);
    put32(body, entry.crc);
    put32(body, quint32(data.size()));
    put32(body, quint32(data.size()));
    put16(body, quint32(entry.name.size()));
    put16(body, 0);
    body += entry.name;
    body += data;
    entries.append(std::move(entry));
}

QByteArray ZipWriter::finish() const
{
    QByteArray out = body, directory;
    for (const auto &e : entries) {
        put32(directory, 0x02014b50);	// central directory header
        put16(directory, 20);	// made by
        put16(directory, 20);	// needed
        put16(directory, 1 << 11);
        put16(directory, 0);
        put16(directory, kDosTime);
        put16(directory, kDosDate);
        put32(directory, e.crc);
        put32(directory, quint32(e.data.size()));
        put32(directory, quint32(e.data.size()));
        put16(directory, quint32(e.name.size()));
        put16(directory, 0);	// extra
        put16(directory, 0);	// comment
        put16(directory, 0);	// disk
        put16(directory, 0);	// internal attributes
        put32(directory, 0);	// external attributes
        put32(directory, e.offset);
        directory += e.name;
    }
    const quint32 at = quint32(out.size());
    out += directory;
    put32(out, 0x06054b50);	// end of central directory
    put16(out, 0);
    put16(out, 0);
    put16(out, quint32(entries.size()));
    put16(out, quint32(entries.size()));
    put32(out, quint32(directory.size()));
    put32(out, at);
    put16(out, 0);
    return out;
}

} // namespace yagf::processing::detail
