// src/screens/equity_research/EquityAnalysisTab.cpp
//
// The "Analysis" sub-tab interprets StockInfo into decisions rather than
// listing it (Overview already lists). Layout: a full-width analyst
// price-target gauge (hero) above a 3×2 grid of color-coded verdict cards
// (Valuation, Financial Health, Cash Flow, Profitability, Growth, Risk).
//
// Every rating is computed purely from StockInfo — no extra backend calls.
// The heuristics are absolute screening signals (not sector-adjusted), so
// rationales stay factual. i18n follows the existing pattern: static labels
// register an English source key in i18n_labels_; dynamic verdict/hero text
// is rebuilt via tr() each time on_info_loaded() runs, and retranslateUi()
// replays it on a language change.
#include "screens/equity_research/EquityAnalysisTab.h"

#include "core/i18n/CatalogTexts.h"
#include "screens/equity_research/EquityResearchFormat.h"
#include "services/equity/EquityResearchService.h"
#include "services/equity/LiveQuoteOverlay.h"
#include "services/equity/ProfileReadings.h"
#include "ui/theme/Theme.h"

#include <QCoreApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QPainter>
#include <QPolygonF>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::screens {

// ── AnalysisPriceTargetGauge ───────────────────────────────────────────────────
// Custom-painted low—mean—high track with a clamped "now" marker. No Q_OBJECT
// (no signals/slots) so it needs no moc and is safe in the unity build. Numeric
// labels are drawn directly; the big price / upside / recommendation text lives
// in sibling QLabels owned by the tab.
class AnalysisPriceTargetGauge : public QWidget {
  public:
    explicit AnalysisPriceTargetGauge(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(88);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void set_data(double low, double mean, double high, double price, const QString& cur) {
        low_ = low;
        mean_ = mean;
        high_ = high;
        price_ = price;
        cur_ = cur;
        has_data_ = (low > 0.0 || mean > 0.0 || high > 0.0);
        update();
    }

    void clear_data() {
        has_data_ = false;
        update();
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        if (!has_data_)
            return;

        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const double w = width();
        const double margin = 12.0;
        double x_left = margin;
        double x_right = w - margin;
        if (x_right <= x_left + 1.0) {
            x_left = 2.0;
            x_right = w - 2.0;
        }
        const double y_track = std::round(height() * 0.52);
        const double track_h = 6.0;

        auto x_for = [&](double v) -> double {
            if (high_ <= low_)
                return (x_left + x_right) / 2.0;
            double t = (v - low_) / (high_ - low_);
            t = std::clamp(t, 0.0, 1.0);
            return x_left + (t * (x_right - x_left));
        };

        // Base track.
        QRectF track(x_left, y_track - (track_h / 2.0), x_right - x_left, track_h);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(ui::colors::BORDER_MED()));
        p.drawRoundedRect(track, 3, 3);

        // Filled portion from low → now (visualizes where price sits in range).
        if (price_ > 0.0) {
            double xp = x_for(price_);
            QRectF fill(x_left, y_track - (track_h / 2.0), xp - x_left, track_h);
            p.setBrush(QColor(ui::colors::CYAN()));
            p.drawRoundedRect(fill, 3, 3);
        }

        const QFont small_font = ui::fonts::font(-1);
        p.setFont(small_font);
        const QFontMetrics fm(small_font);
        // Baseline of the labels under the track, clear of it at any font size.
        const double y_below = y_track + std::max(20, 8 + fm.ascent());

        auto money = [&](double v) -> QString { return equity_fmt::price(v, cur_); };

        // Mean tick + label (above the track).
        if (mean_ > 0.0) {
            double xm = x_for(mean_);
            p.setPen(QPen(QColor(ui::colors::AMBER()), 1.5));
            p.drawLine(QPointF(xm, y_track - 9), QPointF(xm, y_track + 9));
            const QString t = QCoreApplication::translate("EquityAnalysisTab", "mean %1").arg(money(mean_));
            double tx = std::clamp(xm - (fm.horizontalAdvance(t) / 2.0), x_left, x_right - fm.horizontalAdvance(t));
            p.setPen(QColor(ui::colors::AMBER()));
            p.drawText(QPointF(tx, y_track - 12), t);
        }

        // Low / high labels (below the track ends).
        p.setPen(QColor(ui::colors::TEXT_TERTIARY()));
        if (low_ > 0.0)
            p.drawText(QPointF(x_left, y_below), QCoreApplication::translate("EquityAnalysisTab", "low %1").arg(money(low_)));
        if (high_ > 0.0) {
            const QString t = QCoreApplication::translate("EquityAnalysisTab", "high %1").arg(money(high_));
            p.drawText(QPointF(x_right - fm.horizontalAdvance(t), y_below), t);
        }

        // "Now" marker: downward triangle sitting on the track.
        if (price_ > 0.0) {
            double xp = x_for(price_);
            QPolygonF tri;
            tri << QPointF(xp - 5, y_track - 10) << QPointF(xp + 5, y_track - 10) << QPointF(xp, y_track - 2);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(ui::colors::TEXT_PRIMARY()));
            p.drawPolygon(tri);
            // Beyond-range hint.
            if (high_ > low_ && (price_ < low_ || price_ > high_)) {
                p.setPen(QColor(ui::colors::WARNING()));
                const QString hint = price_ < low_ ? QStringLiteral("▼") : QStringLiteral("▲");
                p.drawText(QPointF(xp - (fm.horizontalAdvance(hint) / 2.0), y_track - 14), hint);
            }
        }
    }

  private:
    double low_ = 0.0;
    double mean_ = 0.0;
    double high_ = 0.0;
    double price_ = 0.0;
    QString cur_; ///< quote currency code as quoted ("GBp")
    bool has_data_ = false;
};

// ── Panel helper ───────────────────────────────────────────────────────────────
// Class method (not a free function) so it can register the title label with the
// per-instance i18n map. retranslateUi() iterates the map and re-applies tr().

QFrame* EquityAnalysisTab::make_panel_(const char* title_key, const QString& accent_color) {
    auto* f = new QFrame;
    f->setStyleSheet(QString("QFrame { background:%1; border:1px solid %2; border-radius:4px; }")
                         .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
    auto* vl = new QVBoxLayout(f);
    vl->setContentsMargins(18, 16, 18, 18);
    vl->setSpacing(12);

    auto* hdr = new QWidget(nullptr);
    hdr->setStyleSheet(QString("background:transparent; border:0; border-bottom:2px solid %1;").arg(accent_color));
    auto* hl = new QHBoxLayout(hdr);
    hl->setContentsMargins(0, 0, 0, 8);
    hl->setSpacing(8);

    auto* bar = new QFrame;
    bar->setFixedSize(4, 16);
    bar->setStyleSheet(QString("background:%1; border:0; border-radius:0;").arg(accent_color));
    hl->addWidget(bar);

    auto* lbl = new QLabel(tr(title_key));
    lbl->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-1) + "px; font-weight:700; letter-spacing:1px; "
                               "background:transparent; border:0;")
                           .arg(accent_color));
    hl->addWidget(lbl);
    hl->addStretch();
    i18n_labels_.insert(lbl, title_key);

    vl->addWidget(hdr);
    return f;
}

// ── EquityAnalysisTab ───────────────────────────────────────────────────────────

EquityAnalysisTab::EquityAnalysisTab(QWidget* parent) : QWidget(parent) {
    build_ui();
    auto& svc = services::equity::EquityResearchService::instance();
    connect(&svc, &services::equity::EquityResearchService::info_loaded, this, &EquityAnalysisTab::on_info_loaded);
    connect(&svc, &services::equity::EquityResearchService::quote_loaded, this, &EquityAnalysisTab::on_quote_loaded);
    // The overlay was only ever hidden on the success path, so a failed "Info"
    // fetch left "LOADING ANALYSIS…" spinning over the tab forever.
    // Symbol-attributed: a late info failure for the previous symbol must not touch this one.
    connect(&svc, &services::equity::EquityResearchService::load_failed, this,
            [this](const services::equity::LoadFailure& f) {
                if (f.leg != QLatin1String("Info") || f.symbol != current_symbol_)
                    return;
                if (loading_overlay_)
                    loading_overlay_->hide_loading();
                // No fundamentals arrived for this symbol: render the "no data" verdicts rather
                // than leaving the previous symbol's ratings under the new symbol's name.
                if (!info_loaded_ && !current_symbol_.isEmpty()) {
                    services::equity::StockInfo none;
                    none.symbol = current_symbol_;
                    on_info_loaded(none);
                }
            });
}

void EquityAnalysisTab::set_symbol(const QString& symbol) {
    if (symbol == current_symbol_)
        return;
    current_symbol_ = symbol;
    info_loaded_ = false;
    quote_ = {};
    loading_overlay_->show_loading(tr("LOADING ANALYSIS…"));
    // Shown lazily: the info and the quote the header bar already loaded are re-emitted from cache.
    services::equity::EquityResearchService::instance().load_quote_only(symbol);
    services::equity::EquityResearchService::instance().load_info_only(symbol);
}

void EquityAnalysisTab::build_ui() {
    setStyleSheet(QString("background:%1;").arg(ui::colors::BG_BASE()));
    loading_overlay_ = new ui::LoadingOverlay(this);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet("background:transparent; border:0;");

    auto* content = new QWidget(this);
    auto* root = new QVBoxLayout(content);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(10);

    // Hero (full width).
    root->addWidget(build_hero_());

    // Verdict grid: 3 columns × 2 rows.
    auto* grid_host = new QWidget(nullptr);
    grid_host->setStyleSheet("background:transparent;");
    auto* grid = new QGridLayout(grid_host);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(10);

    struct DimSpec {
        Dim dim;
        const char* title;
        QString accent;
    };
    const DimSpec specs[kDimCount] = {
        {kValuation, QT_TR_NOOP("VALUATION"), ui::colors::CYAN()},
        {kHealth, QT_TR_NOOP("FINANCIAL HEALTH"), ui::colors::AMBER()},
        {kCashFlow, QT_TR_NOOP("CASH FLOW"), ui::colors::INFO()},
        {kProfitability, QT_TR_NOOP("PROFITABILITY"), ui::colors::SUCCESS()},
        {kGrowth, QT_TR_NOOP("GROWTH"), ui::colors::legible("#a855f7")},
        {kRisk, QT_TR_NOOP("RISK / SENTIMENT"), ui::colors::WARNING()},
    };

    for (int i = 0; i < kDimCount; ++i) {
        auto* panel = make_panel_(specs[i].title, specs[i].accent);
        cards_[specs[i].dim] = build_verdict_card_(panel, specs[i].title, specs[i].accent);
        grid->addWidget(panel, i / 3, i % 3);
    }
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(2, 1);
    grid->setRowStretch(0, 1);
    grid->setRowStretch(1, 1);

    root->addWidget(grid_host, 1);

    scroll->setWidget(content);
    auto* ol = new QVBoxLayout(this);
    ol->setContentsMargins(0, 0, 0, 0);
    ol->addWidget(scroll);
}

QFrame* EquityAnalysisTab::build_hero_() {
    auto* panel = make_panel_(QT_TR_NOOP("ANALYST PRICE TARGET"), ui::colors::AMBER());
    auto* vl = static_cast<QVBoxLayout*>(panel->layout());

    // Headline row: now-price + upside, with the recommendation badge on the right.
    auto* head = new QWidget(nullptr);
    head->setStyleSheet("background:transparent;");
    auto* hl = new QHBoxLayout(head);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->setSpacing(12);

    auto* left = new QVBoxLayout;
    left->setSpacing(2);
    hero_price_ = new QLabel(QStringLiteral("—"));
    hero_price_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(12) + "px; font-weight:800; "
                                       "background:transparent; border:0;")
                                   .arg(ui::colors::TEXT_PRIMARY()));
    hero_upside_ = new QLabel(QStringLiteral("—"));
    hero_upside_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(1) + "px; font-weight:700;"
                                        "background:transparent; border:0;")
                                    .arg(ui::colors::TEXT_TERTIARY()));
    left->addWidget(hero_price_);
    left->addWidget(hero_upside_);
    hl->addLayout(left);
    hl->addStretch();

    auto* right = new QVBoxLayout;
    right->setSpacing(2);
    hero_reco_ = new QLabel(QStringLiteral("—"));
    hero_reco_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    hero_reco_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(4) + "px; font-weight:800; letter-spacing:1px; "
                                      "background:transparent; border:0;")
                                  .arg(ui::colors::TEXT_PRIMARY()));
    hero_count_ = new QLabel(QString());
    hero_count_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    hero_count_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-1) + "px; font-weight:600; "
                                       "background:transparent; border:0;")
                                   .arg(ui::colors::TEXT_TERTIARY()));
    right->addWidget(hero_reco_);
    right->addWidget(hero_count_);
    hl->addLayout(right);

    vl->addWidget(head);

    gauge_ = new AnalysisPriceTargetGauge;
    vl->addWidget(gauge_);

    // No-coverage fallback (hidden unless there is no analyst data).
    hero_empty_ = new QLabel(tr("No analyst coverage available."));
    hero_empty_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-1) + "px; font-style:italic; "
                                       "background:transparent; border:0;")
                                   .arg(ui::colors::TEXT_TERTIARY()));
    hero_empty_->setVisible(false);
    vl->addWidget(hero_empty_);
    i18n_labels_.insert(hero_empty_, QT_TR_NOOP("No analyst coverage available."));

    return panel;
}

EquityAnalysisTab::VerdictCard EquityAnalysisTab::build_verdict_card_(QWidget* panel, const char* title_key,
                                                                      const QString& /*accent*/) {
    VerdictCard card;
    card.title_key = title_key;
    auto* vl = static_cast<QVBoxLayout*>(panel->layout());

    card.rating = new QLabel(QStringLiteral("—"));
    card.rating->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(12) + "px; font-weight:800; letter-spacing:1px; "
                                       "background:transparent; border:0; padding:2px 0 6px 0;")
                                   .arg(ui::colors::TEXT_TERTIARY()));
    vl->addWidget(card.rating);

    // Metric lines grouped tightly together (their own box) so they read as a
    // block rather than drifting apart at the panel's wider spacing.
    auto* lines_box = new QWidget(nullptr);
    lines_box->setStyleSheet("background:transparent;");
    auto* lines_vl = new QVBoxLayout(lines_box);
    lines_vl->setContentsMargins(0, 0, 0, 0);
    lines_vl->setSpacing(6);
    for (auto& line : card.lines) {
        line = new QLabel(QString());
        line->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(1) + "px; font-weight:600; "
                                    "background:transparent; border:0;")
                                .arg(ui::colors::TEXT_PRIMARY()));
        lines_vl->addWidget(line);
    }
    vl->addWidget(lines_box);

    card.rationale = new QLabel(QString());
    card.rationale->setWordWrap(true);
    card.rationale->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-1) + "px; font-weight:500; line-height:140%; "
                                          "background:transparent; border:0; padding-top:4px;")
                                      .arg(ui::colors::TEXT_SECONDARY()));
    vl->addWidget(card.rationale);

    vl->addStretch();
    return card;
}

// ── Populate ────────────────────────────────────────────────────────────────────

void EquityAnalysisTab::on_info_loaded(services::equity::StockInfo info) {
    if (info.symbol != current_symbol_)
        return;
    cached_info_ = services::equity::with_live_quote(info, quote_);
    info_loaded_ = true;
    loading_overlay_->hide_loading();

    render_priced_();
    apply_verdict_(cards_[kCashFlow], assess_cashflow_(cached_info_));
    apply_verdict_(cards_[kProfitability], assess_profitability_(cached_info_));
    apply_verdict_(cards_[kGrowth], assess_growth_(cached_info_));
}

void EquityAnalysisTab::on_quote_loaded(services::equity::QuoteData quote) {
    if (quote.symbol != current_symbol_ || services::equity::is_older_quote(quote, quote_))
        return;
    quote_ = quote;
    if (!info_loaded_)
        return; // laid over the profile when that lands
    const double before = cached_info_.current_price;
    cached_info_ = services::equity::with_live_quote(cached_info_, quote);
    if (cached_info_.current_price != before)
        render_priced_();
}

/// Everything on the tab that has the price in it: the target gauge, the valuation, a bank's
/// P/B and the place in the 52-week range.
void EquityAnalysisTab::render_priced_() {
    populate_hero_(cached_info_);
    const QString at = equity_fmt::price_time(cached_info_.price_time);
    hero_price_->setToolTip(at.isEmpty() ? QString() : tr("Price of %1").arg(at));
    apply_verdict_(cards_[kValuation], assess_valuation_(cached_info_));
    apply_verdict_(cards_[kHealth], assess_health_(cached_info_));
    apply_verdict_(cards_[kRisk], assess_risk_(cached_info_));
}

void EquityAnalysisTab::populate_hero_(const services::equity::StockInfo& info) {
    const bool has_targets = info.analyst_count > 0 && (info.target_mean > 0.0 || info.target_high > 0.0);

    if (!has_targets) {
        gauge_->clear_data();
        gauge_->setVisible(false);
        hero_price_->setText(info.current_price > 0.0 ? fmt_money(info.current_price) : QStringLiteral("—"));
        hero_upside_->setVisible(false);
        hero_reco_->setText(QStringLiteral("—"));
        hero_reco_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(4) + "px; font-weight:800; letter-spacing:1px; "
                                          "background:transparent; border:0;")
                                      .arg(ui::colors::TEXT_TERTIARY()));
        hero_count_->setText(QString());
        hero_empty_->setVisible(true);
        return;
    }

    hero_empty_->setVisible(false);
    hero_upside_->setVisible(true);
    gauge_->setVisible(true);
    gauge_->set_data(info.target_low, info.target_mean, info.target_high, info.current_price, info.currency);

    hero_price_->setText(info.current_price > 0.0 ? fmt_money(info.current_price) + tr(" now") : QStringLiteral("—"));

    if (info.current_price > 0.0 && info.target_mean > 0.0) {
        const double up = (info.target_mean - info.current_price) / info.current_price;
        hero_upside_->setText(tr("%1 to mean target").arg(equity_fmt::pct(up, 1, true)));
        hero_upside_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(1) + "px; font-weight:700;"
                                            "background:transparent; border:0;")
                                        .arg(up >= 0.0 ? ui::colors::POSITIVE() : ui::colors::NEGATIVE()));
    } else {
        hero_upside_->setText(tr("target range shown"));
        hero_upside_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(1) + "px; font-weight:700;"
                                            "background:transparent; border:0;")
                                        .arg(ui::colors::TEXT_TERTIARY()));
    }

    // Recommendation badge — the mapping the header bar and the Overview share.
    const equity_fmt::Recommendation rec = equity_fmt::recommendation(info.recommendation_key);
    const QString label = rec.text.isEmpty() ? equity_fmt::dash() : rec.text;
    const Tone tone = rec.text.isEmpty() ? Tone::Neutral : rec.tone > 0 ? Tone::Good : rec.tone < 0 ? Tone::Bad : Tone::Caution;
    hero_reco_->setText(label);
    hero_reco_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(4) + "px; font-weight:800; letter-spacing:1px; "
                                      "background:transparent; border:0;")
                                  .arg(color_for_(tone)));

    QString count = tr("%n analyst(s)", "", info.analyst_count);
    if (info.recommendation_mean > 0.0)
        count = QString("%1  ·  ").arg(QString::number(info.recommendation_mean, 'f', 1)) + count;
    hero_count_->setText(count);
}

void EquityAnalysisTab::apply_verdict_(const VerdictCard& card, const Verdict& v) {
    card.rating->setText(tr(v.rating_key));
    card.rating->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(12) + "px; font-weight:800; letter-spacing:1px; "
                                       "background:transparent; border:0; padding:2px 0 6px 0;")
                                   .arg(color_for_(v.tone)));

    const QString lines[3] = {v.line1, v.line2, v.line3};
    for (int i = 0; i < 3; ++i) {
        card.lines[i]->setText(lines[i]);
        card.lines[i]->setVisible(!lines[i].isEmpty());
    }
    card.rationale->setText(v.rationale);
    card.rationale->setVisible(!v.rationale.isEmpty());
}

// ── Assessment ────────────────────────────────────────────────────────────────
// Pure functions of StockInfo, judged against what is NORMAL FOR THE SECTOR: a bank or a
// utility carries debt by design, a refiner trades on a lower multiple than a software
// house. The bands are conventional screening ranges, shown in the rationale.

namespace analysis_tab_detail {

struct SectorNorm {
    const char* label;
    double pe_lo, pe_hi;           ///< "fair" trailing P/E band
    double nd_ok, nd_high;         ///< net debt / EBITDA: comfortable / stretched above
    double margin_good, margin_thin;
    double roe_good, roe_ok;
    double growth_high, growth_mod;
    bool financial;                ///< banks, insurers: leverage is the business model
};

const SectorNorm& sector_norm(const QString& sector, const QString& industry) {
    static const SectorNorm kNorms[] = {
        {"Technology", 18, 35, 1.5, 3.0, 0.20, 0.05, 0.20, 0.10, 0.20, 0.07, false},
        {"Communication Services", 14, 28, 2.5, 4.0, 0.15, 0.04, 0.15, 0.08, 0.15, 0.05, false},
        {"Consumer Cyclical", 12, 25, 2.0, 3.5, 0.08, 0.02, 0.18, 0.08, 0.15, 0.04, false},
        {"Consumer Defensive", 15, 25, 2.5, 4.0, 0.08, 0.02, 0.18, 0.08, 0.08, 0.02, false},
        {"Healthcare", 15, 30, 2.0, 3.5, 0.15, 0.03, 0.15, 0.07, 0.15, 0.05, false},
        {"Industrials", 14, 25, 2.0, 3.5, 0.10, 0.03, 0.15, 0.08, 0.12, 0.04, false},
        {"Basic Materials", 10, 20, 1.5, 3.0, 0.10, 0.03, 0.12, 0.06, 0.12, 0.03, false},
        {"Energy", 8, 16, 1.5, 3.0, 0.10, 0.03, 0.12, 0.06, 0.12, 0.03, false},
        {"Utilities", 13, 22, 4.5, 6.0, 0.12, 0.05, 0.10, 0.06, 0.07, 0.02, false},
        {"Real Estate", 15, 40, 6.0, 8.0, 0.20, 0.05, 0.08, 0.04, 0.08, 0.02, false},
        {"Financial Services", 8, 16, 0.0, 0.0, 0.20, 0.08, 0.12, 0.08, 0.10, 0.03, true},
    };
    static const SectorNorm kDefault = {"", 12, 25, 2.0, 3.5, 0.12, 0.04, 0.15, 0.08, 0.15, 0.05, false};
    for (const auto& n : kNorms)
        if (sector.compare(QLatin1String(n.label), Qt::CaseInsensitive) == 0)
            return n;
    // Yahoo files some insurers / exchanges under other sectors.
    if (industry.contains(QLatin1String("Bank"), Qt::CaseInsensitive) ||
        industry.contains(QLatin1String("Insurance"), Qt::CaseInsensitive))
        return kNorms[10];
    return kDefault;
}

} // namespace analysis_tab_detail

EquityAnalysisTab::Verdict EquityAnalysisTab::assess_valuation_(const services::equity::StockInfo& s) const {
    using analysis_tab_detail::sector_norm;
    Verdict v;
    const auto& n = sector_norm(s.sector, s.industry);
    const bool has_pe = s.pe_ratio > 0.0;
    const bool has_peg = s.peg_ratio > 0.0;
    if (!has_pe && !has_peg && s.forward_pe <= 0.0) {
        v.rating_key = QT_TR_NOOP("N/A");
        v.tone = Tone::NA;
        v.rationale = tr("No earnings-based valuation available (may be unprofitable).");
        return v;
    }
    // P/E against the sector's usual band; PEG (growth-adjusted) breaks a tie.
    const double pe = has_pe ? s.pe_ratio : s.forward_pe;
    int score = pe < n.pe_lo ? 1 : pe > n.pe_hi ? -1 : 0;
    if (score == 0 && has_peg)
        score = s.peg_ratio < 1.0 ? 1 : s.peg_ratio > 2.5 ? -1 : 0;
    if (score > 0) {
        v.rating_key = QT_TR_NOOP("UNDERVALUED");
        v.tone = Tone::Good;
    } else if (score == 0) {
        v.rating_key = QT_TR_NOOP("FAIRLY VALUED");
        v.tone = Tone::Caution;
    } else {
        v.rating_key = QT_TR_NOOP("EXPENSIVE");
        v.tone = Tone::Bad;
    }
    QString pe_line = tr("P/E %1").arg(has_pe ? fmt(s.pe_ratio, 1) : equity_fmt::dash());
    if (s.forward_pe > 0.0)
        pe_line += tr("  fwd %1").arg(fmt(s.forward_pe, 1));
    v.line1 = pe_line;
    v.line2 = tr("PEG %1").arg(has_peg ? fmt(s.peg_ratio, 2) : equity_fmt::dash());
    if (s.price_to_book > 0.0)
        v.line2 += tr("  ·  P/B %1").arg(fmt(s.price_to_book, 1));
    if (s.ev_to_ebitda > 0.0)
        v.line3 = tr("EV/EBITDA %1").arg(fmt(s.ev_to_ebitda, 1));
    const QString sector =
        s.sector.isEmpty() || s.sector == QLatin1String("N/A") ? tr("the market") : i18n::catalog_text(s.sector);
    v.rationale = tr("P/E %1 vs a usual %2–%3 for %4.")
                      .arg(fmt(pe, 1), QString::number(n.pe_lo, 'f', 0), QString::number(n.pe_hi, 'f', 0), sector);
    if (has_pe && s.forward_pe > 0.0 && s.forward_pe < s.pe_ratio)
        v.rationale += QLatin1Char(' ') + tr("Forward P/E below trailing — earnings expected to grow.");
    return v;
}

EquityAnalysisTab::Verdict EquityAnalysisTab::assess_health_(const services::equity::StockInfo& s) const {
    using analysis_tab_detail::sector_norm;
    Verdict v;
    const auto& n = sector_norm(s.sector, s.industry);
    const QString rep = s.financial_currency.isEmpty() ? s.currency : s.financial_currency;
    if (n.financial) {
        // A bank's "debt" is its funding; cash-vs-debt says nothing about its health.
        v.rating_key = QT_TR_NOOP("SEE CAPITAL");
        v.tone = Tone::Neutral;
        v.line1 = tr("P/B %1").arg(s.price_to_book > 0 ? fmt(s.price_to_book, 2) : equity_fmt::dash());
        v.line2 = tr("ROE %1").arg(fmt_pct(s.roe));
        v.rationale = tr("Banks and insurers fund themselves with deposits and policy reserves, so debt-to-cash does not "
                         "apply — see Financials → Ratios for equity / assets and returns on equity.");
        return v;
    }
    if (s.total_cash <= 0.0 && s.total_debt <= 0.0) {
        v.rating_key = QT_TR_NOOP("N/A");
        v.tone = Tone::NA;
        v.rationale = tr("Balance-sheet cash/debt not reported.");
        return v;
    }
    const double net = s.total_cash - s.total_debt;
    const bool has_cash = s.total_cash > 0.0, has_debt = s.total_debt > 0.0;
    v.line1 = tr("Cash %1").arg(has_cash ? equity_fmt::money(s.total_cash, rep) : equity_fmt::dash());
    v.line2 = tr("Debt %1").arg(has_debt ? equity_fmt::money(s.total_debt, rep) : equity_fmt::dash());
    const double ebitda = s.ebitda_margins > 0 && s.total_revenue > 0 ? s.ebitda_margins * s.total_revenue : std::nan("");
    const double nd_ebitda = std::isfinite(ebitda) && ebitda > 0 ? -net / ebitda : std::nan("");
    v.line3 = std::isfinite(nd_ebitda) ? tr("Net debt / EBITDA %1x").arg(QString::number(nd_ebitda, 'f', 1))
                                       : tr("Net %1").arg(equity_fmt::signed_money(net, rep));
    if (net > 0.0) {
        v.rating_key = QT_TR_NOOP("STRONG");
        v.tone = Tone::Good;
        v.rationale = has_debt ? tr("Net cash position — more cash than total debt.")
                               : tr("Cash on hand, and no debt is reported.");
    } else if (std::isfinite(nd_ebitda)) {
        const QString sector = s.sector.isEmpty() ? tr("this sector") : i18n::catalog_text(s.sector);
        if (nd_ebitda <= n.nd_ok) {
            v.rating_key = QT_TR_NOOP("STABLE");
            v.tone = Tone::Good;
        } else if (nd_ebitda <= n.nd_high) {
            v.rating_key = QT_TR_NOOP("MODERATE");
            v.tone = Tone::Caution;
        } else {
            v.rating_key = QT_TR_NOOP("STRETCHED");
            v.tone = Tone::Bad;
        }
        v.rationale = tr("Net debt %1x EBITDA; for %2 up to %3x is comfortable and above %4x stretched.")
                          .arg(QString::number(nd_ebitda, 'f', 1), sector, QString::number(n.nd_ok, 'f', 1),
                               QString::number(n.nd_high, 'f', 1));
    } else {
        const double ratio = s.total_cash > 0.0 ? s.total_debt / s.total_cash : 999.0;
        v.rating_key = ratio < 2.0 ? QT_TR_NOOP("STABLE") : QT_TR_NOOP("LEVERAGED");
        v.tone = Tone::Caution;
        v.rationale = tr("Debt vs cash only — no EBITDA reported to judge leverage against earnings.");
    }
    if (!has_cash)
        v.rationale += QLatin1Char(' ') + tr("Cash is not reported, so all of the debt is counted.");
    return v;
}

EquityAnalysisTab::Verdict EquityAnalysisTab::assess_cashflow_(const services::equity::StockInfo& s) const {
    namespace rd = services::equity::readings;
    using rd::CashFlow;
    Verdict v;
    const QString rep = s.financial_currency.isEmpty() ? s.currency : s.financial_currency;
    const auto money = [&rep](double x) { return rd::reported(x) ? equity_fmt::money(x, rep) : equity_fmt::dash(); };
    const CashFlow reading = rd::cash_flow(s.free_cashflow, s.operating_cashflow, s.sector, s.industry);
    if (reading != CashFlow::NotReported) {
        v.line1 = tr("FCF %1").arg(money(s.free_cashflow));
        v.line2 = tr("Op CF %1").arg(money(s.operating_cashflow));
        if (s.total_revenue > 0.0 && rd::reported(s.free_cashflow) && reading != CashFlow::ClientMoney)
            v.line3 = tr("FCF margin %1").arg(fmt_pct(s.free_cashflow / s.total_revenue));
    }
    switch (reading) {
        case CashFlow::NotReported:
            v.rating_key = QT_TR_NOOP("N/A");
            v.tone = Tone::NA;
            v.rationale = tr("Cash-flow figures not reported.");
            break;
        case CashFlow::ClientMoney:
            v.rating_key = QT_TR_NOOP("SEE CAPITAL");
            v.tone = Tone::Neutral;
            v.rationale =
                tr("Deposits, premiums, loans and client balances run through the cash flow of a bank, insurer "
                   "or lender, so its sign says nothing about strength — see Financials → Ratios.");
            break;
        case CashFlow::Strong:
            v.rating_key = QT_TR_NOOP("STRONG");
            v.tone = Tone::Good;
            v.rationale = tr("Generates positive free cash flow after capex.");
            break;
        case CashFlow::Reinvesting:
            v.rating_key = QT_TR_NOOP("REINVESTING");
            v.tone = Tone::Caution;
            v.rationale = tr("Operating cash is positive but FCF is negative (heavy investment).");
            break;
        case CashFlow::Burning:
            v.rating_key = QT_TR_NOOP("BURNING CASH");
            v.tone = Tone::Bad;
            v.rationale = tr("Operations are consuming cash.");
            break;
        case CashFlow::FreeNegative:
            v.rating_key = QT_TR_NOOP("FCF NEGATIVE");
            v.tone = Tone::Caution;
            v.rationale =
                tr("Free cash flow is negative. Operating cash flow is not reported, so it is not known whether "
                   "operations or investment take the cash.");
            break;
        case CashFlow::OperatingOnly:
            v.rating_key = QT_TR_NOOP("CASH POSITIVE");
            v.tone = Tone::Neutral;
            v.rationale =
                tr("Operations bring in cash. Free cash flow is not reported, so what investment leaves of it is "
                   "not known.");
            break;
    }
    return v;
}

EquityAnalysisTab::Verdict EquityAnalysisTab::assess_profitability_(const services::equity::StockInfo& s) const {
    using analysis_tab_detail::sector_norm;
    Verdict v;
    const auto& n = sector_norm(s.sector, s.industry);
    const bool has_roe = s.roe != 0.0, has_margin = s.profit_margins != 0.0;
    if (!has_roe && !has_margin) {
        v.rating_key = QT_TR_NOOP("N/A");
        v.tone = Tone::NA;
        v.rationale = tr("Return on equity and net margin not reported.");
        return v;
    }
    v.line1 = tr("ROE %1   ROA %2").arg(fmt_pct(s.roe), fmt_pct(s.roa));
    v.line2 = tr("Net margin %1").arg(fmt_pct(s.profit_margins));
    if (s.operating_margins != 0.0)
        v.line3 = tr("Oper. margin %1").arg(fmt_pct(s.operating_margins));
    const QString sector = s.sector.isEmpty() ? tr("the sector") : i18n::catalog_text(s.sector);
    if (s.profit_margins < 0.0) {
        v.rating_key = QT_TR_NOOP("LOSS-MAKING");
        v.tone = Tone::Bad;
        v.rationale = tr("Currently unprofitable on a net basis.");
    } else if (s.roe >= n.roe_good && s.profit_margins >= n.margin_good) {
        v.rating_key = QT_TR_NOOP("EXCELLENT");
        v.tone = Tone::Good;
        v.rationale = tr("ROE and net margin above what is typical for %1 (%2 / %3).")
                          .arg(sector, equity_fmt::pct(n.roe_good, 0), equity_fmt::pct(n.margin_good, 0));
    } else if (s.roe >= n.roe_ok || s.profit_margins >= n.margin_thin * 2.0) {
        v.rating_key = QT_TR_NOOP("SOLID");
        v.tone = Tone::Good;
        v.rationale = tr("Profitability in line with %1.").arg(sector);
    } else {
        v.rating_key = QT_TR_NOOP("THIN");
        v.tone = Tone::Caution;
        v.rationale =
            has_roe
                ? tr("Returns below what is typical for %1 (ROE under %2).").arg(sector, equity_fmt::pct(n.roe_ok, 0))
                : tr("Net margin below what is typical for %1 (under %2); return on equity is not reported.")
                      .arg(sector, equity_fmt::pct(n.margin_thin * 2.0, 0));
    }
    return v;
}

EquityAnalysisTab::Verdict EquityAnalysisTab::assess_growth_(const services::equity::StockInfo& s) const {
    using analysis_tab_detail::sector_norm;
    Verdict v;
    const auto& n = sector_norm(s.sector, s.industry);
    if (s.revenue_growth == 0.0 && s.earnings_growth == 0.0) {
        v.rating_key = QT_TR_NOOP("N/A");
        v.tone = Tone::NA;
        v.rationale = tr("Growth rates not reported.");
        return v;
    }
    v.line1 = tr("Revenue %1").arg(s.revenue_growth != 0.0 ? equity_fmt::pct(s.revenue_growth, 1, true) : equity_fmt::dash());
    v.line2 = tr("Earnings %1").arg(s.earnings_growth != 0.0 ? equity_fmt::pct(s.earnings_growth, 1, true) : equity_fmt::dash());
    // yfinance growth fields compare the latest quarter with the year-ago quarter.
    v.line3 = tr("latest quarter, YoY");
    const bool by_revenue = s.revenue_growth != 0.0;
    const double g = by_revenue ? s.revenue_growth : s.earnings_growth;
    const QString sector = s.sector.isEmpty() ? tr("the sector") : i18n::catalog_text(s.sector);
    if (g > n.growth_high) {
        v.rating_key = QT_TR_NOOP("HIGH GROWTH");
        v.tone = Tone::Good;
        v.rationale = tr("Faster than the %1 a %2 company typically grows.").arg(equity_fmt::pct(n.growth_high, 0), sector);
    } else if (g >= n.growth_mod) {
        v.rating_key = QT_TR_NOOP("MODERATE");
        v.tone = Tone::Caution;
        v.rationale = tr("Growth in the usual range for %1.").arg(sector);
    } else if (g >= -0.02) {
        v.rating_key = QT_TR_NOOP("FLAT");
        v.tone = Tone::Neutral;
        v.rationale = by_revenue ? tr("Latest-quarter revenue is roughly unchanged year over year.")
                                 : tr("Latest-quarter earnings are roughly unchanged year over year.");
    } else {
        v.rating_key = QT_TR_NOOP("DECLINING");
        v.tone = Tone::Bad;
        v.rationale = by_revenue ? tr("Latest-quarter revenue is below the year-ago quarter.")
                                 : tr("Latest-quarter earnings are below the year-ago quarter.");
    }
    if (!by_revenue)
        v.rationale += QLatin1Char(' ') + tr("Judged by earnings: revenue growth is not reported.");
    return v;
}

EquityAnalysisTab::Verdict EquityAnalysisTab::assess_risk_(const services::equity::StockInfo& s) const {
    Verdict v;
    const bool has_beta = s.beta != 0.0;
    if (!has_beta && s.short_pct_of_float == 0.0 && s.week52_high <= 0.0) {
        v.rating_key = QT_TR_NOOP("N/A");
        v.tone = Tone::NA;
        v.rationale = tr("Risk metrics not reported.");
        return v;
    }

    if (has_beta)
        v.line1 = tr("Beta %1").arg(fmt(s.beta, 2));
    if (s.short_pct_of_float > 0.0)
        v.line2 = tr("Short %1 of float").arg(fmt_pct(s.short_pct_of_float));
    if (s.week52_high > s.week52_low && s.current_price > 0.0) {
        const double pos = (s.current_price - s.week52_low) / (s.week52_high - s.week52_low) * 100.0;
        v.line3 = tr("52w position %1%").arg(QString::number(std::clamp(pos, 0.0, 100.0), 'f', 0));
    }

    const bool high_short = s.short_pct_of_float > 0.10;
    if ((has_beta && s.beta > 1.5) || high_short) {
        v.rating_key = QT_TR_NOOP("ELEVATED");
        v.tone = Tone::Bad;
        v.rationale = high_short ? tr("Heavy short interest signals bearish positioning.")
                                 : tr("High beta — amplifies market moves.");
    } else if (has_beta && s.beta > 1.0) {
        v.rating_key = QT_TR_NOOP("MODERATE");
        v.tone = Tone::Caution;
        v.rationale = tr("Moves roughly in line with, or above, the market.");
    } else if (has_beta) {
        v.rating_key = QT_TR_NOOP("LOW");
        v.tone = Tone::Good;
        v.rationale = tr("Lower volatility than the broad market.");
    } else {
        // No beta — don't claim a volatility level we can't support.
        v.rating_key = QT_TR_NOOP("MODERATE");
        v.tone = Tone::Neutral;
        v.rationale = tr("Beta unavailable; based on limited risk signals.");
    }
    return v;
}

// ── Formatting ────────────────────────────────────────────────────────────────

QString EquityAnalysisTab::fmt(double v, int decimals) const {
    return v != 0.0 ? equity_fmt::grouped(v, decimals) : equity_fmt::dash();
}

QString EquityAnalysisTab::fmt_large(double v) {
    return v != 0.0 ? equity_fmt::large(v) : equity_fmt::dash();
}

QString EquityAnalysisTab::fmt_pct(double v) const {
    return v != 0.0 ? equity_fmt::pct(v, 1) : equity_fmt::dash();
}

QString EquityAnalysisTab::cur_symbol_() const {
    // Same symbol table as every other Equity Research tab (C$, HK$, NT$, …), not a 4-entry subset.
    return equity_fmt::currency_symbol(cached_info_.currency);
}

QString EquityAnalysisTab::fmt_money(double v) const {
    // A per-share price in the quote currency as quoted (116.95p, ¥3,418, $182.40).
    return v != 0.0 ? equity_fmt::price(v, cached_info_.currency) : equity_fmt::dash();
}

QString EquityAnalysisTab::color_for_(Tone t) const {
    switch (t) {
        // Verdicts are states (healthy / stretched), not price moves: status colours.
        case Tone::Good:
            return ui::colors::SUCCESS();
        case Tone::Caution:
            return ui::colors::WARNING();
        case Tone::Bad:
            return ui::colors::DANGER();
        case Tone::Neutral:
            return ui::colors::TEXT_SECONDARY();
        case Tone::NA:
        default:
            return ui::colors::TEXT_TERTIARY();
    }
}

// ── Re-translation ──────────────────────────────────────────────────────────────
// Re-apply tr() to static labels, then replay cached info so all dynamic
// hero/verdict text picks up the new language too.

void EquityAnalysisTab::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void EquityAnalysisTab::retranslateUi() {
    for (auto it = i18n_labels_.constBegin(); it != i18n_labels_.constEnd(); ++it)
        it.key()->setText(tr(it.value()));
    if (info_loaded_)
        on_info_loaded(cached_info_);
}

} // namespace fincept::screens
