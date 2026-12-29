// src/screens/excel/XlsxZip.h
// The ZIP container of an .xlsx file. An entry nobody replaced is written back
// with its original compressed bytes, so a workbook can be changed in one place
// without touching anything else in it. QtCore + zlib only.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

namespace fincept::screens::xlsx {

enum class ZipError {
    None,
    NotZip,       ///< some other kind of file
    CompoundFile, ///< the container of legacy .xls and of password-protected workbooks
    Damaged,      ///< cut short, wrong checksum, inconsistent directory
    Encrypted,    ///< entries are encrypted
    Unsupported,  ///< a compression method Office does not use
    TooLarge,
};

class ZipPackage {
  public:
    /// Largest uncompressed part accepted: a damaged or hostile file must not be
    /// able to ask for more memory than a real workbook needs.
    static constexpr qint64 kMaxPartBytes = 512LL * 1024 * 1024;

    /// Read the directory of a file held in memory. Contents are checked when a
    /// part is read.
    ZipError load(const QByteArray& bytes);

    /// Part names in file order ("xl/workbook.xml").
    QStringList names() const;
    /// Part names compare case-insensitively, with or without a leading '/'.
    bool contains(const QString& name) const { return find(name) >= 0; }

    /// Uncompressed contents, length and checksum verified. `error` tells a
    /// missing or damaged part from an empty one.
    QByteArray part(const QString& name, ZipError* error = nullptr) const;

    /// Replace a part's contents, or add the part at the end.
    void set_part(const QString& name, const QByteArray& data);
    void remove_part(const QString& name);

    /// The complete file. Empty when it would pass the 4 GB limit of plain ZIP.
    QByteArray save() const;

  private:
    struct Entry {
        QByteArray raw_name; // as stored
        QString name;        // normalised
        quint16 flags = 0;
        quint16 method = 0;
        quint16 time = 0;
        quint16 date = 0;
        quint16 internal_attr = 0;
        quint32 external_attr = 0;
        quint32 crc = 0;
        quint64 packed = 0;
        quint64 unpacked = 0;
        quint64 offset = 0; // of the compressed bytes in source_
        bool replaced = false;
        QByteArray data; // replaced entries: the new contents
    };

    static QString key_of(const QString& name);
    qsizetype find(const QString& name) const { return index_.value(key_of(name), -1); }
    void rebuild_index();

    QByteArray source_;
    QVector<Entry> entries_;
    QHash<QString, qsizetype> index_;
};

} // namespace fincept::screens::xlsx
