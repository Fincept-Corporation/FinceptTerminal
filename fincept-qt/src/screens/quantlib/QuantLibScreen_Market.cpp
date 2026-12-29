// src/screens/quantlib/QuantLibScreen_Market.cpp
//
// Market values in the request: the price of a symbol, how much it moved and the interest rate of its
// currency, for the endpoints that price a single asset (QuantLibMarketFields.h). The symbol is the one the
// user looked at last anywhere in the terminal, or the one picked here. The example's made-up numbers give way
// to them on their own; what the user typed or ran before is only replaced by the FILL button.
#include "core/market/MarketProfile.h"
#include "core/symbol/SymbolContext.h"
#include "screens/quantlib/QuantLibParamForm.h"
#include "screens/quantlib/QuantLibResultView.h"
#include "screens/quantlib/QuantLibScreen.h"
#include "services/quantlib/QuantLibClient.h"
#include "services/quantlib/QuantLibMarketData.h"
#include "ui/widgets/symbol/SymbolSearchBox.h"

#include <QHBoxLayout>
#include <QJsonDocument>
#include <QVBoxLayout>

#include <utility>

namespace fincept::screens {

QWidget* QuantLibScreen::create_market_row() {
    market_row_ = new QWidget(this);
    auto* column = new QVBoxLayout(market_row_);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(6);
    market_title_ = new QLabel(market_row_);
    market_title_->setObjectName("qlLabel");
    column->addWidget(market_title_);

    auto* line = new QHBoxLayout;
    line->setSpacing(6);
    market_box_ = new ui::SymbolSearchBox(market_row_);
    market_box_->set_clear_on_pick(false);
    market_box_->set_compact(true);
    connect(market_box_, &ui::SymbolSearchBox::instrument_picked, this,
            [this](const core::instrument::Instrument& picked) {
                if (picked.symbol.isEmpty())
                    return;
                market_symbol_ = picked.symbol;
                market_symbol_own_ = true;
                fill_from_market(/*by_user=*/true);
            });
    line->addWidget(market_box_, 1);
    market_btn_ = new QPushButton(market_row_);
    market_btn_->setObjectName("qlFormBtn");
    market_btn_->setCursor(Qt::PointingHandCursor);
    connect(market_btn_, &QPushButton::clicked, this, [this]() { fill_from_market(/*by_user=*/true); });
    line->addWidget(market_btn_);
    column->addLayout(line);

    market_note_ = new QLabel(market_row_);
    market_note_->setObjectName("qlFieldHint");
    market_note_->setWordWrap(true);
    column->addWidget(market_note_);

    follow_symbol(SymbolContext::instance().active());
    connect(&SymbolContext::instance(), &SymbolContext::active_symbol_changed, this,
            [this](const SymbolRef& ref, QObject*) { follow_symbol(ref); });
    retranslate_market_row();
    return market_row_;
}

void QuantLibScreen::retranslate_market_row() {
    market_title_->setText(tr("MARKET VALUES"));
    market_box_->set_placeholder(tr("Symbol (e.g. %1)").arg(core::market::symbol_hint(1)));
    market_btn_->setText(tr("FILL"));
    market_btn_->setToolTip(tr("Put the last price of the symbol, its realised volatility and the interest rate of its "
                               "currency into the request. Every value can be changed afterwards."));
    market_btn_->setAccessibleName(tr("Fill the request from the market"));
    if (market_symbol_.isEmpty())
        market_note_->setText(tr("Pick a symbol: its price, volatility and interest rate fill the request."));
}

void QuantLibScreen::follow_symbol(const SymbolRef& ref) {
    if (market_symbol_own_ || !ref.is_valid())
        return;
    const QString key = ref.yahoo.trimmed().isEmpty() ? ref.symbol : ref.yahoo;
    if (key == market_symbol_)
        return;
    market_symbol_ = key;
    market_box_->set_text(key);
    market_btn_->setEnabled(true);
    if (isVisible())
        fill_from_market(/*by_user=*/false);
}

QVector<services::MarketField> QuantLibScreen::market_fields_of(const QString& endpoint) const {
    return services::market_fields(endpoint,
                                   QJsonDocument::fromJson(endpoint_examples().value(endpoint).toUtf8()).object());
}

void QuantLibScreen::update_market_row() {
    const bool has_fields = !market_fields_of(current_endpoint()).isEmpty();
    market_row_->setVisible(has_fields);
    market_btn_->setEnabled(!market_symbol_.isEmpty());
    if (has_fields && !market_symbol_.isEmpty())
        market_note_->setText(param_form_->marks().isEmpty()
                                  ? QString()
                                  : tr("The marked values came from the market, the others are yours."));
}

void QuantLibScreen::fill_from_market(bool by_user) {
    const QString endpoint = current_endpoint();
    const QVector<services::MarketField> fields = market_fields_of(endpoint);
    if (fields.isEmpty() || market_symbol_.isEmpty())
        return;
    if (!by_user) {
        // In place of the example only. Where the option's own price is needed too, the rest of the example
        // would not fit it any more: that takes the user.
        if (last_bodies_.contains(endpoint) || param_form_->edited(fields) ||
            services::has_role(fields, services::MarketRole::OptionPrice))
            return;
        if (market_filled_ == endpoint + QLatin1Char('\n') + market_symbol_)
            return; // it has them already
    }
    market_filled_ = endpoint + QLatin1Char('\n') + market_symbol_;
    if (market_pending_ != endpoint)
        run_when_filled_ = false; // that was another endpoint's
    market_pending_ = endpoint;
    market_note_->setText(tr("Reading %1…").arg(market_symbol_));
    const quint64 seq = ++market_seq_;
    services::load_market_inputs(market_symbol_, fields, this,
                                 [this, endpoint, seq, by_user](const services::MarketInputs& in) {
                                     if (seq == market_seq_) // else: asked again since
                                         on_market_inputs(endpoint, in, by_user);
                                 });
}

void QuantLibScreen::on_market_inputs(const QString& endpoint, const services::MarketInputs& in, bool by_user) {
    market_pending_.clear();
    const bool run_waits = std::exchange(run_when_filled_, false);
    if (current_endpoint() != endpoint) {
        market_filled_.clear();
        return;
    }
    const QVector<services::MarketField> fields = market_fields_of(endpoint);
    bool filled = false;
    if (by_user || (!last_bodies_.contains(endpoint) && !param_form_->edited(fields))) {
        const services::MarketFill values = services::fill_market_fields(
            endpoint, QJsonDocument::fromJson(endpoint_examples().value(endpoint).toUtf8()).object(), in);
        QStringList note = values.problems;
        filled = !values.fields.isEmpty() && param_form_->fill(values.fields);
        if (filled)
            note.prepend(tr("Filled from %1. Every value can be changed.").arg(in.symbol));
        else if (!values.fields.isEmpty())
            note.prepend(tr("Fix the JSON first: it is not valid."));
        market_note_->setText(note.join(QLatin1Char(' ')));
    } else {
        market_note_->clear(); // the user was faster
    }

    if (run_waits) {
        start_default_run();
        return;
    }
    if (!filled || !isVisible())
        return;
    // The result on show belongs to other inputs: computed again when that costs nothing.
    QJsonObject body;
    const bool complete = param_form_->peek_body(&body);
    if (complete && by_user)
        remember_body(endpoint, body);
    const auto shown = results_.constFind(endpoint);
    if (loading_ || (complete && shown != results_.constEnd() && shown->request == body))
        return;
    if (complete && can_auto_run(endpoint)) {
        if (shown != results_.constEnd())
            result_view_->set_refreshing(true);
        auto_endpoint_ = endpoint;
        auto_timer_->start(); // debounced: the user may only be passing through the list
    } else if (shown == results_.constEnd() && !failures_.contains(endpoint)) {
        show_preview_for(endpoint);
    }
}

} // namespace fincept::screens
