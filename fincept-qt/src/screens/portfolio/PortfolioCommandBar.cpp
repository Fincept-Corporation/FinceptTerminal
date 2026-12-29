// src/screens/portfolio/PortfolioCommandBar.cpp
#include "screens/portfolio/PortfolioCommandBar.h"

#include "ui/theme/Theme.h"

#include <QAction>
#include <QApplication>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QMenu>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::screens {

struct DetailBtnDef {
    const char* label;
    portfolio::DetailView view;
};

// Neutral tab pills — color is reserved for data, not navigation.
// QT_TRANSLATE_NOOP marks the literal for lupdate under the
// PortfolioCommandBar context; runtime tr() in build_detail_tabs() resolves it.
static const DetailBtnDef kDetailButtons[] = {
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "SECTORS"), portfolio::DetailView::AnalyticsSectors},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "FUNDAMENTALS"), portfolio::DetailView::Fundamentals},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "PERF/RISK"), portfolio::DetailView::PerfRisk},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "DECISIONS"), portfolio::DetailView::Decisions},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "OPTIMIZE"), portfolio::DetailView::Optimization},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "QUANTSTATS"), portfolio::DetailView::QuantStats},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "REPORTS"), portfolio::DetailView::ReportsPme},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "INDICES"), portfolio::DetailView::Indices},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "RISK"), portfolio::DetailView::RiskMgmt},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "TAX LOTS"), portfolio::DetailView::TaxLots},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "INCOME"), portfolio::DetailView::Income},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "PLANNING"), portfolio::DetailView::Planning},
    {QT_TRANSLATE_NOOP("fincept::screens::PortfolioCommandBar", "ECONOMICS"), portfolio::DetailView::Economics},
};

// Size of the square glyph buttons (refresh, overflow): 24x22 at the default
// font size, growing with the user's font size.
static QSize icon_button_size() {
    const int fpx = ui::fonts::font_px(-1);
    return {std::max(24, fpx + 11), std::max(22, fpx + 9)};
}

PortfolioCommandBar::PortfolioCommandBar(QWidget* parent) : QWidget(parent) {
    build_ui();
}

void PortfolioCommandBar::build_ui() {
    setObjectName("portfolioCommandBar");
    setStyleSheet(QString("#portfolioCommandBar { background:%1; border-bottom:2px solid %2; }")
                      .arg(ui::colors::BG_SURFACE(), ui::colors::AMBER()));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // ── Row 1: identity + stats + refresh cluster ────────────────────────────
    row1_ = new QWidget(this);
    row1_->setMinimumHeight(32);
    row1_->setObjectName("portfolioCmdRow1");
    row1_->setStyleSheet("#portfolioCmdRow1 { background:transparent; }");
    auto* row1_layout = new QHBoxLayout(row1_);
    row1_layout->setContentsMargins(8, 0, 8, 0);
    row1_layout->setSpacing(10);
    build_row1(row1_layout);
    outer->addWidget(row1_);

    // Thin divider between rows
    auto* divider = new QWidget(this);
    divider->setFixedHeight(1);
    divider->setStyleSheet(QString("background:%1;").arg(ui::colors::BORDER_DIM()));
    outer->addWidget(divider);

    // ── Row 2: trade actions + detail tabs + AI/Agent ────────────────────────
    row2_ = new QWidget(this);
    row2_->setMinimumHeight(32);
    row2_->setObjectName("portfolioCmdRow2");
    row2_->setStyleSheet("#portfolioCmdRow2 { background:transparent; }");
    auto* row2_layout = new QHBoxLayout(row2_);
    row2_layout->setContentsMargins(8, 0, 8, 0);
    row2_layout->setSpacing(8);
    build_row2(row2_layout);
    outer->addWidget(row2_);

    // Initially hide secondary clusters until portfolios load
    trade_cluster_->hide();
    tabs_container_->hide();
    tools_cluster_->hide();
}

// ── Row 1 ────────────────────────────────────────────────────────────────────

void PortfolioCommandBar::build_row1(QHBoxLayout* layout) {
    // Portfolio selector (left-aligned). Inline NAV/P&L/DAY/POS labels were
    // dropped — they duplicated the StatsRibbon below this bar. The bar is now
    // strictly identity + actions, never KPI display.
    build_portfolio_selector();
    layout->addWidget(selector_btn_);

    layout->addStretch(1);

    // Refresh + interval + overflow (right-aligned)
    refresh_btn_ = new QPushButton("\u21BB");
    refresh_btn_->setFixedSize(icon_button_size());
    refresh_btn_->setCursor(Qt::PointingHandCursor);
    refresh_btn_->setToolTip(tr("Refresh portfolio data (F5)"));
    refresh_btn_->setAccessibleName(tr("Refresh portfolio data"));
    refresh_btn_->setObjectName("pfIconBtn");
    refresh_btn_->setShortcut(QKeySequence(QKeySequence::Refresh)); // F5 / Ctrl+R
    connect(refresh_btn_, &QPushButton::clicked, this, &PortfolioCommandBar::refresh_requested);
    layout->addWidget(refresh_btn_);

    interval_cb_ = new QComboBox;
    interval_cb_->setMinimumHeight(22);
    interval_cb_->setToolTip(tr("Auto-refresh interval"));
    interval_cb_->addItem("1m", 60000);
    interval_cb_->addItem("5m", 300000);
    interval_cb_->addItem("10m", 600000);
    interval_cb_->addItem("30m", 1800000);
    interval_cb_->addItem("1h", 3600000);
    interval_cb_->addItem("3h", 10800000);
    interval_cb_->addItem("1d", 86400000);
    connect(interval_cb_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int idx) { emit refresh_interval_changed(interval_cb_->itemData(idx).toInt()); });
    layout->addWidget(interval_cb_);

    // Overflow "⋯" menu: CSV / JSON / Import / FFN
    build_overflow_menu();
    layout->addWidget(overflow_btn_);

    apply_row1_styles();
}

void PortfolioCommandBar::build_portfolio_selector() {
    selector_btn_ = new QPushButton(tr("SELECT PORTFOLIO \u25BE"));
    selector_btn_->setMinimumHeight(24);
    selector_btn_->setMinimumWidth(180);
    selector_btn_->setMaximumWidth(260);
    selector_btn_->setCursor(Qt::PointingHandCursor);
    connect(selector_btn_, &QPushButton::clicked, this, &PortfolioCommandBar::toggle_dropdown);

    // Dropdown panel
    dropdown_ = new QWidget(this);
    dropdown_->setWindowFlags(Qt::Popup);
    dropdown_->setFixedWidth(280);
    dropdown_->setStyleSheet(
        QString("background:%1; border:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_MED()));

    auto* dd_layout = new QVBoxLayout(dropdown_);
    dd_layout->setContentsMargins(4, 4, 4, 4);
    dd_layout->setSpacing(2);

    search_edit_ = new QLineEdit;
    search_edit_->setPlaceholderText(tr("Search portfolios..."));
    search_edit_->setMinimumHeight(26);
    search_edit_->setStyleSheet(
        QString("QLineEdit { background:%1; color:%2; border:1px solid %3;"
                "  padding:0 8px; font-size:" + fincept::ui::fonts::px(-3) + "px; }"
                "QLineEdit:focus { border-color:%4; }")
            .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));
    dd_layout->addWidget(search_edit_);

    portfolio_list_ = new QListWidget;
    portfolio_list_->setFixedHeight(180);
    portfolio_list_->setStyleSheet(QString("QListWidget { background:%1; color:%2; border:none; font-size:" + fincept::ui::fonts::px(-3) + "px; }"
                                           "QListWidget::item { padding:5px 8px; }"
                                           "QListWidget::item:selected { background:%3; color:%4; }"
                                           "QListWidget::item:hover { background:%5; }")
                                       .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::AMBER_DIM(),
                                            ui::colors::TEXT_ON_ACCENT(), ui::colors::BG_HOVER()));
    dd_layout->addWidget(portfolio_list_);

    connect(portfolio_list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        QString id = item->data(Qt::UserRole).toString();
        if (!id.isEmpty()) {
            selected_id_ = id;
            update_selector_label();
            dropdown_->hide();
            dropdown_visible_ = false;
            emit portfolio_selected(id);
        }
    });

    connect(search_edit_, &QLineEdit::textChanged, this, [this](const QString& text) {
        for (int i = 0; i < portfolio_list_->count(); ++i) {
            auto* item = portfolio_list_->item(i);
            bool match = text.isEmpty() || item->text().contains(text, Qt::CaseInsensitive);
            item->setHidden(!match);
        }
    });

    auto* btn_row = new QHBoxLayout;
    btn_row->setSpacing(4);

    create_btn_ = new QPushButton(tr("+ CREATE NEW"));
    create_btn_->setMinimumHeight(24);
    create_btn_->setCursor(Qt::PointingHandCursor);
    create_btn_->setStyleSheet(QString("QPushButton { background:%1; color:%3; border:none;"
                                       "  font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:700; letter-spacing:0.5px; }"
                                       "QPushButton:hover { background:%2; }")
                                   .arg(ui::colors::AMBER(), ui::colors::WARNING(), ui::colors::TEXT_ON_ACCENT()));
    connect(create_btn_, &QPushButton::clicked, this, [this]() {
        dropdown_->hide();
        dropdown_visible_ = false;
        emit create_requested();
    });
    btn_row->addWidget(create_btn_);

    delete_btn_ = new QPushButton(tr("DELETE"));
    delete_btn_->setMinimumHeight(24);
    delete_btn_->setCursor(Qt::PointingHandCursor);
    delete_btn_->setStyleSheet(QString("QPushButton { background:transparent; color:%1; border:1px solid %1;"
                                       "  font-size:" + fincept::ui::fonts::px(-4) + "px; font-weight:700; letter-spacing:0.5px; }"
                                       "QPushButton:hover { background:%1; color:%2; }")
                                   .arg(ui::colors::NEGATIVE(), ui::colors::TEXT_ON_ACCENT()));
    connect(delete_btn_, &QPushButton::clicked, this, [this]() {
        if (!selected_id_.isEmpty()) {
            dropdown_->hide();
            dropdown_visible_ = false;
            emit delete_requested(selected_id_);
        }
    });
    btn_row->addWidget(delete_btn_);

    dd_layout->addLayout(btn_row);
    dropdown_->hide();
}

void PortfolioCommandBar::build_overflow_menu() {
    overflow_btn_ = new QToolButton(this);
    overflow_btn_->setText("\u22EF"); // horizontal ellipsis
    overflow_btn_->setFixedSize(icon_button_size());
    overflow_btn_->setCursor(Qt::PointingHandCursor);
    overflow_btn_->setToolTip(tr("More actions"));
    overflow_btn_->setPopupMode(QToolButton::InstantPopup);
    overflow_btn_->setObjectName("pfOverflowBtn");

    overflow_menu_ = new QMenu(this);
    overflow_menu_->setStyleSheet(QString("QMenu { background:%1; color:%2; border:1px solid %3;"
                                          "  padding:4px; font-size:" + fincept::ui::fonts::px(-3) + "px; }"
                                          "QMenu::item { padding:6px 16px; }"
                                          "QMenu::item:selected { background:%4; color:%5; }"
                                          "QMenu::separator { height:1px; background:%3; margin:4px 8px; }")
                                      .arg(ui::colors::BG_SURFACE(), ui::colors::TEXT_PRIMARY(),
                                           ui::colors::BORDER_DIM(), ui::colors::AMBER_DIM(),
                                           ui::colors::TEXT_ON_ACCENT()));

    export_csv_action_ = overflow_menu_->addAction(tr("Export CSV"));
    export_json_action_ = overflow_menu_->addAction(tr("Export JSON"));
    import_action_ = overflow_menu_->addAction(tr("Import JSON…"));
    overflow_menu_->addSeparator();
    ffn_action_ = overflow_menu_->addAction(tr("FFN Analysis"));
    ffn_action_->setCheckable(true);

    connect(export_csv_action_, &QAction::triggered, this, &PortfolioCommandBar::export_csv_requested);
    connect(export_json_action_, &QAction::triggered, this, &PortfolioCommandBar::export_json_requested);
    connect(import_action_, &QAction::triggered, this, &PortfolioCommandBar::import_requested);
    connect(ffn_action_, &QAction::triggered, this, &PortfolioCommandBar::ffn_toggled);

    overflow_menu_->addSeparator();
    backtest_action_ = overflow_menu_->addAction(tr("Backtest Portfolio"));
    connect(backtest_action_, &QAction::triggered, this, &PortfolioCommandBar::backtest_requested);

    overflow_menu_->addSeparator();
    settings_action_ = overflow_menu_->addAction(tr("Portfolio Settings…"));
    settings_action_->setToolTip(tr("Benchmark, risk-free rate, cash tracking, tax-lot method"));
    connect(settings_action_, &QAction::triggered, this, &PortfolioCommandBar::settings_requested);

    overflow_btn_->setMenu(overflow_menu_);
}

// ── Row 2 ────────────────────────────────────────────────────────────────────

void PortfolioCommandBar::build_row2(QHBoxLayout* layout) {
    // Left: trade cluster
    trade_cluster_ = new QWidget(this);
    trade_cluster_->setStyleSheet("background:transparent;");
    auto* trade_layout = new QHBoxLayout(trade_cluster_);
    trade_layout->setContentsMargins(0, 0, 0, 0);
    trade_layout->setSpacing(4);
    build_trade_cluster(trade_layout);
    layout->addWidget(trade_cluster_);

    // Vertical separator
    auto* sep = new QWidget(this);
    sep->setFixedSize(1, 18);
    sep->setStyleSheet(QString("background:%1;").arg(ui::colors::BORDER_MED()));
    layout->addWidget(sep);

    // Middle: detail tabs (pill-style)
    tabs_container_ = new QWidget(this);
    tabs_container_->setStyleSheet("background:transparent;");
    auto* tabs_layout = new QHBoxLayout(tabs_container_);
    tabs_layout->setContentsMargins(0, 0, 0, 0);
    tabs_layout->setSpacing(2);
    build_detail_tabs(tabs_layout);
    layout->addWidget(tabs_container_);

    layout->addStretch(1);

    // Right: AI / Agent
    tools_cluster_ = new QWidget(this);
    tools_cluster_->setStyleSheet("background:transparent;");
    auto* tools_layout = new QHBoxLayout(tools_cluster_);
    tools_layout->setContentsMargins(0, 0, 0, 0);
    tools_layout->setSpacing(4);
    build_tools_cluster(tools_layout);
    layout->addWidget(tools_cluster_);

    apply_row2_styles();
}

void PortfolioCommandBar::add_tool(QWidget* tool) {
    if (!tool || !tools_cluster_ || !tools_cluster_->layout())
        return;
    tool->setParent(tools_cluster_);
    tools_cluster_->layout()->addWidget(tool);
}

void PortfolioCommandBar::build_trade_cluster(QHBoxLayout* layout) {
    auto make_trade_btn = [&](QPushButton*& out, const QString& text, const char* accent, auto signal) {
        out = new QPushButton(text);
        out->setMinimumHeight(22);
        out->setMinimumWidth(48);
        out->setCursor(Qt::PointingHandCursor);
        out->setProperty("accent", QString(accent));
        connect(out, &QPushButton::clicked, this, signal);
        layout->addWidget(out);
    };

    make_trade_btn(buy_btn_, tr("BUY"), ui::colors::POSITIVE(), &PortfolioCommandBar::buy_requested);
    make_trade_btn(sell_btn_, tr("SELL"), ui::colors::NEGATIVE(), &PortfolioCommandBar::sell_requested);
    make_trade_btn(div_btn_, tr("DIV"), ui::colors::CYAN(), &PortfolioCommandBar::dividend_requested);
    make_trade_btn(cash_btn_, tr("CASH"), ui::colors::INFO(), &PortfolioCommandBar::cash_requested);
    make_trade_btn(split_btn_, tr("SPLIT"), ui::colors::WARNING(), &PortfolioCommandBar::split_requested);
    cash_btn_->setToolTip(tr("Record a deposit, withdrawal, fee, tax payment or interest"));
    cash_btn_->setAccessibleName(cash_btn_->toolTip());
    split_btn_->setToolTip(tr("Record a stock split or reverse split"));
    split_btn_->setAccessibleName(split_btn_->toolTip());

    // Power-user keys. "DIV" in particular is unguessable from the label alone.
    buy_btn_->setShortcut(QKeySequence(QStringLiteral("Ctrl+B")));
    buy_btn_->setToolTip(tr("Buy / add to a position  (Ctrl+B)"));
    buy_btn_->setAccessibleName(tr("Buy or add to a position"));
    sell_btn_->setShortcut(QKeySequence(QStringLiteral("Ctrl+S")));
    sell_btn_->setToolTip(tr("Sell / trim a position  (Ctrl+S)"));
    sell_btn_->setAccessibleName(tr("Sell or trim a position"));
    div_btn_->setShortcut(QKeySequence(QStringLiteral("Ctrl+D")));
    div_btn_->setToolTip(tr("Record a dividend payment  (Ctrl+D)"));
    div_btn_->setAccessibleName(tr("Record a dividend payment"));
}

void PortfolioCommandBar::build_detail_tabs(QHBoxLayout* layout) {
    for (const auto& def : kDetailButtons) {
        // Translate the English source label at the call site so lupdate sees
        // all 9 literals; the static array stores the source key for stable
        // wiring (property("detailView") + signal).
        const QString label = tr(def.label);
        auto* btn = new QPushButton(label);
        btn->setMinimumHeight(22);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setProperty("detailView", static_cast<int>(def.view));
        btn->setObjectName("pfTab");
        connect(btn, &QPushButton::clicked, this, [this, view = def.view]() { emit detail_view_selected(view); });
        layout->addWidget(btn);
        detail_btns_.append(btn);
    }
}

void PortfolioCommandBar::build_tools_cluster(QHBoxLayout* layout) {
    auto make_tool_btn = [&](QPushButton*& out, const QString& text, const char* accent, auto signal) {
        out = new QPushButton(text);
        out->setMinimumHeight(22);
        out->setMinimumWidth(52);
        out->setCursor(Qt::PointingHandCursor);
        out->setProperty("accent", QString(accent));
        out->setObjectName("pfToolBtn");
        connect(out, &QPushButton::clicked, this, signal);
        layout->addWidget(out);
    };

    // AI = AMBER (brand action). AGENT = CYAN (info-tier).
    // Custom hex colors (#9D4EDD purple, #00D4AA teal) violated DESIGN_SYSTEM
    // colour discipline — only AMBER/CYAN/POSITIVE/NEGATIVE/WARNING are allowed.
    make_tool_btn(ai_btn_, tr("AI"), ui::colors::AMBER(), &PortfolioCommandBar::ai_analyze_requested);
    make_tool_btn(agent_btn_, tr("AGENT"), ui::colors::CYAN(), &PortfolioCommandBar::agent_run_requested);

    ai_btn_->setToolTip(tr("Open AI analysis of this portfolio"));
    ai_btn_->setAccessibleName(ai_btn_->toolTip());
    agent_btn_->setToolTip(tr("Run a configured research agent against this portfolio"));
    agent_btn_->setAccessibleName(agent_btn_->toolTip());
}

// ── Styling ──────────────────────────────────────────────────────────────────

void PortfolioCommandBar::apply_row1_styles() {
    // Also runs on every appearance change (refresh_theme): set only a changed sheet.
    const auto set_css = [](QWidget* w, const QString& css) {
        if (w && w->styleSheet() != css)
            w->setStyleSheet(css);
    };
    set_css(selector_btn_,
        QString("QPushButton { background:%1; color:%2; border:1px solid %3;"
                "  padding:0 12px; font-size:" + fincept::ui::fonts::px(-3) + "px; font-weight:700; letter-spacing:0.5px; text-align:left; }"
                "QPushButton:hover { border-color:%4; color:%4; }")
            .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(), ui::colors::AMBER()));

    set_css(refresh_btn_, QString("QPushButton#pfIconBtn { background:transparent; color:%1;"
                                        "  border:1px solid %2; font-size:" + fincept::ui::fonts::px(-1) + "px; }"
                                        "QPushButton#pfIconBtn:hover { border-color:%1; color:%1; }"
                                        "QPushButton#pfIconBtn:disabled { color:%3; }")
                                    .arg(ui::colors::AMBER(), ui::colors::BORDER_MED(), ui::colors::TEXT_TERTIARY()));

    set_css(interval_cb_,
        QString("QComboBox { background:%1; color:%2; border:1px solid %3;"
                "  padding:0 6px; font-size:" + fincept::ui::fonts::px(-3) + "px; font-weight:600; min-width:42px; }"
                "QComboBox::drop-down { border:none; width:14px; }"
                "QComboBox QAbstractItemView { background:%1; color:%2; selection-background-color:%4;"
                "  selection-color:%5; }")
            .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_SECONDARY(), ui::colors::BORDER_DIM(),
                 ui::colors::AMBER_DIM(), ui::colors::TEXT_ON_ACCENT()));

    set_css(overflow_btn_,
        QString("QToolButton#pfOverflowBtn { background:transparent; color:%1; border:1px solid %2;"
                "  font-size:" + fincept::ui::fonts::px(0) + "px; font-weight:700; padding-bottom:4px; }"
                "QToolButton#pfOverflowBtn:hover { border-color:%3; color:%3; }"
                "QToolButton#pfOverflowBtn::menu-indicator { image:none; width:0; }")
            .arg(ui::colors::TEXT_SECONDARY(), ui::colors::BORDER_MED(), ui::colors::AMBER()));
}

void PortfolioCommandBar::apply_row2_styles() {
    // Also runs on every appearance change (refresh_theme): set only a changed sheet.
    const auto set_css = [](QWidget* w, const QString& css) {
        if (w && w->styleSheet() != css)
            w->setStyleSheet(css);
    };
    auto trade_style = [&set_css](QPushButton* btn, const QString& accent, const QString& fg) {
        // :disabled — SELL / DIV are disabled on an empty book (set_has_holdings) and must look it.
        set_css(btn, QString("QPushButton { background:%1; color:%2; border:none;"
                                   "  padding:0 10px; font-size:" + fincept::ui::fonts::px(-3) + "px; font-weight:700; letter-spacing:0.5px; }"
                                   "QPushButton:hover { background:%1; opacity:0.85; }"
                                   "QPushButton:disabled { background:transparent; color:%3; border:1px solid %4; }")
                               .arg(accent, fg, ui::colors::TEXT_TERTIARY(), ui::colors::BORDER_DIM()));
    };
    trade_style(buy_btn_, ui::colors::POSITIVE(), ui::colors::TEXT_ON_ACCENT());
    trade_style(sell_btn_, ui::colors::NEGATIVE(), ui::colors::TEXT_ON_ACCENT());
    trade_style(div_btn_, ui::colors::CYAN(), ui::colors::TEXT_ON_ACCENT());
    trade_style(cash_btn_, ui::colors::INFO(), ui::colors::contrast_text_on(QColor(ui::colors::INFO())).name());
    trade_style(split_btn_, ui::colors::WARNING(), ui::colors::contrast_text_on(QColor(ui::colors::WARNING())).name());

    // Neutral square tabs — color reserved for data, not navigation.
    // DESIGN_SYSTEM rule: no rounded corners on any element.
    const QString tab_qss =
        QString("QPushButton#pfTab { background:transparent; color:%1; border:1px solid transparent;"
                "  padding:0 10px; font-size:" + fincept::ui::fonts::px(-3) + "px; font-weight:600; letter-spacing:0.4px; }"
                "QPushButton#pfTab:hover { color:%2; background:%3; }"
                "QPushButton#pfTab[active=\"true\"] { color:%4; background:%5; border-color:%4; }")
            .arg(ui::colors::TEXT_SECONDARY(), ui::colors::TEXT_PRIMARY(), ui::colors::BG_HOVER(), ui::colors::AMBER(),
                 ui::colors::ACCENT_BG());
    for (auto* btn : detail_btns_) {
        set_css(btn, tab_qss);
    }

    auto tool_style = [&set_css](QPushButton* btn, const char* accent) {
        set_css(btn, QString("QPushButton#pfToolBtn { background:transparent; color:%1; border:1px solid %1;"
                                   "  padding:0 10px; font-size:" + fincept::ui::fonts::px(-3) + "px; font-weight:700;"
                                   "  letter-spacing:0.5px; }"
                                   "QPushButton#pfToolBtn:hover { background:%1; color:%4; }"
                                   "QPushButton#pfToolBtn:disabled { background:transparent; color:%2; border-color:%3; }")
                               .arg(accent, ui::colors::TEXT_TERTIARY(), ui::colors::BORDER_DIM(),
                                    ui::colors::TEXT_ON_ACCENT()));
    };
    tool_style(ai_btn_, ui::colors::AMBER());
    tool_style(agent_btn_, ui::colors::CYAN());
}

// ── Dropdown ─────────────────────────────────────────────────────────────────

void PortfolioCommandBar::toggle_dropdown() {
    // Track the popup's *actual* visibility rather than a local flag. The
    // dropdown is a Qt::Popup: clicking outside it closes it and swallows the
    // click, so the flag stayed true and the next click on the selector merely
    // flipped it back to false — the user had to click twice to reopen.
    const bool currently_visible = dropdown_->isVisible();
    dropdown_visible_ = !currently_visible;
    if (dropdown_visible_) {
        QPoint pos = selector_btn_->mapToGlobal(QPoint(0, selector_btn_->height()));
        dropdown_->move(pos);
        dropdown_->show();
        search_edit_->clear(); // resets the row filter from the previous open
        search_edit_->setFocus();
    } else {
        dropdown_->hide();
    }
}

void PortfolioCommandBar::update_selector_label() {
    for (const auto& p : portfolios_) {
        if (p.id == selected_id_) {
            selector_btn_->setText(QString("%1 (%2)  \u25BE").arg(p.name.toUpper(), p.currency));
            return;
        }
    }
    selector_btn_->setText(tr("SELECT PORTFOLIO \u25BE"));
}

// ── Public setters ───────────────────────────────────────────────────────────

void PortfolioCommandBar::set_portfolios(const QVector<portfolio::Portfolio>& portfolios) {
    portfolios_ = portfolios;
    portfolio_list_->clear();
    for (const auto& p : portfolios) {
        auto* item = new QListWidgetItem(QString("%1  (%2)").arg(p.name, p.currency));
        item->setData(Qt::UserRole, p.id);
        portfolio_list_->addItem(item);
    }
    update_selector_label();
}

void PortfolioCommandBar::set_selected_portfolio(const portfolio::Portfolio& p) {
    selected_id_ = p.id;
    update_selector_label();
}

void PortfolioCommandBar::set_refreshing(bool refreshing) {
    refresh_btn_->setEnabled(!refreshing);
    // "\u2026" while refreshing: the hourglass (U+23F3) is missing from the terminal fonts and
    // rendered as an empty box.
    refresh_btn_->setText(refreshing ? QStringLiteral("\u2026") : QStringLiteral("\u21BB"));
}

void PortfolioCommandBar::set_detail_view(std::optional<portfolio::DetailView> view) {
    active_detail_ = view;
    for (auto* btn : detail_btns_) {
        auto btn_view = static_cast<portfolio::DetailView>(btn->property("detailView").toInt());
        const bool active = view.has_value() && *view == btn_view;
        // Re-polish only the tabs whose state changes: re-polishing all eleven on every
        // switch (each a style-sheet re-evaluation) stalled the click for ~0.5 s.
        if (btn->property("active").toBool() == active)
            continue;
        btn->setProperty("active", active);
        btn->style()->unpolish(btn);
        btn->style()->polish(btn);
    }
}

void PortfolioCommandBar::set_has_selection(bool has) {
    trade_cluster_->setVisible(has);
    tabs_container_->setVisible(has);
    tools_cluster_->setVisible(has);
}

void PortfolioCommandBar::set_has_portfolios(bool has) {
    has_portfolios_ = has;
    trade_cluster_->setVisible(false);
    tabs_container_->setVisible(false);
    tools_cluster_->setVisible(false);
    if (!has) {
        selector_btn_->setText(tr("NO PORTFOLIOS \u2014 CREATE ONE \u25BE"));
    }
}

void PortfolioCommandBar::set_has_holdings(bool has) {
    if (has == has_holdings_)
        return;
    has_holdings_ = has;
    if (has)
        retranslateUi(); // puts the normal tooltips back, then applies the enabled state
    else
        apply_holdings_state();
}

void PortfolioCommandBar::apply_holdings_state() {
    const QString why = tr("Add a position first");
    for (QPushButton* b : {sell_btn_, div_btn_, split_btn_, ai_btn_, agent_btn_}) {
        if (!b)
            continue;
        b->setEnabled(has_holdings_);
        if (!has_holdings_)
            b->setToolTip(why);
    }
    for (QAction* a : {ffn_action_, backtest_action_}) {
        if (!a)
            continue;
        a->setEnabled(has_holdings_);
        a->setToolTip(has_holdings_ ? QString() : why);
    }
}

void PortfolioCommandBar::set_refresh_interval(int ms) {
    for (int i = 0; i < interval_cb_->count(); ++i) {
        if (interval_cb_->itemData(i).toInt() == ms) {
            QSignalBlocker blocker(interval_cb_);
            interval_cb_->setCurrentIndex(i);
            break;
        }
    }
}

void PortfolioCommandBar::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void PortfolioCommandBar::retranslateUi() {
    // Row 1 — selector label depends on portfolio state.
    // NOTE: the source strings must match build_portfolio_selector() /
    // update_selector_label() byte-for-byte, otherwise lupdate emits a second
    // near-duplicate entry and one of the two is left untranslated.
    if (has_portfolios_ && !selected_id_.isEmpty()) {
        update_selector_label(); // re-emits "%1 (%2)  ▾" with the current portfolio
    } else if (has_portfolios_) {
        selector_btn_->setText(tr("SELECT PORTFOLIO ▾"));
    } else if (selector_btn_) {
        selector_btn_->setText(tr("NO PORTFOLIOS — CREATE ONE ▾"));
    }

    if (search_edit_)
        search_edit_->setPlaceholderText(tr("Search portfolios..."));
    if (create_btn_)
        create_btn_->setText(tr("+ CREATE NEW"));
    if (delete_btn_)
        delete_btn_->setText(tr("DELETE"));
    if (refresh_btn_) {
        refresh_btn_->setToolTip(tr("Refresh portfolio data (F5)"));
        refresh_btn_->setAccessibleName(tr("Refresh portfolio data"));
    }
    if (interval_cb_)
        interval_cb_->setToolTip(tr("Auto-refresh interval"));
    if (overflow_btn_)
        overflow_btn_->setToolTip(tr("More actions"));

    if (export_csv_action_)
        export_csv_action_->setText(tr("Export CSV"));
    if (export_json_action_)
        export_json_action_->setText(tr("Export JSON"));
    if (import_action_)
        import_action_->setText(tr("Import JSON…"));
    if (ffn_action_)
        ffn_action_->setText(tr("FFN Analysis"));
    if (backtest_action_) // was omitted — stayed English after a language switch
        backtest_action_->setText(tr("Backtest Portfolio"));
    if (settings_action_)
        settings_action_->setText(tr("Portfolio Settings…"));
    if (cash_btn_) {
        cash_btn_->setText(tr("CASH"));
        cash_btn_->setToolTip(tr("Record a deposit, withdrawal, fee, tax payment or interest"));
    }
    if (split_btn_) {
        split_btn_->setText(tr("SPLIT"));
        split_btn_->setToolTip(tr("Record a stock split or reverse split"));
    }

    // Row 2 trade cluster
    if (buy_btn_) {
        buy_btn_->setText(tr("BUY"));
        buy_btn_->setToolTip(tr("Buy / add to a position  (Ctrl+B)"));
        buy_btn_->setAccessibleName(tr("Buy or add to a position"));
    }
    if (sell_btn_) {
        sell_btn_->setText(tr("SELL"));
        sell_btn_->setToolTip(tr("Sell / trim a position  (Ctrl+S)"));
        sell_btn_->setAccessibleName(tr("Sell or trim a position"));
    }
    if (div_btn_) {
        div_btn_->setText(tr("DIV"));
        div_btn_->setToolTip(tr("Record a dividend payment  (Ctrl+D)"));
        div_btn_->setAccessibleName(tr("Record a dividend payment"));
    }
    if (ai_btn_) {
        ai_btn_->setText(tr("AI"));
        ai_btn_->setToolTip(tr("Open AI analysis of this portfolio"));
        ai_btn_->setAccessibleName(ai_btn_->toolTip());
    }
    if (agent_btn_) {
        agent_btn_->setText(tr("AGENT"));
        agent_btn_->setToolTip(tr("Run a configured research agent against this portfolio"));
        agent_btn_->setAccessibleName(agent_btn_->toolTip());
    }

    // Row 2 detail tabs — populated in kDetailButtons order, so iterate by index.
    constexpr int kDetailCount = static_cast<int>(sizeof(kDetailButtons) / sizeof(kDetailButtons[0]));
    for (int i = 0; i < detail_btns_.size() && i < kDetailCount; ++i) {
        detail_btns_[i]->setText(tr(kDetailButtons[i].label));
    }

    // The tooltips above are the enabled ones; re-apply the empty-book state on top.
    apply_holdings_state();
}

void PortfolioCommandBar::refresh_theme() {
    // build_ui() sets this exact text before the children exist; PortfolioScreen calls
    // refresh_theme() right after construction, and re-applying unchanged text re-styled
    // the whole bar. Only a changed theme needs it.
    const QString bar_css = QString("#portfolioCommandBar { background:%1; border-bottom:2px solid %2; }")
                                .arg(ui::colors::BG_SURFACE(), ui::colors::AMBER());
    if (styleSheet() != bar_css)
        setStyleSheet(bar_css);

    apply_row1_styles();
    apply_row2_styles();
    refresh_btn_->setFixedSize(icon_button_size());
    overflow_btn_->setFixedSize(icon_button_size());

    const QString dropdown_css =
        QString("background:%1; border:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_MED());
    if (dropdown_->styleSheet() != dropdown_css)
        dropdown_->setStyleSheet(dropdown_css);
}

} // namespace fincept::screens
