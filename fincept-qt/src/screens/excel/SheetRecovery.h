// src/screens/excel/SheetRecovery.h
// A spreadsheet with unsaved changes as bytes, for its recovery copy. The copy holds the
// original file beside them, so sheets that still say what the file says are only named.
// QtCore only.
#pragma once

#include "screens/excel/SpreadsheetFile.h"

#include <QByteArray>
#include <QVector>

namespace fincept::screens {

QByteArray pack_spreadsheet(const SpreadsheetFile& file, const QVector<SheetState>& sheets, int active);

/// `original`: the bytes of SpreadsheetFile::base. False when either part is damaged or comes from a
/// version of the program that wrote it differently.
bool unpack_spreadsheet(const QByteArray& packed, const QByteArray& original, OpenedSpreadsheet* out, int* active);

} // namespace fincept::screens
