#include "screens/dashboard/widgets/CurrencyStrengthWidget.h"

#include "core/market/MarketProfile.h"
#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "screens/dashboard/widgets/CurrencyStrengthView.h"
#include "services/markets/FxRateService.h"
#include "services/markets/MarketDataService.h"
#include "ui/theme/Theme.h"

#include <limits>

namespace fincept::screens::widgets {

using fincept::services::FxRateService;
using fincept::services::MarketDataService;

CurrencyStrengthWidget::CurrencyStrengthWidget(QWidget* parent)
    : BaseWidget(tr("CURRENCY STRENGTH"), parent, ui::colors::INFO()) {
    view_ = new CurrencyStrengthView(this);
    content_layout()->addWidget(view_, 1);
    connect(this, &BaseWidget::refresh_requested, this, [this]() {
        QStringList topics;
        const QStringList all = currencies();
        for (const QString& c : all) {
            if (const QString leg = FxRateService::usd_leg_symbol(c); !leg.isEmpty())
                topics << MarketDataService::quote_topic(leg);
        }
        datahub::DataHub::instance().request(topics, true);
    });
    connect(&core::market::MarketProfileStore::instance(), &core::market::MarketProfileStore::profile_changed, this,
            [this]() {
                if (isVisible())
                    subscribe_all();
            });
    set_loading(true);
}

/// The set of the FX cross matrix: the region's currency, then the majors.
QStringList CurrencyStrengthWidget::currencies() const {
    QStringList out{core::market::MarketProfileStore::instance().current().base_currency};
    for (const char* c : {"USD", "EUR", "JPY", "GBP", "CNY", "CHF", "CAD", "AUD"}) {
        if (!out.contains(QLatin1String(c)))
            out << QString::fromLatin1(c);
    }
    return out;
}

void CurrencyStrengthWidget::subscribe_all() {
    auto& hub = datahub::DataHub::instance();
    hub.unsubscribe(this);
    const QStringList all = currencies();
    QHash<QString, QString> topic_of;
    QStringList topics;
    for (const QString& c : all) {
        if (const QString leg = FxRateService::usd_leg_symbol(c); !leg.isEmpty()) {
            topic_of.insert(c, MarketDataService::quote_topic(leg));
            topics << topic_of.value(c);
        }
    }
    track_topics(topics, /*drive_loading_overlay=*/true);
    for (auto it = topic_of.cbegin(); it != topic_of.cend(); ++it) {
        const QString code = it.key();
        const QString topic = it.value();
        hub.subscribe(this, topic, [this, code, topic](const QVariant& v) {
            if (!v.canConvert<services::QuoteData>())
                return;
            const auto q = v.value<services::QuoteData>();
            change_.insert(code, q.price > 0 ? q.change_pct : std::numeric_limits<double>::quiet_NaN());
            note_topic_value(topic);
            schedule_render([this]() { render(); });
        });
    }
    hub_active_ = true;
    render();
}

void CurrencyStrengthWidget::render() {
    QVector<QPair<QString, double>> moves;
    const QStringList all = currencies();
    for (const QString& c : all) {
        // The dollar is what every quote is against: it has not moved against itself.
        moves.append({c, c == QLatin1String("USD")
                             ? 0.0
                             : services::move_against_usd(c, FxRateService::usd_leg_symbol(c),
                                                          change_.value(c, std::numeric_limits<double>::quiet_NaN()))});
    }
    view_->set_board(services::currency_board(moves));
}

void CurrencyStrengthWidget::showEvent(QShowEvent* e) {
    BaseWidget::showEvent(e);
    if (!hub_active_)
        subscribe_all();
}

void CurrencyStrengthWidget::hideEvent(QHideEvent* e) {
    BaseWidget::hideEvent(e);
    hub_active_ = false;
}

void CurrencyStrengthWidget::on_topic_errors_changed() {
    schedule_render([this]() { render(); });
}

void CurrencyStrengthWidget::retranslateUi() {
    BaseWidget::retranslateUi();
    set_title(tr("CURRENCY STRENGTH"));
}

} // namespace fincept::screens::widgets
