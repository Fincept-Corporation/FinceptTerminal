// src/services/equity/CalendarItem.cpp
#include "services/equity/CalendarItem.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QStringList>
#include <QTimeZone>

namespace fincept::services::equity {

namespace {

QString cal_item_tr(const char* text) {
    return QCoreApplication::translate("CalendarItem", text);
}

QString cal_item_csv(QString field) {
    // A text that a spreadsheet would run as a formula gets a leading apostrophe.
    if (!field.isEmpty() && QStringLiteral("=+-@\t\r").contains(field.at(0)))
        field.prepend(QLatin1Char('\''));
    if (field.contains(QLatin1Char('"')) || field.contains(QLatin1Char(',')) || field.contains(QLatin1Char('\n')) ||
        field.contains(QLatin1Char('\r')))
        field = QLatin1Char('"') + field.replace(QLatin1Char('"'), QStringLiteral("\"\"")) + QLatin1Char('"');
    return field;
}

QString cal_item_ics_text(QString text) {
    text.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    text.replace(QLatin1Char(';'), QStringLiteral("\\;"));
    text.replace(QLatin1Char(','), QStringLiteral("\\,"));
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\\n"));
    text.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    return text;
}

/// A content line, folded so that none is longer than 75 bytes and no character is cut.
void cal_item_ics_line(QByteArray& out, const QString& line) {
    const QByteArray bytes = line.toUtf8();
    qsizetype start = 0, room = 75;
    while (bytes.size() - start > room) {
        qsizetype end = start + room;
        while ((static_cast<unsigned char>(bytes.at(end)) & 0xC0) == 0x80)
            --end;
        out += bytes.mid(start, end - start) + "\r\n ";
        start = end;
        room = 74; // the leading space counts
    }
    out += bytes.mid(start) + "\r\n";
}

QString cal_item_utc(const QDateTime& t) {
    return t.toUTC().toString(QStringLiteral("yyyyMMdd'T'HHmmss'Z'"));
}

} // namespace

QString calendar_kind_name(const QString& kind) {
    if (kind == QLatin1String("earnings"))
        return cal_item_tr("Earnings");
    if (kind == QLatin1String("ex_dividend"))
        return cal_item_tr("Ex-dividend");
    if (kind == QLatin1String("dividend"))
        return cal_item_tr("Dividend paid");
    if (kind == QLatin1String("ipo"))
        return cal_item_tr("IPO");
    if (kind == QLatin1String("split"))
        return cal_item_tr("Share split");
    if (kind == QLatin1String("economic"))
        return cal_item_tr("Economic event");
    return kind;
}

QByteArray calendar_csv(const QVector<CalendarItem>& items) {
    QStringList lines;
    const auto line = [&lines](const QStringList& fields) {
        QStringList cells;
        for (const QString& f : fields)
            cells << cal_item_csv(f);
        lines << cells.join(QLatin1Char(','));
    };
    line({cal_item_tr("Date"), cal_item_tr("Until"), cal_item_tr("Time (UTC)"), cal_item_tr("Event"),
          cal_item_tr("Symbol"), cal_item_tr("Title"), cal_item_tr("Details")});
    for (const CalendarItem& i : items)
        line({i.day.toString(Qt::ISODate), i.last_day.toString(Qt::ISODate),
              i.at.isValid() ? i.at.toUTC().toString(QStringLiteral("yyyy-MM-dd HH:mm")) : QString(),
              calendar_kind_name(i.kind), i.symbol, i.title, i.details});
    return "\xEF\xBB\xBF" + lines.join(QStringLiteral("\r\n")).toUtf8() + "\r\n";
}

QByteArray calendar_ics(const QVector<CalendarItem>& items, const QDateTime& now) {
    QByteArray out;
    const auto line = [&out](const QString& text) { cal_item_ics_line(out, text); };
    line(QStringLiteral("BEGIN:VCALENDAR"));
    line(QStringLiteral("VERSION:2.0"));
    line(QStringLiteral("PRODID:-//Fincept//Terminal//EN"));
    line(QStringLiteral("CALSCALE:GREGORIAN"));
    line(QStringLiteral("METHOD:PUBLISH"));
    for (const CalendarItem& i : items) {
        if (!i.day.isValid() && !i.at.isValid())
            continue;
        const QByteArray id = QCryptographicHash::hash(
            QStringList{i.kind, i.key, i.day.toString(Qt::ISODate)}.join(QLatin1Char('\n')).toUtf8(),
            QCryptographicHash::Sha1);
        line(QStringLiteral("BEGIN:VEVENT"));
        line(QStringLiteral("UID:%1@fincept-terminal").arg(QString::fromLatin1(id.toHex())));
        line(QStringLiteral("DTSTAMP:%1").arg(cal_item_utc(now)));
        if (i.at.isValid()) {
            line(QStringLiteral("DTSTART:%1").arg(cal_item_utc(i.at)));
            line(QStringLiteral("DTEND:%1").arg(cal_item_utc(i.at.addSecs(30LL * 60))));
        } else {
            const QDate last = i.last_day.isValid() && i.last_day > i.day ? i.last_day : i.day;
            const QString day = QStringLiteral("yyyyMMdd");
            line(QStringLiteral("DTSTART;VALUE=DATE:%1").arg(i.day.toString(day)));
            line(QStringLiteral("DTEND;VALUE=DATE:%1").arg(last.addDays(1).toString(day))); // the first day after it
        }
        line(QStringLiteral("SUMMARY:%1").arg(cal_item_ics_text(i.title)));
        if (!i.details.isEmpty())
            line(QStringLiteral("DESCRIPTION:%1").arg(cal_item_ics_text(i.details)));
        line(QStringLiteral("CATEGORIES:%1").arg(cal_item_ics_text(calendar_kind_name(i.kind))));
        line(QStringLiteral("TRANSP:TRANSPARENT")); // does not make the day busy
        line(QStringLiteral("END:VEVENT"));
    }
    line(QStringLiteral("END:VCALENDAR"));
    return out;
}

} // namespace fincept::services::equity
