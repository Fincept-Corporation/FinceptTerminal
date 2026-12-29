#pragma once
// QuantLibMarketText.h — what a field of the request says about a value that came from the market
// (services/quantlib/QuantLibMarketFields.h).

#include "services/quantlib/QuantLibMarketFields.h"
#include "ui/formatting/DateFormat.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QString>

namespace fincept::screens {

/// The short note beside a filled field.
inline QString mark_hint(const services::MarketMark& m, const QDateTime& now) {
    namespace fmt = fincept::ui::formatting;
    using services::MarketRole;
    const auto tr = [](const char* text) { return QCoreApplication::translate("QuantLibMarket", text); };
    switch (m.role) {
        case MarketRole::Spot: {
            const QDateTime at = QDateTime::fromString(m.as_of, Qt::ISODate).toLocalTime();
            if (!at.isValid())
                return m.symbol;
            return m.symbol + QStringLiteral(" · ") +
                   (at.date() == now.toLocalTime().date() ? fmt::time(at) : fmt::date(at));
        }
        case MarketRole::Moved:
            return tr(QT_TRANSLATE_NOOP("QuantLibMarket", "moved with the spot"));
        case MarketRole::Volatility:
            return tr(QT_TRANSLATE_NOOP("QuantLibMarket", "%1 · realised")).arg(m.symbol);
        case MarketRole::Rate:
        case MarketRole::ForeignRate:
            return m.check ? tr(QT_TRANSLATE_NOOP("QuantLibMarket", "stored value: check it"))
                           : tr(QT_TRANSLATE_NOOP("QuantLibMarket", "10-year yield"));
        case MarketRole::OptionPrice:
            break;
    }
    return tr(QT_TRANSLATE_NOOP("QuantLibMarket", "type the option's price"));
}

/// All that is known about it, for the tooltip.
inline QString mark_tip(const services::MarketMark& m) {
    using services::MarketRole;
    const auto tr = [](const char* text) { return QCoreApplication::translate("QuantLibMarket", text); };
    const QString own = tr(QT_TRANSLATE_NOOP("QuantLibMarket", "Type over it to use your own value."));
    QString what;
    switch (m.role) {
        case MarketRole::Spot: {
            const QDateTime at = QDateTime::fromString(m.as_of, Qt::ISODate).toLocalTime();
            what = tr(QT_TRANSLATE_NOOP("QuantLibMarket", "Last price of %1 in %2, %3."))
                       .arg(m.symbol, m.source.isEmpty() ? QStringLiteral("—") : m.source,
                            at.isValid() ? ui::formatting::date_time(at) : QStringLiteral("—"));
            break;
        }
        case MarketRole::Moved:
            what = tr(QT_TRANSLATE_NOOP("QuantLibMarket",
                                        "As far from the price of %1 as the example is from its spot, rounded."))
                       .arg(m.symbol);
            break;
        case MarketRole::Volatility:
            what = tr(QT_TRANSLATE_NOOP("QuantLibMarket",
                                        "How much %1 moved over its last %2 daily closes, per year. The volatility "
                                        "its options are traded at can be another one."))
                       .arg(m.symbol)
                       .arg(m.moves);
            break;
        case MarketRole::Rate:
        case MarketRole::ForeignRate:
            what = tr(QT_TRANSLATE_NOOP("QuantLibMarket",
                                        "%1, %2. An option with less time left is usually priced with a shorter rate."))
                       .arg(m.source, m.as_of);
            break;
        case MarketRole::OptionPrice:
            return tr(QT_TRANSLATE_NOOP("QuantLibMarket",
                                        "The price the option is traded at. It is not part of the quote of %1."))
                .arg(m.symbol);
    }
    return what + QLatin1Char('\n') + own;
}

} // namespace fincept::screens
