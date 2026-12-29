#include "services/trade_journal/JournalFiles.h"

#include "services/trade_journal/JournalKeys.h"
#include "trading/charges/ContractName.h"
#include "trading/instruments/InstrumentNormalize.h"

#include <QHash>
#include <QLocale>
#include <QRegularExpression>

#include <algorithm>
#include <array>

namespace fincept::services::journal {

namespace jfi_detail {

// ── Columns ──────────────────────────────────────────────────────────────────

enum Role {
    kSymbol,
    kSide,
    kQuantity,
    kPrice,
    kValue,
    kDate,
    kTime,
    kExchange,
    kSegment,
    kFillId,
    kOrderId,
    kProduct,
    kCharges,
    kCurrency,
    kStatus,
    kExpiry,
    kStrike,
    kOptionType,
    kMultiplier,
    kRoles
};

struct RoleNames {
    const char* key;
    const char* headers; ///< letters and digits only; the first that fits wins
};
// In the order of Role.
constexpr std::array<RoleNames, kRoles> kNames{{
    {"symbol", "symbol tradingsymbol scripsymbol stocksymbol nsesymbol ticker scripcontract contract contractname "
               "instrument scrip scripname stock stockname pair market security securityname name company"},
    {"side", "tradetype transactiontype buysell side action type transtype transaction bs buyorsell transcode "
             "ordertype"},
    {"quantity", "quantity qty tradedquantity tradedqty tradequantity tradeqty filledquantity filledqty "
                 "executedquantity executedqty fillquantity fillqty shares units volume vol executed"},
    {"price", "price tradeprice tradedprice averageprice avgprice averagetradedprice avgtradedprice executionprice "
              "executedprice fillprice tprice rate"},
    {"value", "tradevalue tradedvalue value turnover totalvalue"},
    {"date", "tradedate executiondate dateofexecution transactiondate activitydate tradingdate date dateutc "
             "executiondateandtime tradedateandtime dateandtime datetime orderexecutiontime tradetime executiontime "
             "orderdate time timestamp"},
    {"time", "orderexecutiontime tradetime executiontime filltime tradedtime exchangetime executiondateandtime "
             "tradedateandtime dateandtime datetime dateutc time timestamp"},
    {"exchange", "exchange exch exchangename listingexchange venue exchangesegment"},
    {"segment", "segment exchangesegment instrumenttype assetclass securitytype"},
    {"trade number", "tradeid tradeno tradenumber tradenum exchangetradeid exchtradeid fillid executionid execid txid"},
    {"order number", "orderid orderno ordernumber exchangeorderid exchorderid orderref iborderid ordertxid"},
    {"product", "product producttype"},
    {"charges", "charges totalcharges ibcommission commission commissions commfee feescomm totalfees fees fee"},
    {"currency", "currency currencyprimary tradecurrency"},
    {"status", "status orderstatus tradestatus"},
    {"expiry", "expirydate expiry"},
    {"strike", "strikeprice strike"},
    {"option type", "optiontype callput putcall"},
    {"contract size", "multiplier contractsize"},
}};

QString plain_header(const QString& header) {
    QString out;
    for (const QChar c : header) {
        if (c.isLetterOrNumber())
            out += c.toLower();
    }
    return out;
}

std::optional<bool> is_buy(const QString& cell) {
    const QString word = cell.trimmed().toLower();
    if (word == QLatin1String("b") || word.startsWith(QLatin1String("buy")) || word.startsWith(QLatin1String("bot")) ||
        word.startsWith(QLatin1String("bought")) || word.startsWith(QLatin1String("purchase")))
        return true;
    if (word == QLatin1String("s") || word.startsWith(QLatin1String("sell")) ||
        word.startsWith(QLatin1String("sold")) || word.startsWith(QLatin1String("sld")) ||
        word.startsWith(QLatin1String("sale")))
        return false;
    return std::nullopt;
}

/// "1,23,456.50", "₹ 12.5", "(100)", "0.01BTC", "12,5".
std::optional<double> number(const QString& cell) {
    QString s = cell.trimmed();
    bool ok = false;
    if (const double plain = QLocale::c().toDouble(s, &ok); ok && !s.contains(QLatin1Char(',')))
        return std::isfinite(plain) ? std::optional(plain) : std::nullopt;
    const bool negative = s.startsWith(QLatin1Char('(')) || s.contains(QLatin1Char('-')) || s.contains(QChar(0x2212));
    QString digits;
    bool ended = false;
    for (const QChar c : std::as_const(s)) {
        if (c.isDigit() || ((c == QLatin1Char('.') || c == QLatin1Char(',')) && !digits.isEmpty())) {
            if (ended)
                return std::nullopt; // two numbers in one cell
            digits += c;
        } else if (!digits.isEmpty() && !c.isSpace() && c != QLatin1Char('\'')) {
            ended = true;
        }
    }
    while (!digits.isEmpty() && !digits.back().isDigit())
        digits.chop(1);
    if (digits.isEmpty())
        return std::nullopt;
    const qsizetype dot = digits.lastIndexOf(QLatin1Char('.'));
    const qsizetype comma = digits.lastIndexOf(QLatin1Char(','));
    // A comma is the decimal mark when it is the last of both kinds, or the only one and not in front of
    // three digits.
    const bool decimal_comma =
        comma > dot && (dot >= 0 || (digits.count(QLatin1Char(',')) == 1 && digits.size() - comma - 1 != 3));
    digits.remove(QLatin1Char(decimal_comma ? '.' : ','));
    digits.replace(QLatin1Char(','), QLatin1Char('.'));
    const double value = QLocale::c().toDouble(digits, &ok);
    if (!ok || !std::isfinite(value))
        return std::nullopt;
    return negative ? -value : value;
}

// ── Dates ────────────────────────────────────────────────────────────────────

struct Moment {
    QDate date;
    QTime time;
    std::optional<int> utc_offset_s; ///< when the cell names its zone
};

int month_of(const QString& name) {
    static const QStringList kMonths = {QStringLiteral("jan"), QStringLiteral("feb"), QStringLiteral("mar"),
                                        QStringLiteral("apr"), QStringLiteral("may"), QStringLiteral("jun"),
                                        QStringLiteral("jul"), QStringLiteral("aug"), QStringLiteral("sep"),
                                        QStringLiteral("oct"), QStringLiteral("nov"), QStringLiteral("dec")};
    return static_cast<int>(kMonths.indexOf(name.left(3).toLower())) + 1;
}

int full_year(int year) {
    return year < 100 ? 2000 + year : year;
}

/// The digits of a date that can be read two ways, and what follows them.
const QRegularExpression& two_way_date() {
    static const QRegularExpression k(QStringLiteral("^(\\d{1,2})[-/.](\\d{1,2})[-/.](\\d{4}|\\d{2})(?!\\d)"));
    return k;
}

Moment moment(const QString& cell, bool day_first) {
    static const QRegularExpression kIso(QStringLiteral("^(\\d{4})[-/.](\\d{1,2})[-/.](\\d{1,2})(?!\\d)"));
    static const QRegularExpression kDayName(
        QStringLiteral("^(\\d{1,2})(?:st|nd|rd|th)?[- /.]*([A-Za-z]{3,9})[- /.,']*(\\d{4}|\\d{2})(?!\\d)"));
    static const QRegularExpression kNameDay(
        QStringLiteral("^([A-Za-z]{3,9})[- /.]*(\\d{1,2})(?:st|nd|rd|th)?,?[- /.]*(\\d{4})(?!\\d)"));
    static const QRegularExpression kCompact(QStringLiteral("^(20\\d{2})(\\d{2})(\\d{2})(?!\\d)"));
    static const QRegularExpression kSerial(QStringLiteral("^(\\d{5})(\\.\\d+)?$"));
    static const QRegularExpression kTime(
        QStringLiteral("^[T ,;]*(\\d{1,2}):?(\\d{2})(?::?(\\d{2})(?:[.,](\\d{1,9}))?)?\\s*([AaPp][Mm])?\\s*"
                       "(Z|UTC|GMT|IST|[+-]\\d{2}:?\\d{2})?$"));
    Moment out;
    QString rest = cell.trimmed();
    if (const auto m = kIso.match(rest); m.hasMatch()) {
        out.date = QDate(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt());
        rest = rest.mid(m.capturedLength());
    } else if (const auto two = two_way_date().match(rest); two.hasMatch()) {
        const int a = two.captured(1).toInt();
        const int b = two.captured(2).toInt();
        out.date = QDate(full_year(two.captured(3).toInt()), day_first ? b : a, day_first ? a : b);
        rest = rest.mid(two.capturedLength());
    } else if (const auto named = kDayName.match(rest); named.hasMatch() && month_of(named.captured(2)) > 0) {
        out.date = QDate(full_year(named.captured(3).toInt()), month_of(named.captured(2)), named.captured(1).toInt());
        rest = rest.mid(named.capturedLength());
    } else if (const auto us = kNameDay.match(rest); us.hasMatch() && month_of(us.captured(1)) > 0) {
        out.date = QDate(us.captured(3).toInt(), month_of(us.captured(1)), us.captured(2).toInt());
        rest = rest.mid(us.capturedLength());
    } else if (const auto compact = kCompact.match(rest); compact.hasMatch()) {
        out.date = QDate(compact.captured(1).toInt(), compact.captured(2).toInt(), compact.captured(3).toInt());
        rest = rest.mid(compact.capturedLength());
    } else if (const auto serial = kSerial.match(rest); serial.hasMatch()) {
        // A spreadsheet's date: days since the end of 1899.
        out.date = QDate(1899, 12, 30).addDays(serial.captured(1).toInt());
        if (!serial.captured(2).isEmpty())
            out.time = QTime(0, 0).addMSecs(qRound(serial.captured(2).toDouble() * 86400.0) * 1000);
        return out;
    }
    const auto m = kTime.match(rest);
    if (!m.hasMatch())
        return out;
    int hour = m.captured(1).toInt();
    if (const QString half = m.captured(5).toLower(); !half.isEmpty())
        hour = hour % 12 + (half == QLatin1String("pm") ? 12 : 0);
    out.time = QTime(hour, m.captured(2).toInt(), m.captured(3).toInt(),
                     m.captured(4).leftJustified(3, QLatin1Char('0')).left(3).toInt());
    if (const QString zone = m.captured(6); zone == QLatin1String("IST"))
        out.utc_offset_s = 19800;
    else if (zone.startsWith(QLatin1Char('+')) || zone.startsWith(QLatin1Char('-')))
        out.utc_offset_s =
            (zone.mid(1, 2).toInt() * 3600 + zone.right(2).toInt() * 60) * (zone.front() == QLatin1Char('-') ? -1 : 1);
    else if (!zone.isEmpty())
        out.utc_offset_s = 0;
    return out;
}

// ── Instruments ──────────────────────────────────────────────────────────────

/// The app's exchange out of a file's exchange and segment.
QString exchange_name(const QString& exchange_cell, const QString& segment_cell, const QString& symbol,
                      const QString& fallback) {
    const auto contract = trading::contract_parts(symbol);
    const auto upper = [](const QString& s) {
        QString out;
        for (const QChar c : s) {
            if (c.isLetterOrNumber())
                out += c.toUpper();
        }
        return out;
    };
    QString exchange = upper(exchange_cell);
    if (exchange.isEmpty())
        exchange = upper(fallback);
    const QString both = exchange + QLatin1Char(' ') + upper(segment_cell);
    const auto says = [&both](std::initializer_list<const char*> words) {
        return std::any_of(words.begin(), words.end(),
                           [&both](const char* w) { return both.contains(QLatin1String(w)); });
    };
    const bool bse = exchange.startsWith(QLatin1String("BSE")) || exchange == QLatin1String("BFO") ||
                     exchange == QLatin1String("BCD");
    const bool nse = exchange.startsWith(QLatin1String("NSE")) || exchange == QLatin1String("NFO") ||
                     exchange == QLatin1String("CDS") || exchange == QLatin1String("NCO");
    if (exchange.startsWith(QLatin1String("MCX")))
        return QStringLiteral("MCX");
    if (!bse && !nse)
        return exchange_cell.trimmed().isEmpty() ? fallback.trimmed().toUpper() : exchange_cell.trimmed().toUpper();
    static const QRegularExpression kPair(QStringLiteral("^(USD|EUR|GBP|JPY)(INR|USD|JPY)$"));
    if (says({"CDS", "BCD", "CURRENCY", "NSECD", "BSECD", "NCD"}) ||
        (contract && kPair.match(contract->underlying).hasMatch()))
        return bse ? QStringLiteral("BCD") : QStringLiteral("CDS");
    if (says({"NCO", "COM"}))
        return QStringLiteral("NCO");
    if (contract || says({"NFO", "BFO", "FO", "FNO", "DERIV", "FUT", "OPT"}))
        return bse ? QStringLiteral("BFO") : QStringLiteral("NFO");
    return bse ? QStringLiteral("BSE") : QStringLiteral("NSE");
}

/// "CE", "PE" or "FUT" out of a broker's word ("CALL", "European Put", "Index Futures"); empty for none.
QString contract_kind(const QString& cell) {
    const QString word = cell.trimmed().toUpper();
    if (word == QLatin1String("CE") || word == QLatin1String("C") || word.contains(QLatin1String("CALL")))
        return QStringLiteral("CE");
    if (word == QLatin1String("PE") || word == QLatin1String("P") || word.contains(QLatin1String("PUT")))
        return QStringLiteral("PE");
    return word.startsWith(QLatin1String("FUT")) || word.contains(QLatin1String("FUTURE")) ? QStringLiteral("FUT")
                                                                                           : QString();
}

/// The app's name of an instrument, as far as the file tells it. `kind`: see contract_kind().
QString app_symbol(const QString& cell, const QDate& expiry, const std::optional<double>& strike, const QString& kind) {
    QString name = cell.trimmed().toUpper();
    if (name.startsWith(QLatin1Char('\'')))
        name.remove(0, 1); // a spreadsheet's mark for text
    const auto named = [](const QString& underlying, const QDate& day, double at, const QString& of) {
        return trading::norm::synthesize_symbol(underlying, trading::norm::contract_type(of),
                                                QLocale::c().toString(day, QStringLiteral("ddMMMyy")).toUpper(), at,
                                                {});
    };
    if (const auto known = trading::contract_parts(name); known && known->expiry.isValid())
        return known->us_option ? name.remove(QLatin1Char(' ')) : name;
    if (expiry.isValid()) {
        const auto parts = trading::norm::parse_contract_name(name, expiry);
        if (!parts.underlying.isEmpty() && (parts.strike > 0 || name.endsWith(QLatin1String("FUT"))))
            return named(parts.underlying, expiry, parts.strike, parts.strike > 0 ? name.right(2) : QString());
        if (kind == QLatin1String("FUT") || (!kind.isEmpty() && strike && *strike > 0))
            return named(name, expiry, strike.value_or(0), kind);
    }
    // "NIFTY2612125000CE": the exchanges' short form for a weekly expiry, here the 21st of January 2026.
    static const QRegularExpression kWeekly(
        QStringLiteral("^([A-Z&-]+)(\\d{2})([1-9OND])(\\d{2})([1-9]\\d*(?:\\.\\d+)?)(CE|PE)$"));
    if (const auto m = kWeekly.match(name); m.hasMatch()) {
        const int month = QStringLiteral("123456789OND").indexOf(m.captured(3)) + 1;
        if (const QDate day(2000 + m.captured(2).toInt(), month, m.captured(4).toInt()); day.isValid())
            return named(m.captured(1), day, m.captured(5).toDouble(), m.captured(6));
    }
    // "NIFTY 27 JAN 26 25000 CALL"
    static const QRegularExpression kSpoken(QStringLiteral(
        "^([A-Z&-]+) (\\d{1,2}) ?([A-Z]{3}) ?(\\d{4}|\\d{2}) (?:(\\d+(?:\\.\\d+)?) ?(CE|PE|CALL|PUT)|FUT.*)$"));
    if (const auto m = kSpoken.match(name); m.hasMatch()) {
        if (const QDate day(full_year(m.captured(4).toInt()), month_of(m.captured(3)), m.captured(2).toInt());
            day.isValid())
            return named(m.captured(1), day, m.captured(5).toDouble(), contract_kind(m.captured(6)));
    }
    return trading::norm::strip_eq_suffix(name);
}

// ── A file ───────────────────────────────────────────────────────────────────

class Reader {
  public:
    Reader(const TextRows& rows, const ImportSettings& settings) : rows_(rows), settings_(settings) {}

    ImportPreview run() {
        if (!find_header()) {
            out_.problem =
                JournalText::tr("No row with column names was found. The file needs columns for the symbol, the "
                                "quantity, the price, the side and the date.");
            return out_;
        }
        decide_sides();
        for (int role = 0; role < kRoles; ++role) {
            const QString name = QString::fromLatin1(kNames[role].key);
            if (column_[role] >= 0)
                out_.columns.append({name, rows_[header_][column_[role]].trimmed()});
            else if (role == kSide && side_by_sign_)
                out_.columns.append({name, rows_[header_][column_[kQuantity]].trimmed() + QStringLiteral(" (+/-)")});
        }
        decide_date_order();
        for (int row = header_ + 1; row < rows_.size(); ++row) {
            const QVector<QString>& cells = rows_[row];
            if (std::all_of(cells.cbegin(), cells.cend(), [](const QString& c) { return c.trimmed().isEmpty(); }))
                continue;
            Fill fill;
            const QString reason = read(row, fill);
            if (reason.isEmpty())
                out_.fills.append(fill);
            else
                out_.skipped.append({row + 1, reason, line_text(cells)});
        }
        out_.repeated = assign_keys(out_.fills);
        out_.without_time = static_cast<int>(
            std::count_if(out_.fills.cbegin(), out_.fills.cend(), [](const Fill& f) { return !f.time_known; }));
        if (out_.fills.isEmpty())
            out_.problem =
                JournalText::tr("The file has the columns of a trade history, but none of its rows is a trade.");
        return out_;
    }

  private:
    QString cell(int row, Role role) const {
        const int column = column_[role];
        return column >= 0 && column < rows_[row].size() ? rows_[row][column].trimmed() : QString();
    }

    static QString line_text(const QVector<QString>& cells) {
        QStringList filled;
        for (const QString& c : cells) {
            if (!c.trimmed().isEmpty())
                filled.append(c.trimmed());
        }
        const QString line = filled.join(QStringLiteral(" | "));
        return line.size() > 160 ? line.left(159) + QChar(0x2026) : line;
    }

    bool find_header() {
        constexpr int kSearched = 60; // reports begin with the client's name, the period, …
        for (int row = 0; row < std::min<qsizetype>(rows_.size(), kSearched); ++row) {
            QHash<QString, QVector<int>> headers;
            for (int c = 0; c < rows_[row].size(); ++c)
                headers[plain_header(rows_[row][c])].append(c);
            header_ = row;
            for (int role = 0; role < kRoles; ++role)
                column_[role] = pick(headers, static_cast<Role>(role));
            if (column_[kSymbol] >= 0 && column_[kQuantity] >= 0 && column_[kDate] >= 0 &&
                (column_[kPrice] >= 0 || column_[kValue] >= 0)) {
                for (const auto word : QLatin1String(kNames[kSide].headers).tokenize(QLatin1Char(' ')))
                    side_is_named_ = side_is_named_ || headers.contains(QString(word));
                return true;
            }
        }
        return false;
    }

    int pick(const QHash<QString, QVector<int>>& headers, Role role) const {
        for (const auto word : QLatin1String(kNames[role].headers).tokenize(QLatin1Char(' '))) {
            for (const int column : headers.value(QString(word))) {
                if (fits(column, role))
                    return column;
            }
        }
        return -1;
    }

    /// Is the content below this header what the role needs? "Type" is the side with one broker and
    /// "LIMIT" with another.
    bool fits(int column, Role role) const {
        int filled = 0;
        int good = 0;
        for (int row = header_ + 1; row < std::min<qsizetype>(rows_.size(), header_ + 51); ++row) {
            const QString c = column < rows_[row].size() ? rows_[row][column].trimmed() : QString();
            if (c.isEmpty())
                continue;
            ++filled;
            switch (role) {
                case kSide:
                    good += is_buy(c).has_value();
                    break;
                case kQuantity:
                case kPrice:
                case kValue:
                case kCharges:
                case kStrike:
                case kMultiplier:
                    good += number(c).has_value();
                    break;
                case kDate:
                    good += moment(c, true).date.isValid() || moment(c, false).date.isValid();
                    break;
                case kTime:
                    good += moment(c, true).time.isValid() || moment(c, false).time.isValid();
                    break;
                default:
                    ++good;
            }
        }
        return filled > 0 && good * 2 >= filled;
    }

    /// Without a column for the side the sign of the size tells it. A column whose words are not
    /// understood is not the same: then every sale would be taken for a purchase.
    void decide_sides() {
        if (column_[kSide] >= 0)
            return;
        side_by_sign_ = !side_is_named_;
        for (int row = header_ + 1; row < rows_.size() && !side_by_sign_; ++row)
            side_by_sign_ = number(cell(row, kQuantity)).value_or(0) < 0;
    }

    void decide_date_order() {
        bool day = false;
        bool month = false;
        bool any = false;
        for (const Role role : {kDate, kTime}) {
            for (int row = header_ + 1; row < rows_.size(); ++row) {
                const auto m = two_way_date().match(cell(row, role));
                if (!m.hasMatch())
                    continue;
                any = true;
                day = day || m.captured(1).toInt() > 12;
                month = month || m.captured(2).toInt() > 12;
            }
        }
        out_.dates_ambiguous = any && day == month;
        if (settings_.dates != DateOrder::Detect)
            out_.day_first = settings_.dates == DateOrder::DayFirst;
        else
            out_.day_first = day != month ? day : settings_.day_first;
    }

    /// The reason why the row is no trade; empty = `fill` is one.
    QString read(int row, Fill& fill) const {
        if (const QString status = cell(row, kStatus).toLower(); !status.isEmpty()) {
            const auto is = [&status](const char* word) { return status.contains(QLatin1String(word)); };
            if (is("cancel") || is("reject") || is("pending") || is("open") || is("expired") || is("fail") ||
                !(is("complete") || is("execut") || is("fill") || is("trade") || is("success") || is("settle")))
                return JournalText::tr("not carried out: %1").arg(cell(row, kStatus));
        }
        const std::optional<double> quantity = number(cell(row, kQuantity));
        if (!quantity || *quantity == 0)
            return JournalText::tr("no quantity");
        std::optional<bool> buy = is_buy(cell(row, kSide));
        if (!buy && side_by_sign_)
            buy = *quantity > 0;
        if (!buy)
            return JournalText::tr("neither a purchase nor a sale");
        std::optional<double> price = number(cell(row, kPrice));
        if (!price) {
            if (const auto value = number(cell(row, kValue)))
                price = std::abs(*value / *quantity);
        }
        if (!price || *price < 0)
            return JournalText::tr("no price");

        const QDate expiry = moment(cell(row, kExpiry), true).date;
        QString kind = contract_kind(cell(row, kOptionType));
        if (kind.isEmpty())
            kind = contract_kind(cell(row, kSegment));
        fill.symbol = app_symbol(cell(row, kSymbol), expiry, number(cell(row, kStrike)), kind);
        if (fill.symbol.isEmpty())
            return JournalText::tr("no symbol");
        fill.exchange = exchange_name(cell(row, kExchange), cell(row, kSegment), fill.symbol, settings_.exchange);

        Moment when = moment(cell(row, kTime), out_.day_first);
        if (const Moment day = moment(cell(row, kDate), out_.day_first); !when.date.isValid()) {
            when.date = day.date;
            if (!when.time.isValid()) {
                when.time = day.time;
                when.utc_offset_s = day.utc_offset_s;
            }
        }
        if (!when.date.isValid())
            return JournalText::tr("no date");
        const bool utc_column =
            plain_header(rows_[header_][column_[kDate]]).endsWith(QLatin1String("utc")) ||
            (column_[kTime] >= 0 && plain_header(rows_[header_][column_[kTime]]).endsWith(QLatin1String("utc")));
        const QTime clock = when.time.isValid() ? when.time : QTime(0, 0);
        // The exchange's clock on that day; noon keeps clear of the hour at which clocks change.
        const qint64 noon = QDateTime(when.date, QTime(12, 0), QTimeZone::utc()).toMSecsSinceEpoch();
        fill.utc_offset_s = clock_offset_s(fill.exchange, noon, settings_.utc_offset_s);
        const int written_on = when.utc_offset_s.value_or(utc_column ? 0 : fill.utc_offset_s);
        fill.time_ms = QDateTime(when.date, clock, QTimeZone::fromSecondsAheadOfUtc(written_on)).toMSecsSinceEpoch();
        fill.time_known = when.time.isValid();

        fill.account_id = settings_.owner.account_id;
        fill.account_name = settings_.owner.account_name;
        fill.broker_id = settings_.owner.broker_id;
        fill.paper = settings_.owner.paper;
        fill.source = settings_.source;
        fill.fill_id = cell(row, kFillId);
        fill.order_id = cell(row, kOrderId);
        fill.buy = *buy;
        fill.quantity = std::abs(*quantity);
        fill.price = *price;
        fill.currency = cell(row, kCurrency).toUpper();
        if (const QString product = cell(row, kProduct); !product.isEmpty())
            fill.product =
                QString::fromLatin1(trading::product_to_broker_str(trading::product_from_broker_str(product)));
        // Brokers differ in whether they write lots or units of a commodity: its size stays open.
        complete_money(fill, settings_.owner.currency, 0);
        if (const auto size = number(cell(row, kMultiplier)); size && *size > 0)
            fill.multiplier = *size;
        // In India the commission is only a part of what an order costs.
        const QString header = column_[kCharges] >= 0 ? plain_header(rows_[header_][column_[kCharges]]) : QString();
        const bool all_of_it = !trading::charges::is_indian_exchange(fill.exchange) ||
                               header == QLatin1String("charges") || header == QLatin1String("totalcharges");
        if (const auto charged = number(cell(row, kCharges)); charged && all_of_it)
            fill.charges = std::abs(*charged);
        return {};
    }

    const TextRows& rows_;
    const ImportSettings& settings_;
    ImportPreview out_;
    int header_ = -1;
    std::array<int, kRoles> column_{};
    bool side_is_named_ = false;
    bool side_by_sign_ = false;
};

QString plain(double value) {
    return std::isfinite(value) ? QString::number(value, 'g', QLocale::FloatingPointShortest) : QString();
}

QString amount(double value) {
    return std::isfinite(value) ? QString::number(value, 'f', 2) : QString();
}

QDateTime on_clock(qint64 time_ms, int utc_offset_s) {
    return QDateTime::fromMSecsSinceEpoch(time_ms, QTimeZone::fromSecondsAheadOfUtc(utc_offset_s));
}

} // namespace jfi_detail

ImportPreview read_trade_history(const TextRows& rows, const ImportSettings& settings) {
    return jfi_detail::Reader(rows, settings).run();
}

JournalTable fills_table(const QVector<Fill>& fills, const QVector<FillCost>& costs) {
    using namespace jfi_detail;
    JournalTable out;
    // English and in this order whatever the terminal's language: the names are what reads it back.
    out.headers = {QStringLiteral("Trade date"), QStringLiteral("Trade time"), QStringLiteral("Account"),
                   QStringLiteral("Symbol"),     QStringLiteral("Exchange"),   QStringLiteral("Product"),
                   QStringLiteral("Side"),       QStringLiteral("Quantity"),   QStringLiteral("Price"),
                   QStringLiteral("Multiplier"), QStringLiteral("Currency"),   QStringLiteral("Charges"),
                   QStringLiteral("Estimate"),   QStringLiteral("Trade ID"),   QStringLiteral("Order ID"),
                   QStringLiteral("Clock"),      QStringLiteral("Recorded by")};
    out.rows.reserve(fills.size());
    for (int i = 0; i < fills.size(); ++i) {
        const Fill& f = fills[i];
        const FillCost cost = costs.value(i);
        const QDateTime time = on_clock(f.time_ms, f.utc_offset_s);
        const bool estimated = cost.kind == FillCost::Kind::Estimated;
        out.rows.append(
            {time.date().toString(Qt::ISODate), f.time_known ? time.toString(QStringLiteral("HH:mm:ss")) : QString(),
             f.account_name, f.symbol, f.exchange, f.product, f.buy ? QStringLiteral("buy") : QStringLiteral("sell"),
             plain(f.quantity), plain(f.price), f.multiplier > 0 ? plain(f.multiplier) : QString(), f.currency,
             f.charges ? plain(*f.charges) : QString(), estimated ? amount(cost.total) : QString(), f.fill_id,
             f.order_id, time.timeZone().displayName(time, QTimeZone::OffsetName), f.source});
    }
    return out;
}

JournalTable trades_table(const QVector<Trade>& trades) {
    using namespace jfi_detail;
    JournalTable out;
    out.headers = {QStringLiteral("Account"),       QStringLiteral("Symbol"),
                   QStringLiteral("Exchange"),      QStringLiteral("Product"),
                   QStringLiteral("Direction"),     QStringLiteral("State"),
                   QStringLiteral("Opened"),        QStringLiteral("Closed"),
                   QStringLiteral("Largest size"),  QStringLiteral("Open size"),
                   QStringLiteral("Average entry"), QStringLiteral("Average exit"),
                   QStringLiteral("Currency"),      QStringLiteral("Gross"),
                   QStringLiteral("Charges"),       QStringLiteral("Charges basis"),
                   QStringLiteral("Net"),           QStringLiteral("Slippage"),
                   QStringLiteral("Executions"),    QStringLiteral("Executions measured"),
                   QStringLiteral("Setup"),         QStringLiteral("Tags"),
                   QStringLiteral("Planned stop"),  QStringLiteral("Planned target"),
                   QStringLiteral("R multiple"),    QStringLiteral("Rating"),
                   QStringLiteral("Notes")};
    out.rows.reserve(trades.size());
    for (const Trade& t : trades) {
        const auto time = [&t](qint64 ms) {
            const QDateTime at = on_clock(ms, t.utc_offset_s);
            return ms <= 0         ? QString()
                   : t.times_known ? at.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
                                   : at.date().toString(Qt::ISODate);
        };
        const QString state = t.state == TradeState::Open     ? QStringLiteral("open")
                              : t.state == TradeState::Closed ? QStringLiteral("closed")
                                                              : QStringLiteral("entry not known");
        const QString basis = t.charges_missing     ? QStringLiteral("incomplete")
                              : t.charges_estimated ? QStringLiteral("estimated")
                                                    : QStringLiteral("reported");
        out.rows.append({t.account_name,
                         t.symbol,
                         t.exchange,
                         t.product ? QString::fromLatin1(trading::product_to_broker_str(*t.product)) : QString(),
                         t.is_long ? QStringLiteral("long") : QStringLiteral("short"),
                         state,
                         time(t.opened_ms),
                         time(t.closed_ms),
                         plain(t.max_quantity),
                         t.open_quantity > 0 ? plain(t.open_quantity) : QString(),
                         plain(t.avg_entry),
                         plain(t.avg_exit),
                         t.currency,
                         amount(t.gross),
                         amount(t.charges),
                         basis,
                         amount(t.net),
                         amount(t.slippage),
                         QString::number(t.legs.size()),
                         QString::number(t.slippage_fills),
                         t.note.setup,
                         t.note.tags.join(QLatin1Char(' ')),
                         t.note.stop ? plain(*t.note.stop) : QString(),
                         t.note.target ? plain(*t.note.target) : QString(),
                         t.r_multiple ? QString::number(*t.r_multiple, 'f', 2) : QString(),
                         t.note.rating > 0 ? QString::number(t.note.rating) : QString(),
                         t.note.text});
    }
    return out;
}

} // namespace fincept::services::journal
