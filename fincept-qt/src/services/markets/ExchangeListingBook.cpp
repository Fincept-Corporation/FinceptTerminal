#include "services/markets/ExchangeListingBook.h"

#include "core/instrument/SymbolInput.h"
#include "services/markets/HanSimplified.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <tuple>

namespace fincept::services {

namespace {

/// Letters that Unicode does not take apart into a plain letter and an accent.
QChar elb_plain_letter(QChar c) {
    switch (c.unicode()) {
        case 0x0131: // dotless i
            return QLatin1Char('i');
        case 0x0111: // d with stroke
            return QLatin1Char('d');
        case 0x0142: // l with stroke
            return QLatin1Char('l');
        case 0x00F8: // o with stroke
            return QLatin1Char('o');
        default:
            return han_simplified(c);
    }
}

std::optional<bool> elb_flag(const QJsonValue& v) {
    if (v.isBool())
        return v.toBool();
    if (v.isDouble())
        return v.toDouble() != 0;
    return std::nullopt;
}

/// What was typed, in the forms a row is compared with.
struct ElbQuery {
    QString typed;  // upper case: "0700.HK"
    QString code;   // without the suffix: "0700"
    QString suffix; // ".HK", or empty
    QString number; // a code of digits only, without leading zeros: "700"; else like `code`
    QString name;
};

ElbQuery elb_query(const QString& text) {
    ElbQuery q;
    q.typed = text.normalized(QString::NormalizationForm_KC).simplified().toUpper();
    const auto dot = q.typed.lastIndexOf(QLatin1Char('.'));
    q.code = dot > 0 ? q.typed.left(dot) : q.typed;
    q.suffix = q.typed.mid(q.code.size());
    q.number = q.code;
    if (std::all_of(q.code.cbegin(), q.code.cend(), [](QChar c) { return c.isDigit(); }))
        while (q.number.size() > 1 && q.number.startsWith(QLatin1Char('0')))
            q.number.remove(0, 1);
    q.name = fold_listing_name(text);
    return q;
}

std::optional<ListingHit::Match> elb_match_code(const ExchangeListing& row, const ElbQuery& q) {
    using Match = ListingHit::Match;
    if (q.typed == row.symbol || q.typed == row.code || q.typed == row.isin)
        return Match::Code;
    const auto dot = row.symbol.lastIndexOf(QLatin1Char('.'));
    const QStringView base = QStringView(row.symbol).left(dot > 0 ? dot : row.symbol.size());
    if (q.suffix.isEmpty() || QStringView(row.symbol).mid(base.size()) == q.suffix)
        if (q.code == base || q.code == row.code || q.number == row.code)
            return Match::Code;
    if (row.code.startsWith(q.typed) || row.symbol.startsWith(q.typed))
        return Match::Start;
    return std::nullopt;
}

std::optional<ListingHit::Match> elb_match_name(const QString& name, const QString& typed) {
    using Match = ListingHit::Match;
    const auto at = name.indexOf(typed);
    if (at < 0)
        return std::nullopt;
    if (at == 0)
        return name.size() == typed.size() ? Match::Name : Match::Start;
    return name.contains(QLatin1Char(' ') + typed) ? Match::WordStart : Match::Inside;
}

} // namespace

QString fold_listing_name(const QString& text) {
    QString out = core::instrument::normalize_name(text);
    for (QChar& c : out)
        c = elb_plain_letter(c);
    return out;
}

core::market::Listing ExchangeListing::rules() const {
    using Kind = core::market::Listing::Kind;
    core::market::Listing l;
    l.symbol = symbol;
    if (kind == QLatin1String("fund"))
        l.kind = Kind::Fund;
    else if (kind == QLatin1String("share") || kind == QLatin1String("preferred") || kind == QLatin1String("receipt") ||
             kind == QLatin1String("reit"))
        l.kind = Kind::Share;
    l.lot = lot;
    l.price_step = step;
    l.taxed = stamp;
    return l;
}

QString ListingHit::name() const {
    return (local_name && !listing.name_local.isEmpty()) || listing.name.isEmpty() ? listing.name_local : listing.name;
}

const ExchangeListing* ExchangeListingBook::find(const QString& symbol) const {
    const auto it = by_symbol_.constFind(symbol.trimmed().toUpper());
    return it == by_symbol_.cend() ? nullptr : &rows_.at(*it);
}

ExchangeListingBookPtr ExchangeListingBook::read(const QByteArray& json, QString* error) {
    const QJsonObject answer = QJsonDocument::fromJson(json).object();
    const QJsonArray rows = answer.value(QLatin1String("rows")).toArray();
    QHash<QString, int> column;
    const QJsonArray names = answer.value(QLatin1String("columns")).toArray();
    for (int i = 0; i < names.size(); ++i)
        column.insert(names.at(i).toString(), i);

    auto book = std::make_shared<ExchangeListingBook>();
    book->rows_.reserve(rows.size());
    book->folded_.reserve(rows.size());
    book->by_symbol_.reserve(rows.size());
    for (const QJsonValue& v : rows) {
        const QJsonArray cells = v.toArray();
        const auto cell = [&](const char* name) { return cells.at(column.value(QLatin1String(name), -1)); };
        ExchangeListing l;
        l.symbol = cell("symbol").toString().trimmed().toUpper();
        if (l.symbol.isEmpty() || book->by_symbol_.contains(l.symbol))
            continue;
        l.code = cell("code").toString().trimmed().toUpper();
        l.name = cell("name").toString().trimmed();
        l.name_local = cell("name_local").toString().trimmed();
        l.kind = cell("kind").toString();
        l.isin = cell("isin").toString().trimmed().toUpper();
        l.currency = cell("currency").toString();
        l.sector = cell("sector").toString();
        l.lot = std::max(0.0, cell("lot").toDouble());
        l.step = std::max(0.0, cell("step").toDouble());
        l.stamp = elb_flag(cell("stamp"));
        l.short_sale = elb_flag(cell("short"));
        book->by_symbol_.insert(l.symbol, static_cast<int>(book->rows_.size()));
        book->folded_.append({fold_listing_name(l.name), fold_listing_name(l.name_local)});
        book->rows_.append(std::move(l));
    }
    if (!answer.value(QLatin1String("ok")).toBool() || book->rows_.isEmpty()) {
        if (error)
            *error = answer.value(QLatin1String("message")).toString();
        return nullptr;
    }
    book->venue = answer.value(QLatin1String("venue")).toString();
    book->as_of = QDate::fromString(answer.value(QLatin1String("as_of")).toString().left(10), Qt::ISODate);
    book->fetched_at = QDateTime::fromString(answer.value(QLatin1String("fetched_at")).toString(), Qt::ISODate);
    book->source = answer.value(QLatin1String("source")).toString();
    book->source_url = answer.value(QLatin1String("source_url")).toString();
    book->stale = answer.value(QLatin1String("stale")).toBool();
    for (const QJsonValue& note : answer.value(QLatin1String("notes")).toArray())
        book->notes.append(note.toString());
    return book;
}

QVector<ListingHit> search_listings(const QVector<ExchangeListingBookPtr>& books, const QString& text, int limit,
                                    const QStringList& well_known) {
    const ElbQuery q = elb_query(text);
    if (q.typed.isEmpty() || limit <= 0)
        return {};

    struct Found {
        std::tuple<int, int, int, qsizetype, QString> order; // match, how well known, no share, length, symbol
        const ExchangeListing* row = nullptr;
        bool local_name = false;
    };
    QVector<Found> found;
    for (const ExchangeListingBookPtr& book : books) {
        for (qsizetype i = 0; i < book->rows_.size(); ++i) {
            const ExchangeListing& row = book->rows_.at(i);
            const ExchangeListingBook::Folded& folded = book->folded_.at(i);
            std::optional<ListingHit::Match> best = elb_match_code(row, q);
            bool local_name = false;
            if (best != ListingHit::Match::Code && !q.name.isEmpty()) {
                if (const auto m = elb_match_name(folded.name, q.name); m && (!best || *m < *best))
                    best = m;
                if (const auto m = elb_match_name(folded.local, q.name); m && (!best || *m < *best)) {
                    best = m;
                    local_name = true;
                }
            }
            if (!best)
                continue;
            const auto known = well_known.indexOf(row.symbol);
            const QString& name = local_name || folded.name.isEmpty() ? folded.local : folded.name;
            found.append(
                {{static_cast<int>(*best), known < 0 ? static_cast<int>(well_known.size()) : static_cast<int>(known),
                  row.kind == QLatin1String("share") ? 0 : 1, name.size(), row.symbol},
                 &row,
                 local_name});
        }
    }
    const auto end = found.begin() + std::min<qsizetype>(limit, found.size());
    std::partial_sort(found.begin(), end, found.end(),
                      [](const Found& a, const Found& b) { return a.order < b.order; });
    QVector<ListingHit> out;
    out.reserve(end - found.begin());
    for (auto it = found.begin(); it != end; ++it)
        out.append({*it->row, static_cast<ListingHit::Match>(std::get<0>(it->order)), it->local_name});
    return out;
}

} // namespace fincept::services
