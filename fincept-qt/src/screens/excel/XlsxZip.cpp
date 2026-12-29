// src/screens/excel/XlsxZip.cpp
#include "screens/excel/XlsxZip.h"

#include <QtEndian>

#include <algorithm>
#include <cstring>

// Qt's bundled zlib prefixes its symbols on Windows (z_deflate, …).
#if defined(_WIN32) && !defined(Z_PREFIX)
#    define Z_PREFIX
#endif
#include <zlib.h>

namespace fincept::screens::xlsx {

namespace {

constexpr quint32 kLocalSig = 0x04034b50;
constexpr quint32 kCentralSig = 0x02014b50;
constexpr quint32 kEndSig = 0x06054b50;
constexpr quint32 kEnd64Sig = 0x06064b50;
constexpr quint32 kEnd64LocatorSig = 0x07064b50;
constexpr quint16 kStored = 0;
constexpr quint16 kDeflated = 8;
constexpr quint16 kFlagEncrypted = 0x0001;
constexpr quint16 kFlagUtf8 = 0x0800;
constexpr quint16 kVersion = 20;       // 2.0: deflate
constexpr quint16 kDosDate1980 = 0x21; // 1980-01-01, what Office itself writes

quint16 u16(const char* p) {
    return qFromLittleEndian<quint16>(p);
}
quint32 u32(const char* p) {
    return qFromLittleEndian<quint32>(p);
}
quint64 u64(const char* p) {
    return qFromLittleEndian<quint64>(p);
}

template <typename T>
void put(QByteArray& out, T value) {
    char buf[sizeof(T)];
    qToLittleEndian<T>(value, buf);
    out.append(buf, static_cast<qsizetype>(sizeof(T)));
}

quint32 crc_of(const QByteArray& data) {
    uLong crc = crc32(0L, Z_NULL, 0);
    const auto* p = reinterpret_cast<const Bytef*>(data.constData());
    qsizetype left = data.size();
    while (left > 0) {
        const uInt n = static_cast<uInt>(std::min<qsizetype>(left, 1 << 30));
        crc = crc32(crc, p, n);
        p += n;
        left -= n;
    }
    return static_cast<quint32>(crc);
}

/// Raw deflate. Empty result = failure.
QByteArray deflate_raw(const QByteArray& data) {
    z_stream zs;
    std::memset(&zs, 0, sizeof(zs));
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return {};
    QByteArray out(static_cast<qsizetype>(deflateBound(&zs, static_cast<uLong>(data.size()))) + 16, Qt::Uninitialized);
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.constData()));
    zs.avail_in = static_cast<uInt>(data.size());
    zs.next_out = reinterpret_cast<Bytef*>(out.data());
    zs.avail_out = static_cast<uInt>(out.size());
    const int rc = deflate(&zs, Z_FINISH);
    const qsizetype produced = static_cast<qsizetype>(zs.total_out);
    deflateEnd(&zs);
    if (rc != Z_STREAM_END)
        return {};
    out.truncate(produced);
    return out;
}

} // namespace

QString ZipPackage::key_of(const QString& name) {
    QString k = name.toLower();
    k.replace(QLatin1Char('\\'), QLatin1Char('/')); // some writers store Windows separators
    while (k.startsWith(QLatin1Char('/')))
        k.remove(0, 1);
    return k;
}

void ZipPackage::rebuild_index() {
    index_.clear();
    for (qsizetype i = 0; i < entries_.size(); ++i)
        index_.insert(key_of(entries_[i].name), i);
}

ZipError ZipPackage::load(const QByteArray& bytes) {
    source_ = bytes;
    entries_.clear();
    index_.clear();

    const char* d = bytes.constData();
    const quint64 size = static_cast<quint64>(bytes.size());
    static const char kCompound[8] = {'\xD0', '\xCF', '\x11', '\xE0', '\xA1', '\xB1', '\x1A', '\xE1'};
    if (size >= 8 && std::memcmp(d, kCompound, 8) == 0)
        return ZipError::CompoundFile;
    if (size < 4 || (u32(d) != kLocalSig && u32(d) != kEndSig))
        return ZipError::NotZip;

    // The end-of-directory record is last, before an optional comment.
    if (size < 22)
        return ZipError::Damaged;
    qint64 end = -1;
    const qint64 last = static_cast<qint64>(size) - 22;
    const qint64 lowest = std::max<qint64>(0, last - 0xFFFF);
    for (qint64 i = last; i >= lowest; --i) {
        if (u32(d + i) == kEndSig && static_cast<quint64>(i) + 22 + u16(d + i + 20) <= size) {
            end = i;
            break;
        }
    }
    if (end < 0)
        return ZipError::Damaged;

    quint64 count = u16(d + end + 10);
    quint64 dir_size = u32(d + end + 12);
    quint64 dir_offset = u32(d + end + 16);
    if (count == 0xFFFF || dir_size == 0xFFFFFFFFu || dir_offset == 0xFFFFFFFFu) {
        // ZIP64 record: some writers use it even for small files.
        const qint64 locator = end - 20;
        if (locator < 0 || u32(d + locator) != kEnd64LocatorSig)
            return ZipError::Damaged;
        const quint64 record = u64(d + locator + 8);
        if (size < 56 || record > size - 56 || u32(d + record) != kEnd64Sig)
            return ZipError::Damaged;
        count = u64(d + record + 32);
        dir_size = u64(d + record + 40);
        dir_offset = u64(d + record + 48);
    }
    if (dir_offset > static_cast<quint64>(end) || dir_size > static_cast<quint64>(end) - dir_offset)
        return ZipError::Damaged;
    if (count > dir_size / 46)
        return ZipError::Damaged; // every entry takes at least 46 bytes

    quint64 pos = dir_offset;
    const quint64 dir_end = dir_offset + dir_size;
    entries_.reserve(static_cast<qsizetype>(count));
    for (quint64 n = 0; n < count; ++n) {
        if (pos + 46 > dir_end || u32(d + pos) != kCentralSig)
            return ZipError::Damaged;
        const char* h = d + pos;
        Entry e;
        e.flags = u16(h + 8);
        e.method = u16(h + 10);
        e.time = u16(h + 12);
        e.date = u16(h + 14);
        e.crc = u32(h + 16);
        e.packed = u32(h + 20);
        e.unpacked = u32(h + 24);
        const quint64 name_len = u16(h + 28);
        const quint64 extra_len = u16(h + 30);
        const quint64 comment_len = u16(h + 32);
        e.internal_attr = u16(h + 36);
        e.external_attr = u32(h + 38);
        quint64 local = u32(h + 42);
        if (pos + 46 + name_len + extra_len + comment_len > dir_end)
            return ZipError::Damaged;
        e.raw_name = QByteArray(h + 46, static_cast<qsizetype>(name_len));

        if (e.packed == 0xFFFFFFFFu || e.unpacked == 0xFFFFFFFFu || local == 0xFFFFFFFFu) {
            // The real 64-bit numbers are in extra field 1, only those that overflowed.
            const char* x = h + 46 + name_len;
            quint64 left = extra_len;
            bool found = false;
            while (left >= 4 && !found) {
                const quint16 id = u16(x);
                const quint64 len = u16(x + 2);
                if (len + 4 > left)
                    return ZipError::Damaged;
                if (id == 1) {
                    const char* v = x + 4;
                    quint64 have = len;
                    for (quint64* field : {&e.unpacked, &e.packed, &local}) {
                        if (*field != 0xFFFFFFFFu)
                            continue;
                        if (have < 8)
                            return ZipError::Damaged;
                        *field = u64(v);
                        v += 8;
                        have -= 8;
                    }
                    found = true;
                }
                x += len + 4;
                left -= len + 4;
            }
            if (!found)
                return ZipError::Damaged;
        }
        if (e.flags & kFlagEncrypted)
            return ZipError::Encrypted;

        if (size < 30 || local > size - 30 || u32(d + local) != kLocalSig)
            return ZipError::Damaged;
        e.offset = local + 30 + u16(d + local + 26) + u16(d + local + 28);
        if (e.offset > size || e.packed > size - e.offset)
            return ZipError::Damaged;

        e.name = QString::fromUtf8(e.raw_name);
        const QString key = key_of(e.name);
        if (key.isEmpty() || index_.contains(key))
            return ZipError::Damaged; // two parts of one name: no reader agrees on which one counts
        index_.insert(key, entries_.size());
        entries_.append(e);
        pos += 46 + name_len + extra_len + comment_len;
    }
    return ZipError::None;
}

QStringList ZipPackage::names() const {
    QStringList out;
    out.reserve(entries_.size());
    for (const Entry& e : entries_)
        out << e.name;
    return out;
}

QByteArray ZipPackage::part(const QString& name, ZipError* error) const {
    auto answer = [error](ZipError e) {
        if (error)
            *error = e;
        return QByteArray();
    };
    const qsizetype i = find(name);
    if (i < 0)
        return answer(ZipError::Damaged);
    const Entry& e = entries_[i];
    if (e.replaced) {
        if (error)
            *error = ZipError::None;
        return e.data;
    }
    if (e.unpacked > static_cast<quint64>(kMaxPartBytes) || e.packed > static_cast<quint64>(kMaxPartBytes))
        return answer(ZipError::TooLarge);

    QByteArray out;
    if (e.method == kStored) {
        if (e.packed != e.unpacked)
            return answer(ZipError::Damaged);
        out = QByteArray(source_.constData() + e.offset, static_cast<qsizetype>(e.packed));
    } else if (e.method == kDeflated) {
        z_stream zs;
        std::memset(&zs, 0, sizeof(zs));
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK)
            return answer(ZipError::Damaged);
        // One byte more than promised, so contents longer than declared are noticed.
        out.resize(static_cast<qsizetype>(e.unpacked) + 1);
        zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(source_.constData() + e.offset));
        zs.avail_in = static_cast<uInt>(e.packed);
        zs.next_out = reinterpret_cast<Bytef*>(out.data());
        zs.avail_out = static_cast<uInt>(out.size());
        const int rc = inflate(&zs, Z_FINISH);
        const quint64 produced = zs.total_out;
        inflateEnd(&zs);
        if (rc != Z_STREAM_END || produced != e.unpacked)
            return answer(ZipError::Damaged);
        out.truncate(static_cast<qsizetype>(produced));
    } else {
        return answer(ZipError::Unsupported);
    }
    if (crc_of(out) != e.crc)
        return answer(ZipError::Damaged);
    if (error)
        *error = ZipError::None;
    return out;
}

void ZipPackage::set_part(const QString& name, const QByteArray& data) {
    qsizetype i = find(name);
    if (i < 0) {
        Entry e;
        e.name = name.startsWith(QLatin1Char('/')) ? name.mid(1) : name;
        e.raw_name = e.name.toUtf8();
        e.date = kDosDate1980;
        i = entries_.size();
        index_.insert(key_of(e.name), i);
        entries_.append(e);
    }
    Entry& e = entries_[i];
    e.replaced = true;
    e.data = data;
}

void ZipPackage::remove_part(const QString& name) {
    const qsizetype i = find(name);
    if (i < 0)
        return;
    entries_.removeAt(i);
    rebuild_index();
}

QByteArray ZipPackage::save() const {
    constexpr quint64 kLimit = 0xFFFFFFFEu; // plain ZIP offsets and sizes are 32-bit
    if (entries_.size() >= 0xFFFF)
        return {};

    QByteArray out;
    out.reserve(source_.size() + 65536);
    QByteArray directory;
    for (const Entry& e : entries_) {
        quint16 method = e.method;
        quint32 crc = e.crc;
        QByteArray body;
        quint64 unpacked = e.unpacked;
        if (e.replaced) {
            if (e.data.size() > kMaxPartBytes)
                return {};
            crc = crc_of(e.data);
            unpacked = static_cast<quint64>(e.data.size());
            method = e.data.isEmpty() ? kStored : kDeflated;
            if (!e.data.isEmpty()) {
                body = deflate_raw(e.data);
                if (body.isEmpty())
                    return {};
            }
        } else {
            body = QByteArray::fromRawData(source_.constData() + e.offset, static_cast<qsizetype>(e.packed));
        }
        const quint64 offset = static_cast<quint64>(out.size());
        if (unpacked > kLimit || offset + 30 + static_cast<quint64>(e.raw_name.size() + body.size()) > kLimit)
            return {};

        // Sizes are known, so no data descriptor follows (flag 3 cleared).
        const quint16 flags = e.flags & kFlagUtf8;
        const quint32 packed = static_cast<quint32>(body.size());
        put<quint32>(out, kLocalSig);
        put<quint16>(out, kVersion);
        put<quint16>(out, flags);
        put<quint16>(out, method);
        put<quint16>(out, e.time);
        put<quint16>(out, e.date);
        put<quint32>(out, crc);
        put<quint32>(out, packed);
        put<quint32>(out, static_cast<quint32>(unpacked));
        put<quint16>(out, static_cast<quint16>(e.raw_name.size()));
        put<quint16>(out, 0);
        out.append(e.raw_name);
        out.append(body);

        put<quint32>(directory, kCentralSig);
        put<quint16>(directory, kVersion); // made by
        put<quint16>(directory, kVersion); // needed
        put<quint16>(directory, flags);
        put<quint16>(directory, method);
        put<quint16>(directory, e.time);
        put<quint16>(directory, e.date);
        put<quint32>(directory, crc);
        put<quint32>(directory, packed);
        put<quint32>(directory, static_cast<quint32>(unpacked));
        put<quint16>(directory, static_cast<quint16>(e.raw_name.size()));
        put<quint16>(directory, 0); // extra
        put<quint16>(directory, 0); // comment
        put<quint16>(directory, 0); // disk
        put<quint16>(directory, e.internal_attr);
        put<quint32>(directory, e.external_attr);
        put<quint32>(directory, static_cast<quint32>(offset));
        directory.append(e.raw_name);
    }

    const quint64 dir_offset = static_cast<quint64>(out.size());
    if (dir_offset + static_cast<quint64>(directory.size()) > kLimit)
        return {};
    const quint16 count = static_cast<quint16>(entries_.size());
    out.append(directory);
    put<quint32>(out, kEndSig);
    put<quint16>(out, 0);
    put<quint16>(out, 0);
    put<quint16>(out, count);
    put<quint16>(out, count);
    put<quint32>(out, static_cast<quint32>(directory.size()));
    put<quint32>(out, static_cast<quint32>(dir_offset));
    put<quint16>(out, 0);
    return out;
}

} // namespace fincept::screens::xlsx
