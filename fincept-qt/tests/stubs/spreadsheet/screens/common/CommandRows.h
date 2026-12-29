#pragma once
// TEST STUB — shadows src/screens/common/CommandRows.h for tst_spreadsheet_screen: the header search
// box, which the real one feeds, is not part of the test.

#include <QList>
#include <QString>
#include <QStringList>

namespace fincept::command {
struct CommandItem {
    QString id;
};
} // namespace fincept::command

namespace fincept::screens::command_rows {

inline command::CommandItem section(const QString& screen, const QString& section, const QString&, const QStringList&,
                                    const QString&) {
    return {screen + QLatin1Char('.') + section};
}
using RowsFn = QList<command::CommandItem> (*)();
inline void install(const QString&, RowsFn) {}
inline bool split_kind(const QString& section, const char* kind, QString* rest) {
    const QString head = QString::fromLatin1(kind) + QLatin1Char(':');
    if (!section.startsWith(head))
        return false;
    *rest = section.mid(head.size());
    return true;
}

} // namespace fincept::screens::command_rows
