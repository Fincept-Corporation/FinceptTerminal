#include "trading/instruments/InstrumentDecompress.h"

#include "core/logging/Logger.h"

#include <cstring>
// Qt Core bundles zlib and exports it with a `z_` prefix (see Qt's zconf.h:
// "Qt Core must export these symbols, define Z_PREFIX to avoid clashes with
// system zlib"). We link Qt6::ZlibPrivate on Windows, so the calls must be
// prefixed too. Qt's own zconf.h auto-defines Z_PREFIX, but if another zlib.h
// shadows it on the include path (e.g. a PostgreSQL install whose include dir
// precedes QtZlib), the unprefixed symbols won't link. Define it ourselves so
// inflate() → z_inflate() regardless of which standard zlib.h is picked up.
// On macOS/Linux we link the system zlib (ZLIB::ZLIB in CMakeLists.txt),
// whose symbols are unprefixed — so only define Z_PREFIX on Windows.
#if defined(_WIN32) && !defined(Z_PREFIX)
#    define Z_PREFIX
#endif
#include <zlib.h>

namespace fincept::trading::decompress {

namespace {

// Inflate `in` using the given window-bits setting. 15|16 → gzip, -15 → raw deflate.
QByteArray inflate_stream(const QByteArray& in, int window_bits) {
    if (in.isEmpty())
        return {};

    z_stream s;
    std::memset(&s, 0, sizeof(s));
    if (inflateInit2(&s, window_bits) != Z_OK)
        return {};

    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.constData()));
    s.avail_in = static_cast<uInt>(in.size());

    QByteArray out;
    char chunk[32768];
    int rc = Z_OK;
    do {
        s.next_out = reinterpret_cast<Bytef*>(chunk);
        s.avail_out = sizeof(chunk);
        rc = inflate(&s, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR) {
            inflateEnd(&s);
            return {};
        }
        const int produced = static_cast<int>(sizeof(chunk) - s.avail_out);
        if (produced > 0)
            out.append(chunk, produced);
        // No progress and no input left: the stream was cut short. Half a list is not a list.
        if (rc == Z_BUF_ERROR && s.avail_in == 0 && produced == 0) {
            inflateEnd(&s);
            return {};
        }
    } while (rc != Z_STREAM_END);

    inflateEnd(&s);
    return out;
}

quint16 le16(const QByteArray& b, qsizetype off) {
    return static_cast<quint16>(static_cast<unsigned char>(b[off])) |
           (static_cast<quint16>(static_cast<unsigned char>(b[off + 1])) << 8);
}

quint32 le32(const QByteArray& b, qsizetype off) {
    return static_cast<quint32>(static_cast<unsigned char>(b[off])) |
           (static_cast<quint32>(static_cast<unsigned char>(b[off + 1])) << 8) |
           (static_cast<quint32>(static_cast<unsigned char>(b[off + 2])) << 16) |
           (static_cast<quint32>(static_cast<unsigned char>(b[off + 3])) << 24);
}

} // namespace

QByteArray gunzip(const QByteArray& gz) {
    QByteArray out = inflate_stream(gz, 15 + 16);
    if (out.isEmpty())
        LOG_WARN("InstrumentDecompress", "gunzip produced no output");
    return out;
}

QByteArray unzip_entry(const QByteArray& zip, const QString& name) {
    // The directory at the end of the archive lists every file with its true size and place;
    // the header in front of a file may leave the size out.
    const qsizetype end = zip.lastIndexOf("PK\x05\x06");
    if (end < 0 || end + 22 > zip.size()) {
        LOG_WARN("InstrumentDecompress", "not a complete zip archive");
        return {};
    }
    const int entries = le16(zip, end + 10);
    qsizetype at = le32(zip, end + 16);
    for (int i = 0; i < entries; ++i) {
        if (at + 46 > zip.size() || le32(zip, at) != 0x02014b50)
            break;
        const int method = le16(zip, at + 10);
        const qsizetype size = le32(zip, at + 20);
        const int name_len = le16(zip, at + 28);
        const qsizetype header = le32(zip, at + 42);
        const QString entry = QString::fromLatin1(zip.mid(at + 46, name_len));
        at += 46 + name_len + le16(zip, at + 30) + le16(zip, at + 32);
        if (!name.isEmpty() && entry.compare(name, Qt::CaseInsensitive) != 0)
            continue;

        if (header + 30 > zip.size() || le32(zip, header) != 0x04034b50)
            break;
        const qsizetype data = header + 30 + le16(zip, header + 26) + le16(zip, header + 28);
        if (data + size > zip.size())
            break;
        if (method == 0)
            return zip.mid(data, size);
        if (method == 8)
            return inflate_stream(zip.mid(data, size), -15);
        break;
    }
    LOG_WARN("InstrumentDecompress", logf("File missing or unreadable in the zip archive", {{"file", name}}));
    return {};
}

} // namespace fincept::trading::decompress
