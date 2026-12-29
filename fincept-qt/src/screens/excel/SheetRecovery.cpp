// src/screens/excel/SheetRecovery.cpp
#include "screens/excel/SheetRecovery.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>

#include <algorithm>
#include <utility>

namespace fincept::screens {

namespace {

const QByteArray kPackMagic = "FincptSheet1"; // the digit is the format's version
constexpr int kPackDigest = 20;

QByteArray digest_of(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha1);
}

bool says_what_the_file_says(const SpreadsheetFile& file, const SheetState& s) {
    if (s.source < 0 || s.source >= file.base.text.size() || s.rows.moved() || s.cols.moved())
        return false;
    const QVector<QVector<QString>>& was = file.base.text[s.source];
    for (qsizetype r = 0; r < std::max(was.size(), s.cells.size()); ++r) {
        const QVector<QString> a = was.value(r);
        const QVector<QString> b = s.cells.value(r);
        for (qsizetype c = 0; c < std::max(a.size(), b.size()); ++c)
            if (a.value(c) != b.value(c))
                return false;
    }
    return true;
}

} // namespace

QByteArray pack_spreadsheet(const SpreadsheetFile& file, const QVector<SheetState>& sheets, int active) {
    QByteArray body;
    QDataStream out(&body, QIODevice::WriteOnly);
    out.setVersion(QDataStream::Qt_6_0);
    out << qint32(file.kind) << file.path << file.whole << file.stand_ins_hold << qint32(active)
        << qint32(sheets.size());
    for (const SheetState& s : sheets) {
        const bool same = says_what_the_file_says(file, s);
        out << s.name << qint32(s.source) << same;
        if (!same)
            out << s.cells << s.notes.cached << s.notes.shown << s.notes.stored_only << s.rows.places()
                << s.cols.places();
    }
    body = qCompress(body, 1);
    return kPackMagic + digest_of(body) + body;
}

bool unpack_spreadsheet(const QByteArray& packed, const QByteArray& original, OpenedSpreadsheet* out, int* active) {
    const QByteArray body = packed.mid(kPackMagic.size() + kPackDigest);
    if (!packed.startsWith(kPackMagic) || packed.mid(kPackMagic.size(), kPackDigest) != digest_of(body))
        return false;
    const QByteArray plain = qUncompress(body);
    QDataStream in(plain);
    in.setVersion(QDataStream::Qt_6_0);
    qint32 kind = 0;
    qint32 tab = 0;
    qint32 count = 0;
    QString path;
    bool whole = true;
    bool stand_ins_hold = false;
    in >> kind >> path >> whole >> stand_ins_hold >> tab >> count;

    OpenedSpreadsheet opened;
    if (static_cast<SpreadsheetFile::Kind>(kind) != SpreadsheetFile::Kind::None) {
        opened = read_spreadsheet(path, original, whole);
        if (opened.problem != OpenProblem::None || static_cast<qint32>(opened.file.kind) != kind)
            return false;
    }
    opened.file.stand_ins_hold = stand_ins_hold;
    const QVector<SheetState> from_file = std::exchange(opened.sheets, {});
    for (qint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
        QString name;
        qint32 source = -1;
        bool same = false;
        in >> name >> source >> same;
        if (source >= from_file.size() || (same && source < 0))
            return false;
        SheetState s = source >= 0 ? from_file[source] : SheetState();
        s.name = name;
        if (!same) {
            QVector<int> rows;
            QVector<int> cols;
            in >> s.cells >> s.notes.cached >> s.notes.shown >> s.notes.stored_only >> rows >> cols;
            s.rows.set_places(rows);
            s.cols.set_places(cols);
        }
        opened.sheets.append(s);
    }
    if (in.status() != QDataStream::Ok || opened.sheets.size() != count || count < 1)
        return false;
    *out = opened;
    *active = std::clamp<int>(tab, 0, count - 1);
    return true;
}

} // namespace fincept::screens
