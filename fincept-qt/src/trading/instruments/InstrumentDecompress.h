#pragma once
// InstrumentDecompress — minimal zlib-backed decompression for instrument masters.
// Upstox ships gzip JSON; Shoonya ships per-exchange .txt.zip (single entry).
// Qt's qUncompress only handles its own length-prefixed zlib stream, so we use
// zlib directly.

#include <QByteArray>
#include <QString>

namespace fincept::trading::decompress {

/// Inflate a gzip stream (RFC 1952). Returns {} on error/empty, also when it was cut short.
QByteArray gunzip(const QByteArray& gz);

/// One file out of a ZIP archive, by name in any case ("NSEScripMaster.txt"); without a name,
/// the first one. Supports stored and deflated entries. Returns {} when the file is not in
/// there or is damaged.
QByteArray unzip_entry(const QByteArray& zip, const QString& name = {});

} // namespace fincept::trading::decompress
