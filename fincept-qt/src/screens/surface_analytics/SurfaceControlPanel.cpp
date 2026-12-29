#include "SurfaceControlPanel.h"

#include "SurfaceDefaults.h"
#include "services/databento/DatabentoService.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/FlowLayout.h"
#include "ui/widgets/symbol/SymbolSearchBox.h"

#include <QComboBox>
#include <QCompleter>
#include <QDateEdit>
#include <QFontMetrics>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStringListModel>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fincept::surface {

using namespace fincept::ui;

namespace {

QString section_title_qss() {
    return QString("QGroupBox { background:%1; border:1px solid %2; border-radius:3px; "
                   "margin-top:10px; padding:10px 8px 8px 8px; color:%3; font-size:" + fincept::ui::fonts::px(-5) + "px; "
                   "font-weight:bold; }"
                   "QGroupBox::title { subcontrol-origin:margin; subcontrol-position:top left; "
                   "left:10px; padding:0 4px; color:%4; }")
        .arg(colors::BG_SURFACE())
        .arg(colors::BORDER_DIM())
        .arg(colors::TEXT_PRIMARY())
        .arg(colors::TEXT_SECONDARY());
}

QString line_edit_qss() {
    return QString("QLineEdit { background:%1; color:%2; border:1px solid %3; "
                   "padding:4px 6px; font-size:" + fincept::ui::fonts::px(-4) + "px; border-radius:2px; }"
                   "QLineEdit:focus { border-color:%4; }")
        .arg(colors::BG_HOVER())
        .arg(colors::TEXT_PRIMARY())
        .arg(colors::BORDER_MED())
        .arg(colors::INFO());
}

QString combo_qss() {
    return QString("QComboBox { background:%1; color:%2; border:1px solid %3; "
                   "padding:3px 6px; font-size:" + fincept::ui::fonts::px(-4) + "px; border-radius:2px; }"
                   "QComboBox::drop-down { border:none; width:18px; }"
                   "QComboBox QAbstractItemView { background:%1; color:%2; "
                   "selection-background-color:%4; }")
        .arg(colors::BG_HOVER())
        .arg(colors::TEXT_PRIMARY())
        .arg(colors::BORDER_MED())
        .arg(colors::BG_RAISED());
}

QString small_btn_qss() {
    return QString("QToolButton, QPushButton { background:%1; color:%2; border:1px solid %3; "
                   "padding:3px 8px; font-size:" + fincept::ui::fonts::px(-5) + "px; border-radius:2px; }"
                   "QToolButton:hover, QPushButton:hover { background:%6; color:%4; }"
                   "QPushButton:disabled { background:%1; color:%5; border-color:%1; }")
        .arg(colors::BG_RAISED())
        .arg(colors::TEXT_SECONDARY())
        .arg(colors::BORDER_MED())
        .arg(colors::TEXT_PRIMARY())
        .arg(colors::TEXT_TERTIARY())
        .arg(colors::BG_HOVER());
}

QString fetch_btn_qss(bool enabled) {
    if (!enabled) {
        return QString("QPushButton { background:%1; color:%2; border:1px solid %3; "
                       "padding:8px 12px; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:bold; border-radius:2px; }")
            .arg(colors::BG_SURFACE())
            .arg(colors::TEXT_TERTIARY())
            .arg(colors::BORDER_DIM());
    }
    return QString("QPushButton { background:%1; color:%2; "
                   "border:1px solid %1; padding:8px 12px; "
                   "font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:bold; border-radius:2px; }"
                   "QPushButton:hover { background:%3; }")
        .arg(colors::INFO())
        .arg(colors::TEXT_ON_ACCENT())
        .arg(colors::alpha(colors::INFO, 0.85));
}

/// Data-tier badge fill: live = good state, computed = informational,
/// equities-derived = caution, demo = muted. Text on it is TEXT_ON_ACCENT.
QColor tier_color(SurfaceTier t) {
    switch (t) {
        case SurfaceTier::LIVE:
            return QColor(colors::SUCCESS());
        case SurfaceTier::COMPUTED:
            return QColor(colors::INFO());
        case SurfaceTier::EQUITIES:
            return QColor(colors::WARNING());
        case SurfaceTier::DEMO:
            return QColor(colors::TEXT_TERTIARY());
    }
    return QColor(colors::TEXT_TERTIARY());
}

void set_metric(QLabel* lbl, const QString& v) {
    if (lbl)
        lbl->setText(v);
}

/// Quick-pick underlying chip: the small button look, the picked one framed.
QString sacp_chip_qss() {
    return QString("QToolButton { background:%1; color:%2; border:1px solid %3; padding:2px 7px; "
                   "font-size:%7px; border-radius:2px; }"
                   "QToolButton:hover { background:%4; color:%5; }"
                   "QToolButton:checked { background:%4; color:%5; border-color:%6; font-weight:bold; }")
        .arg(colors::BG_RAISED(), colors::TEXT_SECONDARY(), colors::BORDER_MED(), colors::BG_HOVER(),
             colors::TEXT_PRIMARY(), colors::INFO())
        .arg(fincept::ui::fonts::px(-5));
}

} // anonymous namespace

SurfaceControlPanel::SurfaceControlPanel(QWidget* parent) : QWidget(parent) {
    // Databento publishes most schemas with a multi-hour lag, so "today" is
    // almost always after the dataset's available end. Default end to
    // *yesterday*; the screen refines via metadata.get_dataset_range when the
    // active capability has a known dataset.
    QDate yesterday = QDate::currentDate().addDays(-1);
    state_.start_date = yesterday.addDays(-defaults::LOOKBACK_DAYS);
    state_.end_date = yesterday;
    state_.strike_window_pct = defaults::STRIKE_WINDOW_PCT;
    state_.dte_min = defaults::DTE_MIN;
    state_.dte_max = defaults::DTE_MAX;
    for (auto* s : defaults::RISK_BASKET)
        state_.basket << QString::fromUtf8(s);
    setup_ui();
    apply_capability_visibility();
}

void SurfaceControlPanel::setup_ui() {
    setStyleSheet(QString("background:%1; color:%2;").arg(colors::BG_BASE()).arg(colors::TEXT_PRIMARY()));
    // 300..360px at the default font size, wider when the user's font needs it.
    const int char_w = QFontMetrics(fonts::font(-4)).averageCharWidth();
    setMinimumWidth(std::max(300, char_w * 54));
    setMaximumWidth(std::max(360, char_w * 65));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // ── Header ─────────────────────────────────────────────────────────────
    header_label_ = new QLabel(tr("CONTROL PANEL"), this);
    header_label_->setStyleSheet(QString("background:%1; color:%2; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:bold; "
                                         "padding:8px 10px; border-bottom:1px solid %3;")
                                     .arg(colors::BG_SURFACE())
                                     .arg(colors::TEXT_PRIMARY())
                                     .arg(colors::BORDER_DIM()));
    outer->addWidget(header_label_);

    // ── Provider status strip (one row per provider; just Databento for now) ─
    providers_box_ = new QWidget(this);
    providers_box_->setStyleSheet(
        QString("background:%1; border-bottom:1px solid %2;").arg(colors::BG_SURFACE()).arg(colors::BORDER_DIM()));
    auto* prov_layout = new QVBoxLayout(providers_box_);
    prov_layout->setContentsMargins(8, 6, 8, 6);
    prov_layout->setSpacing(3);

    providers_title_ = new QLabel(tr("DATA PROVIDERS"), providers_box_);
    providers_title_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px; font-weight:bold; letter-spacing:0.5px;").arg(colors::TEXT_DIM()));
    prov_layout->addWidget(providers_title_);

    auto add_provider_row = [&](const QString& key, const QString& label) {
        auto* row = new QHBoxLayout();
        row->setSpacing(5);
        auto* dot = new QLabel("●", providers_box_);
        dot->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-3) + "px;").arg(colors::TEXT_DIM()));
        dot->setFixedWidth(std::max(10, QFontMetrics(fonts::font(-3)).horizontalAdvance(QStringLiteral("●")) + 2));
        row->addWidget(dot);
        auto* name_lbl = new QLabel(label, providers_box_);
        name_lbl->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-4) + "px;").arg(colors::TEXT_PRIMARY()));
        name_lbl->setMinimumWidth(80);
        row->addWidget(name_lbl);
        auto* state_lbl = new QLabel(tr("not configured"), providers_box_);
        state_lbl->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(colors::TEXT_DIM()));
        row->addWidget(state_lbl, 1);
        auto* detail_lbl = new QLabel("", providers_box_);
        detail_lbl->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(colors::TEXT_DIM()));
        row->addWidget(detail_lbl);
        prov_layout->addLayout(row);
        provider_dot_[key] = dot;
        provider_state_[key] = state_lbl;
        provider_detail_[key] = detail_lbl;
    };
    add_provider_row("databento", "Databento");
    // Future: add_provider_row("polygon", "Polygon");
    // Future: add_provider_row("tradier", "Tradier");

    outer->addWidget(providers_box_);

    // ── Scroll body ────────────────────────────────────────────────────────
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setStyleSheet(QString("background:%1;").arg(colors::BG_BASE()));
    auto* body = new QWidget(scroll);
    auto* body_layout = new QVBoxLayout(body);
    body_layout->setContentsMargins(8, 8, 8, 8);
    body_layout->setSpacing(8);

    body_layout->addWidget((asset_box_ = build_asset_section()));
    body_layout->addWidget((dates_box_ = build_dates_section()));
    body_layout->addWidget((options_box_ = build_options_section()));
    body_layout->addWidget((basket_box_ = build_basket_section()));
    body_layout->addWidget((metrics_box_ = build_metrics_section()));
    body_layout->addWidget((lineage_box_ = build_lineage_section()));
    body_layout->addStretch();

    scroll->setWidget(body);
    outer->addWidget(scroll, 1);

    // ── Footer (sticky) — FETCH ────────────────────────────────────────────
    auto* footer = new QWidget(this);
    footer->setStyleSheet(
        QString("background:%1; border-top:1px solid %2;").arg(colors::BG_SURFACE()).arg(colors::BORDER_DIM()));
    auto* footer_layout = new QVBoxLayout(footer);
    footer_layout->setContentsMargins(8, 8, 8, 8);
    fetch_btn_ = new QPushButton(tr("FETCH"), footer);
    fetch_btn_->setProperty("fincept_agent_risk", "spend"); // paid Databento request
    fetch_btn_->setStyleSheet(fetch_btn_qss(true));
    fetch_btn_->setMinimumHeight(34);
    fetch_btn_->setAccessibleName(tr("Fetch this surface from Databento"));
    connect(fetch_btn_, &QPushButton::clicked, this, &SurfaceControlPanel::on_fetch_clicked);
    footer_layout->addWidget(fetch_btn_);
    outer->addWidget(footer);

    prefill_datasets();
}

QGroupBox* SurfaceControlPanel::build_asset_section() {
    auto* gb = new QGroupBox(tr("ASSET"), this);
    gb->setStyleSheet(section_title_qss());
    auto* l = new QVBoxLayout(gb);
    l->setContentsMargins(8, 12, 8, 8);
    l->setSpacing(6);

    symbol_edit_ = new QLineEdit(gb);
    symbol_edit_->setPlaceholderText(tr("Underlying / parent symbol"));
    symbol_edit_->setText(state_.symbol);
    symbol_edit_->setStyleSheet(line_edit_qss());
    connect(symbol_edit_, &QLineEdit::editingFinished, this, &SurfaceControlPanel::on_symbol_edited);
    connect(symbol_edit_, &QLineEdit::textEdited, this, &SurfaceControlPanel::on_symbol_text_changed);
    l->addWidget(symbol_edit_);
    // Option surfaces swap the plain field for the symbol picker + quick picks
    // (apply_capability_visibility).
    build_option_symbol_picker(gb, l);

    // ── Autocomplete model + completer (populated by Databento symbol_search) ─
    symbol_completer_model_ = new QStringListModel(this);
    symbol_completer_ = new QCompleter(symbol_completer_model_, this);
    symbol_completer_->setCaseSensitivity(Qt::CaseInsensitive);
    symbol_completer_->setFilterMode(Qt::MatchContains);
    symbol_completer_->setCompletionMode(QCompleter::PopupCompletion);
    symbol_completer_->setMaxVisibleItems(10);
    symbol_edit_->setCompleter(symbol_completer_);

    // 300 ms debounce — avoids hammering the Databento API on every keypress.
    symbol_search_timer_ = new QTimer(this);
    symbol_search_timer_->setSingleShot(true);
    symbol_search_timer_->setInterval(300);
    connect(symbol_search_timer_, &QTimer::timeout, this, &SurfaceControlPanel::on_search_debounce_fired);

    auto* row = new QHBoxLayout();
    row->setSpacing(6);
    dataset_lbl_ = new QLabel(tr("Dataset:"), gb);
    dataset_lbl_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(colors::TEXT_SECONDARY()));
    row->addWidget(dataset_lbl_);
    dataset_combo_ = new QComboBox(gb);
    dataset_combo_->setStyleSheet(combo_qss());
    connect(dataset_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &SurfaceControlPanel::on_dataset_changed);
    // Each surface reads exactly one Databento dataset (SurfaceCapabilities.h) and the
    // provider takes no dataset argument: shown for lineage, not editable.
    dataset_combo_->setEnabled(false);
    dataset_combo_->setToolTip(tr("Set by the selected surface — each surface reads one Databento dataset."));
    row->addWidget(dataset_combo_, 1);
    l->addLayout(row);

    spot_label_ = new QLabel(tr("Spot: —"), gb);
    spot_label_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(colors::TEXT_DIM()));
    l->addWidget(spot_label_);

    symbol_edit_->setAccessibleName(tr("Underlying symbol"));
    dataset_combo_->setAccessibleName(tr("Databento dataset"));
    spot_label_->setAccessibleName(tr("Spot price"));

    tier_badge_ = new QLabel("DEMO", gb);
    tier_badge_->setAccessibleName(tr("Data tier"));
    tier_badge_->setAlignment(Qt::AlignCenter);
    tier_badge_->setStyleSheet(QString("background:%1; color:%2; font-size:" + fincept::ui::fonts::px(-5) + "px; font-weight:bold; "
                                       "padding:2px 6px; border-radius:2px;")
                                   .arg(colors::TEXT_TERTIARY(), colors::TEXT_ON_ACCENT()));
    l->addWidget(tier_badge_, 0, Qt::AlignLeft);

    return gb;
}

void SurfaceControlPanel::build_option_symbol_picker(QWidget* parent, QVBoxLayout* layout) {
    // Any US-listed stock / ETF / index through the terminal's symbol picker. The
    // surfaces take the plain US ticker (an index without Yahoo's caret: ^GSPC -> SPX),
    // which is also what the free delayed chain and Databento's OPRA feed list.
    symbol_box_ = new fincept::ui::SymbolSearchBox(parent);
    symbol_box_->set_compact(true);
    symbol_box_->set_clear_on_pick(false);
    symbol_box_->set_raw_text_allowed(true); // index roots the search may not know (XSP, DJX)
    fincept::services::ResolveOptions ro;
    ro.home_country = QStringLiteral("US");
    ro.ctx.allowed_classes = {fincept::core::instrument::AssetClass::Equity,
                              fincept::core::instrument::AssetClass::Etf,
                              fincept::core::instrument::AssetClass::Index};
    symbol_box_->set_options(ro);
    // Shared with Derivatives and F&O: the same US option underlyings come back.
    symbol_box_->set_recent_key(QStringLiteral("derivatives.underlying"));
    symbol_box_->set_row_filter([](const fincept::core::instrument::Instrument& inst) -> SymbolSearchBox::RowCheck {
        const QString country = inst.country.trimmed().toUpper();
        const bool suffixed = !inst.symbol.startsWith(QLatin1Char('^')) && inst.symbol.contains(QLatin1Char('.'));
        if (!fincept::services::options::ExchangeOptionsService::instance().country_of(inst.symbol).isEmpty())
            return SymbolSearchBox::RowState::Pickable; // its own exchange is asked
        if ((!country.isEmpty() && country != QLatin1String("US")) || suffixed)
            return {SymbolSearchBox::RowState::Disabled, SurfaceControlPanel::tr("no US-listed options")};
        return SymbolSearchBox::RowState::Pickable;
    });
    symbol_box_->set_text(state_.symbol);
    symbol_box_->set_placeholder(tr("Any US stock, ETF or index"));
    symbol_box_->setToolTip(tr("Underlying of the option surfaces: any US-listed stock, ETF or index with listed "
                               "options. Enter also tries a ticker the search does not know, e.g. XSP or DJX."));
    symbol_box_->setAccessibleName(tr("Option underlying"));
    connect(symbol_box_, &SymbolSearchBox::instrument_picked, this,
            [this](const fincept::core::instrument::Instrument& inst) {
                choose_symbol(surface_chain_symbol(inst.symbol.isEmpty() ? inst.display : inst.symbol));
            });
    connect(symbol_box_, &SymbolSearchBox::text_committed_raw, this, [this](const QString& text) {
        // Not in the symbol index: tried as a ticker (the chain source decides).
        const QString sym = surface_chain_symbol(text);
        if (surface_is_us_ticker_text(sym) ||
            !fincept::services::options::ExchangeOptionsService::instance().country_of(sym).isEmpty())
            choose_symbol(sym);
    });
    layout->addWidget(symbol_box_);

    // The starter underlyings, one click each; wrap at narrow widths / large fonts.
    symbol_chips_ = new QWidget(parent);
    auto* flow = new fincept::ui::FlowLayout(symbol_chips_);
    for (const char* s : defaults::EQUITY_UNDERLYINGS) {
        const QString sym = QString::fromUtf8(s);
        auto* chip = new QToolButton(symbol_chips_);
        chip->setText(sym);
        chip->setCheckable(true);
        chip->setStyleSheet(sacp_chip_qss());
        chip->setCursor(Qt::PointingHandCursor);
        chip->setProperty("sa_symbol", sym);
        chip->setToolTip(tr("Use %1 as the underlying").arg(sym));
        chip->setAccessibleName(tr("Underlying %1").arg(sym));
        connect(chip, &QToolButton::clicked, this, [this, sym]() {
            choose_symbol(sym);
            sync_option_symbol_picker(); // a click on the current one must stay checked
        });
        flow->addWidget(chip);
        symbol_chip_btns_.append(chip);
    }
    layout->addWidget(symbol_chips_);
    sync_option_symbol_picker();
}

void SurfaceControlPanel::sync_option_symbol_picker() {
    const QString sym = state_.symbol.trimmed().toUpper();
    if (symbol_box_ && symbol_box_->text() != sym)
        symbol_box_->set_text(sym);
    for (QToolButton* chip : symbol_chip_btns_) {
        const bool on = chip->property("sa_symbol").toString() == sym;
        if (chip->isChecked() != on)
            chip->setChecked(on);
    }
}

void SurfaceControlPanel::choose_symbol(const QString& symbol) {
    const QString s = symbol.trimmed().toUpper();
    if (s.isEmpty())
        return;
    if (symbol_edit_ && symbol_edit_->text() != s)
        symbol_edit_->setText(s);
    const bool changed = s != state_.symbol;
    state_.symbol = s;
    sync_option_symbol_picker();
    if (!changed)
        return;
    emit symbol_changed(s);
    emit controls_changed();
}

QGroupBox* SurfaceControlPanel::build_dates_section() {
    auto* gb = new QGroupBox(tr("DATE RANGE"), this);
    gb->setStyleSheet(section_title_qss());
    auto* l = new QVBoxLayout(gb);
    l->setContentsMargins(8, 12, 8, 8);
    l->setSpacing(6);

    // Default acceptable range — capped at yesterday since Databento data is
    // never published instantaneously. Widened/narrowed dynamically when the
    // screen calls apply_dataset_range() with concrete metadata.
    QDate default_min(2013, 1, 1);
    QDate default_max = QDate::currentDate().addDays(-1);

    auto build_date_row = [&](const QString& title, QDateEdit*& target, QLabel*& label_out, const QDate& def) {
        auto* row = new QHBoxLayout();
        row->setSpacing(6);
        auto* lbl = new QLabel(title, gb);
        lbl->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(colors::TEXT_SECONDARY()));
        lbl->setMinimumWidth(40);
        label_out = lbl;
        row->addWidget(lbl);
        target = new QDateEdit(def, gb);
        target->setCalendarPopup(true);
        target->setDisplayFormat("yyyy-MM-dd");
        target->setMinimumDate(default_min);
        target->setMaximumDate(default_max);
        target->setStyleSheet(combo_qss());
        connect(target, &QDateEdit::dateChanged, this, &SurfaceControlPanel::on_dates_changed);
        row->addWidget(target, 1);
        l->addLayout(row);
    };
    build_date_row(tr("Start:"), start_edit_, start_lbl_, state_.start_date);
    build_date_row(tr("End:"), end_edit_, end_lbl_, state_.end_date);
    end_edit_->setToolTip(
        tr("Fetched option and futures surfaces are of this one day, or of the last session before it."));

    // Lookback presets
    auto* presets = new QHBoxLayout();
    presets->setSpacing(4);
    auto add_preset = [&](const QString& text, int days, QToolButton*& target) {
        target = new QToolButton(gb);
        target->setText(text);
        target->setStyleSheet(small_btn_qss());
        connect(target, &QToolButton::clicked, this, [this, days]() { on_lookback_preset(days); });
        presets->addWidget(target);
    };
    add_preset("1D", 1, lb_1d_);
    add_preset("5D", 5, lb_5d_);
    add_preset("1M", 30, lb_1m_);
    add_preset("3M", 90, lb_3m_);
    add_preset("1Y", 365, lb_1y_);
    presets->addStretch();
    l->addLayout(presets);

    return gb;
}

QGroupBox* SurfaceControlPanel::build_options_section() {
    auto* gb = new QGroupBox(tr("OPTION FILTERS"), this);
    gb->setStyleSheet(section_title_qss());
    auto* l = new QVBoxLayout(gb);
    l->setContentsMargins(8, 12, 8, 8);
    l->setSpacing(6);

    auto build_spin_row = [&](const QString& title, int min_v, int max_v, int initial, QSpinBox*& target,
                              QLabel*& label_out, const QString& suffix = QString()) {
        auto* row = new QHBoxLayout();
        row->setSpacing(6);
        auto* lbl = new QLabel(title, gb);
        lbl->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(colors::TEXT_SECONDARY()));
        lbl->setMinimumWidth(110);
        label_out = lbl;
        row->addWidget(lbl);
        target = new QSpinBox(gb);
        target->setRange(min_v, max_v);
        target->setValue(initial);
        if (!suffix.isEmpty())
            target->setSuffix(suffix);
        target->setStyleSheet(combo_qss());
        row->addWidget(target, 1);
        l->addLayout(row);
    };

    build_spin_row(tr("Strike window:"), 1, 100, state_.strike_window_pct, strike_window_spin_, strike_window_lbl_,
                   "%");
    connect(strike_window_spin_, QOverload<int>::of(&QSpinBox::valueChanged), this,
            &SurfaceControlPanel::on_strike_window_changed);

    build_spin_row(tr("DTE min (days):"), 0, 3650, state_.dte_min, dte_min_spin_, dte_min_lbl_);
    build_spin_row(tr("DTE max (days):"), 1, 3650, state_.dte_max, dte_max_spin_, dte_max_lbl_);
    connect(dte_min_spin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SurfaceControlPanel::on_dte_changed);
    connect(dte_max_spin_, QOverload<int>::of(&QSpinBox::valueChanged), this, &SurfaceControlPanel::on_dte_changed);
    strike_window_spin_->setToolTip(tr("Keeps the strikes within ± this % of spot from the fetched option chain."));
    dte_min_spin_->setToolTip(tr("Keeps the expiries at least this many days out from the fetched option chain."));
    dte_max_spin_->setToolTip(tr("Keeps the expiries at most this many days out from the fetched option chain."));

    auto* iv_row = new QHBoxLayout();
    iv_row->setSpacing(6);
    iv_method_lbl_ = new QLabel(tr("IV method:"), gb);
    iv_method_lbl_->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(colors::TEXT_SECONDARY()));
    iv_method_lbl_->setMinimumWidth(110);
    iv_row->addWidget(iv_method_lbl_);
    iv_method_combo_ = new QComboBox(gb);
    iv_method_combo_->addItems({"Brent", "Bisection", "Newton-Raphson"});
    iv_method_combo_->setStyleSheet(combo_qss());
    connect(iv_method_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &SurfaceControlPanel::on_iv_method_changed);
    // The Databento provider solves implied vol with its own root finder and takes
    // no method argument, so a choice here would change nothing.
    iv_method_combo_->setEnabled(false);
    iv_method_combo_->setToolTip(tr("Implied vol is solved by the data provider; the solver cannot be chosen."));
    iv_row->addWidget(iv_method_combo_, 1);
    l->addLayout(iv_row);

    return gb;
}

QGroupBox* SurfaceControlPanel::build_basket_section() {
    auto* gb = new QGroupBox(tr("BASKET"), this);
    gb->setStyleSheet(section_title_qss());
    auto* l = new QVBoxLayout(gb);
    l->setContentsMargins(8, 12, 8, 8);
    l->setSpacing(6);

    auto* input_row = new QHBoxLayout();
    input_row->setSpacing(4);
    basket_input_ = new QLineEdit(gb);
    basket_input_->setPlaceholderText(tr("Add ticker"));
    basket_input_->setStyleSheet(line_edit_qss());
    input_row->addWidget(basket_input_, 1);
    basket_add_btn_ = new QPushButton("+", gb);
    basket_add_btn_->setStyleSheet(small_btn_qss());
    basket_add_btn_->setFixedWidth(26);
    connect(basket_add_btn_, &QPushButton::clicked, this, &SurfaceControlPanel::on_basket_add);
    connect(basket_input_, &QLineEdit::returnPressed, this, &SurfaceControlPanel::on_basket_add);
    input_row->addWidget(basket_add_btn_);
    basket_remove_btn_ = new QPushButton("–", gb);
    basket_remove_btn_->setStyleSheet(small_btn_qss());
    basket_remove_btn_->setFixedWidth(26);
    connect(basket_remove_btn_, &QPushButton::clicked, this, &SurfaceControlPanel::on_basket_remove);
    input_row->addWidget(basket_remove_btn_);
    l->addLayout(input_row);

    basket_list_ = new QListWidget(gb);
    basket_list_->setStyleSheet(QString("QListWidget { background:%1; color:%2; "
                                        "border:1px solid %3; font-size:" + fincept::ui::fonts::px(-4) + "px; }"
                                        "QListWidget::item:selected { background:%4; color:%5; }")
                                    .arg(colors::BG_HOVER())
                                    .arg(colors::TEXT_PRIMARY())
                                    .arg(colors::BORDER_MED())
                                    .arg(colors::BG_RAISED())
                                    .arg(colors::TEXT_PRIMARY()));
    basket_list_->setMinimumHeight(110);
    for (const QString& t : state_.basket)
        basket_list_->addItem(t);
    l->addWidget(basket_list_);

    return gb;
}

QGroupBox* SurfaceControlPanel::build_metrics_section() {
    auto* gb = new QGroupBox(tr("METRICS"), this);
    gb->setStyleSheet(section_title_qss());
    auto* l = new QVBoxLayout(gb);
    l->setContentsMargins(8, 12, 8, 8);
    l->setSpacing(2);

    auto add_row = [&](const QString& label, QLabel*& target, QLabel*& name_out) {
        auto* row = new QHBoxLayout();
        row->setSpacing(6);
        auto* lbl = new QLabel(label, gb);
        lbl->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(colors::TEXT_SECONDARY()));
        lbl->setMinimumWidth(80);
        name_out = lbl;
        row->addWidget(lbl);
        target = new QLabel("—", gb);
        target->setStyleSheet(
            QString("color:%1; font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:bold;").arg(colors::TEXT_PRIMARY()));
        row->addWidget(target, 1, Qt::AlignRight);
        l->addLayout(row);
    };

    add_row(tr("count"), metrics_count_, metric_name_lbls_[0]);
    add_row(tr("min"), metrics_min_, metric_name_lbls_[1]);
    add_row(tr("max"), metrics_max_, metric_name_lbls_[2]);
    add_row(tr("mean"), metrics_mean_, metric_name_lbls_[3]);
    add_row(tr("median"), metrics_median_, metric_name_lbls_[4]);
    add_row(tr("std"), metrics_std_, metric_name_lbls_[5]);
    add_row(tr("skew"), metrics_skew_, metric_name_lbls_[6]);
    add_row(tr("kurt"), metrics_kurt_, metric_name_lbls_[7]);

    return gb;
}

QGroupBox* SurfaceControlPanel::build_lineage_section() {
    auto* gb = new QGroupBox(tr("LINEAGE"), this);
    gb->setStyleSheet(section_title_qss());
    auto* l = new QVBoxLayout(gb);
    l->setContentsMargins(8, 12, 8, 8);
    lineage_label_ = new QLabel("—", gb);
    lineage_label_->setWordWrap(true);
    lineage_label_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(colors::TEXT_SECONDARY()));
    l->addWidget(lineage_label_);
    return gb;
}

void SurfaceControlPanel::prefill_datasets() {
    // Static seed list, shown until set_datasets() replaces it with Databento's
    // dataset listing (SurfaceAnalyticsScreen::load_dataset_list, API key required).
    QStringList seed = {"OPRA.PILLAR", "GLBX.MDP3",   "EQUS.MINI",  "XNAS.ITCH",
                        "XNYS.PILLAR", "IFEU.IMPACT", "IFUS.IMPACT"};
    dataset_combo_->blockSignals(true);
    dataset_combo_->clear();
    for (const QString& s : seed)
        dataset_combo_->addItem(s);
    dataset_combo_->blockSignals(false);
}

void SurfaceControlPanel::set_datasets(const QStringList& datasets) {
    if (datasets.isEmpty() || !dataset_combo_)
        return;
    // The selection survives the swap (a pick the listing lacks stays selectable), so
    // state_.dataset is still right and no controls_changed is due.
    const QString current = dataset_combo_->currentText();
    dataset_combo_->blockSignals(true);
    dataset_combo_->clear();
    dataset_combo_->addItems(datasets);
    if (!current.isEmpty() && dataset_combo_->findText(current) < 0)
        dataset_combo_->addItem(current);
    dataset_combo_->setCurrentIndex(std::max(0, dataset_combo_->findText(current)));
    dataset_combo_->blockSignals(false);
}

void SurfaceControlPanel::mark_synthetic(bool on) {
    if (synthetic_ == on)
        return;
    synthetic_ = on;
    set_capability(active_type_); // re-apply the badge with the new real/synthetic state
}

void SurfaceControlPanel::set_capability(ChartType type) {
    active_type_ = type;
    const auto& cap = capability_for(type);

    // Tier badge — when the displayed data is synthetic (demo/refresh with no real
    // fetch) show DEMO regardless of the surface's *capability* tier, otherwise the
    // random sample data reads as live/COMPUTED market data.
    const SurfaceTier shown_tier = synthetic_ ? SurfaceTier::DEMO : cap.tier;
    QColor bg = tier_color(shown_tier);
    tier_badge_->setText(tier_name(shown_tier));
    tier_badge_->setStyleSheet(QString("background:%1; color:%2; font-size:" + fincept::ui::fonts::px(-5) + "px; font-weight:bold; "
                                       "padding:2px 6px; border-radius:2px;")
                                   .arg(bg.name(), colors::TEXT_ON_ACCENT()));

    // Default dataset for this surface
    if (!QString(cap.dataset).isEmpty()) {
        int idx = dataset_combo_->findText(cap.dataset);
        if (idx < 0) {
            dataset_combo_->addItem(cap.dataset);
            idx = dataset_combo_->findText(cap.dataset);
        }
        dataset_combo_->blockSignals(true);
        dataset_combo_->setCurrentIndex(idx);
        dataset_combo_->blockSignals(false);
        state_.dataset = cap.dataset;
    }

    apply_capability_visibility();

    // FETCH button enable state
    bool can_fetch = cap.tier != SurfaceTier::DEMO;
    fetch_btn_->setEnabled(can_fetch);
    fetch_btn_->setStyleSheet(fetch_btn_qss(can_fetch));
    fetch_btn_->setToolTip(can_fetch ? QString()
                                     : tr("No Databento source for this surface — "
                                          "viewing synthetic data"));

    update_lineage(QString::fromUtf8(cap.description));
}

void SurfaceControlPanel::apply_capability_visibility() {
    const auto& cap = capability_for(active_type_);
    asset_box_->setVisible(cap.needs_underlying || cap.needs_correlation_basket || cap.tier != SurfaceTier::DEMO);
    dates_box_->setVisible(cap.needs_date_range);
    options_box_->setVisible(cap.needs_strike_window || cap.needs_expiry_filter);
    basket_box_->setVisible(cap.needs_correlation_basket);
    // Option surfaces take a US option underlying: the symbol picker + quick picks.
    // The others (commodity roots, Databento parent symbols) keep the plain field.
    const bool option_underlying = QString::fromUtf8(cap.dataset) == QLatin1String("OPRA.PILLAR");
    if (symbol_edit_)
        symbol_edit_->setVisible(!option_underlying);
    if (symbol_box_)
        symbol_box_->setVisible(option_underlying);
    if (symbol_chips_)
        symbol_chips_->setVisible(option_underlying);
}

void SurfaceControlPanel::update_metrics(const std::vector<std::vector<float>>& z, const QString& units) {
    std::vector<float> flat;
    flat.reserve(64);
    for (const auto& row : z)
        for (float v : row)
            if (std::isfinite(v))
                flat.push_back(v);
    if (flat.empty()) {
        for (auto* l : {metrics_count_, metrics_min_, metrics_max_, metrics_mean_, metrics_median_, metrics_std_,
                        metrics_skew_, metrics_kurt_})
            set_metric(l, "—");
        return;
    }
    std::sort(flat.begin(), flat.end());
    const size_t count = flat.size();
    double n = (double)count;
    double sum = 0;
    for (float v : flat)
        sum += v;
    double mean = sum / n;
    double var = 0, m3 = 0, m4 = 0;
    for (float v : flat) {
        double d = v - mean;
        var += d * d;
        m3 += d * d * d;
        m4 += d * d * d * d;
    }
    var /= n;
    double std_dev = std::sqrt(var);
    double skew = (std_dev > 0) ? (m3 / n) / std::pow(std_dev, 3) : 0.0;
    double kurt = (std_dev > 0) ? (m4 / n) / std::pow(std_dev, 4) - 3.0 : 0.0;
    // Even-sized samples take the mean of the two central values; the old
    // flat[size/2] silently reported the upper middle as "median".
    const double median = (count % 2 == 0)
                              ? 0.5 * (double(flat[count / 2 - 1]) + double(flat[count / 2]))
                              : double(flat[count / 2]);

    QString suffix = units.isEmpty() ? QString() : QStringLiteral(" ") + units;
    set_metric(metrics_count_, QString::number((qint64)n));
    set_metric(metrics_min_, QString::number(flat.front(), 'f', 4) + suffix);
    set_metric(metrics_max_, QString::number(flat.back(), 'f', 4) + suffix);
    set_metric(metrics_mean_, QString::number(mean, 'f', 4) + suffix);
    set_metric(metrics_median_, QString::number(median, 'f', 4) + suffix);
    set_metric(metrics_std_, QString::number(std_dev, 'f', 4) + suffix);
    set_metric(metrics_skew_, QString::number(skew, 'f', 3));
    set_metric(metrics_kurt_, QString::number(kurt, 'f', 3));
}

void SurfaceControlPanel::update_lineage(const QString& line) {
    if (lineage_label_)
        lineage_label_->setText(line.isEmpty() ? "—" : line);
}

void SurfaceControlPanel::set_spot(double spot) {
    last_spot_ = spot;
    if (!spot_label_)
        return;
    spot_label_->setText(spot > 0 ? tr("Spot: %1").arg(spot, 0, 'f', 2) : tr("Spot: —"));
}

void SurfaceControlPanel::apply_state(const SurfaceControlsState& s) {
    state_ = s;
    if (symbol_edit_)
        symbol_edit_->setText(s.symbol);
    sync_option_symbol_picker();
    if (start_edit_ && s.start_date.isValid())
        start_edit_->setDate(s.start_date);
    if (end_edit_ && s.end_date.isValid())
        end_edit_->setDate(s.end_date);
    if (strike_window_spin_)
        strike_window_spin_->setValue(s.strike_window_pct);
    if (dte_min_spin_)
        dte_min_spin_->setValue(s.dte_min);
    if (dte_max_spin_)
        dte_max_spin_->setValue(s.dte_max);
    if (iv_method_combo_) {
        int idx = iv_method_combo_->findText(s.iv_method);
        if (idx >= 0)
            iv_method_combo_->setCurrentIndex(idx);
    }
    if (basket_list_) {
        basket_list_->clear();
        for (const QString& t : s.basket)
            basket_list_->addItem(t);
    }
}

// ── Slots ──────────────────────────────────────────────────────────────────
void SurfaceControlPanel::on_symbol_edited() {
    QString s = symbol_edit_->text().trimmed().toUpper();
    if (s == state_.symbol)
        return;
    state_.symbol = s;
    sync_option_symbol_picker();
    emit symbol_changed(s);
    emit controls_changed();
}

void SurfaceControlPanel::on_symbol_text_changed(const QString& text) {
    QString q = text.trimmed();
    if (q.size() < 1) {
        if (symbol_completer_model_)
            symbol_completer_model_->setStringList({});
        return;
    }
    pending_search_query_ = q;
    if (symbol_search_timer_)
        symbol_search_timer_->start();
}

void SurfaceControlPanel::on_search_debounce_fired() {
    if (pending_search_query_.isEmpty())
        return;
    QString query = pending_search_query_;
    QString dataset = dataset_combo_ ? dataset_combo_->currentText() : QString();
    QPointer<SurfaceControlPanel> self = this;
    DatabentoService::instance().search_symbols(query, dataset, [self, query](QStringList matches) {
        if (!self || !self->symbol_completer_model_)
            return;
        // Only apply if the query is still the freshest pending one.
        if (self->pending_search_query_ != query)
            return;
        self->symbol_completer_model_->setStringList(matches);
        if (self->symbol_completer_ && self->symbol_edit_ && self->symbol_edit_->hasFocus() && !matches.isEmpty()) {
            self->symbol_completer_->complete();
        }
    });
}

void SurfaceControlPanel::on_dataset_changed() {
    state_.dataset = dataset_combo_->currentText();
    emit controls_changed();
}

void SurfaceControlPanel::on_dates_changed() {
    state_.start_date = start_edit_->date();
    state_.end_date = end_edit_->date();
    emit controls_changed();
}

void SurfaceControlPanel::on_lookback_preset(int days) {
    QDate end = QDate::currentDate();
    QDate start = end.addDays(-days);
    end_edit_->setDate(end);
    start_edit_->setDate(start);
    // dates_changed slot will fire and emit controls_changed
}

void SurfaceControlPanel::on_strike_window_changed(int v) {
    state_.strike_window_pct = v;
    emit controls_changed();
}

void SurfaceControlPanel::on_dte_changed() {
    state_.dte_min = dte_min_spin_->value();
    state_.dte_max = dte_max_spin_->value();
    if (state_.dte_max < state_.dte_min) {
        state_.dte_max = state_.dte_min;
        dte_max_spin_->blockSignals(true);
        dte_max_spin_->setValue(state_.dte_max);
        dte_max_spin_->blockSignals(false);
    }
    emit controls_changed();
}

void SurfaceControlPanel::on_iv_method_changed() {
    state_.iv_method = iv_method_combo_->currentText();
    emit controls_changed();
}

void SurfaceControlPanel::on_basket_add() {
    QString s = basket_input_->text().trimmed().toUpper();
    if (s.isEmpty())
        return;
    if (!state_.basket.contains(s)) {
        state_.basket << s;
        basket_list_->addItem(s);
        emit controls_changed();
    }
    basket_input_->clear();
}

void SurfaceControlPanel::on_basket_remove() {
    auto items = basket_list_->selectedItems();
    if (items.isEmpty())
        return;
    for (auto* it : items) {
        state_.basket.removeAll(it->text());
        delete basket_list_->takeItem(basket_list_->row(it));
    }
    emit controls_changed();
}

void SurfaceControlPanel::on_fetch_clicked() {
    emit fetch_requested();
}

void SurfaceControlPanel::apply_dataset_range(const QDate& available_start, const QDate& available_end) {
    if (!start_edit_ || !end_edit_)
        return;
    // Cap end at *yesterday* even if Databento says today, since intraday
    // schemas finalise hours after the close.
    QDate ui_max = available_end.isValid() ? std::min(available_end, QDate::currentDate().addDays(-1))
                                           : QDate::currentDate().addDays(-1);
    QDate ui_min = available_start.isValid() ? available_start : QDate(2013, 1, 1);

    start_edit_->blockSignals(true);
    end_edit_->blockSignals(true);
    start_edit_->setMinimumDate(ui_min);
    start_edit_->setMaximumDate(ui_max);
    end_edit_->setMinimumDate(ui_min);
    end_edit_->setMaximumDate(ui_max);

    // Clamp current values into the new range
    if (state_.end_date > ui_max) {
        state_.end_date = ui_max;
        end_edit_->setDate(state_.end_date);
    }
    if (state_.start_date < ui_min) {
        state_.start_date = ui_min;
        start_edit_->setDate(state_.start_date);
    }
    if (state_.start_date > ui_max) {
        state_.start_date = ui_max.addDays(-defaults::LOOKBACK_DAYS);
        start_edit_->setDate(state_.start_date);
    }
    start_edit_->blockSignals(false);
    end_edit_->blockSignals(false);
}

void SurfaceControlPanel::set_provider_status(const QString& provider_name, const QString& provider_state,
                                              const QString& detail) {
    auto* dot = provider_dot_.value(provider_name, nullptr);
    auto* lbl = provider_state_.value(provider_name, nullptr);
    auto* dt = provider_detail_.value(provider_name, nullptr);
    if (!dot || !lbl)
        return;
    // `provider_state` is a protocol token from the caller; the pill shows a
    // translated rendering of it rather than the raw token.
    QString color = colors::TEXT_DIM();
    QString text = provider_state;
    if (provider_state == "configured") {
        color = colors::WARNING(); // amber: a key is set
        text = tr("configured");
    } else if (provider_state == "not configured") {
        text = tr("not configured");
    }
    dot->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-3) + "px;").arg(color));
    lbl->setText(text);
    lbl->setStyleSheet(QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px;").arg(color));
    if (dt)
        dt->setText(detail);
}

// ── Live language switch ─────────────────────────────────────────────────────
void SurfaceControlPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void SurfaceControlPanel::retranslateUi() {
    if (header_label_)
        header_label_->setText(tr("CONTROL PANEL"));
    if (providers_title_)
        providers_title_->setText(tr("DATA PROVIDERS"));

    // Section titles
    if (asset_box_)
        asset_box_->setTitle(tr("ASSET"));
    if (dates_box_)
        dates_box_->setTitle(tr("DATE RANGE"));
    if (options_box_)
        options_box_->setTitle(tr("OPTION FILTERS"));
    if (basket_box_)
        basket_box_->setTitle(tr("BASKET"));
    if (metrics_box_)
        metrics_box_->setTitle(tr("METRICS"));
    if (lineage_box_)
        lineage_box_->setTitle(tr("LINEAGE"));

    // Asset section
    if (symbol_edit_)
        symbol_edit_->setPlaceholderText(tr("Underlying / parent symbol"));
    if (symbol_box_) {
        symbol_box_->set_placeholder(tr("Any US stock, ETF or index"));
        symbol_box_->setToolTip(tr("Underlying of the option surfaces: any US-listed stock, ETF or index with listed "
                                   "options. Enter also tries a ticker the search does not know, e.g. XSP or DJX."));
    }
    for (QToolButton* chip : symbol_chip_btns_)
        chip->setToolTip(tr("Use %1 as the underlying").arg(chip->property("sa_symbol").toString()));
    if (dataset_lbl_)
        dataset_lbl_->setText(tr("Dataset:"));
    // Re-render the live value rather than blanking it back to a dash.
    set_spot(last_spot_);

    // Date + option field labels
    if (start_lbl_)
        start_lbl_->setText(tr("Start:"));
    if (end_lbl_)
        end_lbl_->setText(tr("End:"));
    if (end_edit_)
        end_edit_->setToolTip(
            tr("Fetched option and futures surfaces are of this one day, or of the last session before it."));
    if (strike_window_lbl_)
        strike_window_lbl_->setText(tr("Strike window:"));
    if (dte_min_lbl_)
        dte_min_lbl_->setText(tr("DTE min (days):"));
    if (dte_max_lbl_)
        dte_max_lbl_->setText(tr("DTE max (days):"));
    if (iv_method_lbl_)
        iv_method_lbl_->setText(tr("IV method:"));

    // Basket
    if (basket_input_)
        basket_input_->setPlaceholderText(tr("Add ticker"));

    // Metric name labels (declared order)
    const char* metric_names[8] = {QT_TR_NOOP("count"),  QT_TR_NOOP("min"), QT_TR_NOOP("max"),  QT_TR_NOOP("mean"),
                                   QT_TR_NOOP("median"), QT_TR_NOOP("std"), QT_TR_NOOP("skew"), QT_TR_NOOP("kurt")};
    for (int i = 0; i < 8; ++i)
        if (metric_name_lbls_[i])
            metric_name_lbls_[i]->setText(tr(metric_names[i]));

    // Footer
    if (fetch_btn_)
        fetch_btn_->setText(tr("FETCH"));
}

} // namespace fincept::surface
