// src/screens/ma_analytics/MAAnalyticsScreen.cpp
#include "screens/ma_analytics/MAAnalyticsScreen.h"

#include "core/i18n/CatalogTexts.h"
#include "core/logging/Logger.h"
#include "core/session/ScreenStateManager.h"
#include "screens/ma_analytics/MAModulePanel.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QSet>
#include <QSplitter>

#include <algorithm>

namespace fincept::screens {

using namespace fincept::services::ma;

// ── Constructor ──────────────────────────────────────────────────────────────
MAAnalyticsScreen::MAAnalyticsScreen(QWidget* parent) : QWidget(parent) {
    modules_ = all_modules();
    build_ui();
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this,
            [this](const ui::ThemeTokens&) { refresh_theme(); });
    refresh_theme();
    LOG_DEBUG("MAAnalytics", "Screen constructed");
}

// ── Visibility lifecycle ─────────────────────────────────────────────────────
void MAAnalyticsScreen::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (first_show_) {
        first_show_ = false;
        // active_index_ is 0 unless restore_state() already chose a module.
        on_module_selected(active_index_);
    }
    LOG_DEBUG("MAAnalytics", "Screen shown");
}

void MAAnalyticsScreen::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    LOG_DEBUG("MAAnalytics", "Screen hidden");
}

// ── Live language switch ─────────────────────────────────────────────────────
void MAAnalyticsScreen::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(e);
}

void MAAnalyticsScreen::retranslateUi() {
    // Top bar (module quick-buttons carry data short_label — not translated)
    if (brand_label_)
        brand_label_->setText(tr("M&A ANALYTICS"));
    if (ready_label_)
        ready_label_->setText(tr("READY"));
    if (subtitle_label_)
        subtitle_label_->setText(tr("CORPORATE FINANCE TOOLKIT"));

    // Sidebar / right-panel section headers
    if (modules_title_)
        modules_title_->setText(tr("MODULES"));
    if (info_title_)
        info_title_->setText(tr("MODULE INFO"));
    if (cap_header_)
        cap_header_->setText(tr("CAPABILITIES"));
    if (stats_title_)
        stats_title_->setText(tr("QUICK STATS"));

    // Quick-stat name labels
    if (stat_total_modules_lbl_)
        stat_total_modules_lbl_->setText(tr("Total Modules"));
    if (stat_valuation_methods_lbl_)
        stat_valuation_methods_lbl_->setText(tr("Categories"));
    if (stat_python_scripts_lbl_)
        stat_python_scripts_lbl_->setText(tr("Capabilities"));
    if (stat_analysis_tools_lbl_)
        stat_analysis_tools_lbl_->setText(tr("Engine"));

    if (tips_label_)
        tips_label_->setText(tr("Click sidebar modules to switch views. Every result has COPY, CSV, PNG and "
                                "ADD TO REPORT above it."));

    // Status bar
    if (status_module_lbl_)
        status_module_lbl_->setText(tr("MODULE:"));
    if (status_engine_lbl_)
        status_engine_lbl_->setText(tr("ENGINE:"));
    if (status_status_lbl_)
        status_status_lbl_->setText(tr("STATUS:"));
    if (status_ready_val_)
        status_ready_val_->setText(tr("READY"));

    // Module names and their categories
    for (int i = 0; i < modules_.size(); ++i) {
        const QString label = i18n::catalog_text(modules_[i].label);
        if (i < module_buttons_.size()) {
            module_buttons_[i]->setText(label);
            module_buttons_[i]->setAccessibleName(tr("%1 module").arg(label));
        }
        if (i < quick_buttons_.size()) {
            quick_buttons_[i]->setToolTip(label);
            quick_buttons_[i]->setAccessibleName(label);
        }
    }
    for (QLabel* l : findChildren<QLabel*>(QStringLiteral("maCategoryLabel")))
        l->setText(i18n::catalog_text(l->property("category").toString()));

    // Right-panel category line
    update_right_panel();
}

// ── Build UI ─────────────────────────────────────────────────────────────────
void MAAnalyticsScreen::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Top nav bar
    root->addWidget(build_top_bar());

    // 3-panel body
    auto* body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);

    left_panel_ = build_left_sidebar();
    body->addWidget(left_panel_);

    // Center content stack: one empty slot per module; ensure_panel() swaps the
    // real panel in the first time a module is shown.
    content_stack_ = new QStackedWidget(this);
    content_stack_->setObjectName("maContentStack");
    panels_.fill(nullptr, modules_.size());
    for (int i = 0; i < modules_.size(); ++i)
        content_stack_->addWidget(new QWidget(content_stack_));
    body->addWidget(content_stack_, 1);

    right_panel_ = build_right_sidebar();
    body->addWidget(right_panel_);

    auto* body_widget = new QWidget(this);
    body_widget->setLayout(body);
    root->addWidget(body_widget, 1);

    // Status bar
    status_bar_ = build_status_bar();
    root->addWidget(status_bar_);
}

// ── Top Nav Bar ──────────────────────────────────────────────────────────────
QWidget* MAAnalyticsScreen::build_top_bar() {
    auto* bar = new QWidget(this);
    bar->setMinimumHeight(44);
    top_bar_ = bar;

    auto* hl = new QHBoxLayout(bar);
    hl->setContentsMargins(12, 0, 12, 0);
    hl->setSpacing(12);

    // Branding badge
    brand_label_ = new QLabel(tr("M&A ANALYTICS"), bar);
    brand_label_->setFixedHeight(22);
    hl->addWidget(brand_label_);

    // Divider
    auto* div = new QWidget(bar);
    div->setFixedSize(1, 20);
    div->setObjectName("maTopDivider");
    hl->addWidget(div);

    // Module quick selector buttons
    for (int i = 0; i < modules_.size(); ++i) {
        const auto& mod = modules_[i];
        auto* btn = new QPushButton(mod.short_label, bar);
        btn->setToolTip(i18n::catalog_text(mod.label));
        btn->setAccessibleName(i18n::catalog_text(mod.label));
        btn->setCursor(Qt::PointingHandCursor);
        btn->setFixedHeight(22);
        connect(btn, &QPushButton::clicked, this, [this, i]() { on_module_selected(i); });
        hl->addWidget(btn);
        quick_buttons_.append(btn);
    }

    hl->addStretch(1);

    // Ready badge
    ready_label_ = new QLabel(tr("READY"), bar);
    ready_label_->setFixedHeight(22);
    hl->addWidget(ready_label_);

    subtitle_label_ = new QLabel(tr("CORPORATE FINANCE TOOLKIT"), bar);
    hl->addWidget(subtitle_label_);

    return bar;
}

// ── Left Sidebar ─────────────────────────────────────────────────────────────
QWidget* MAAnalyticsScreen::build_left_sidebar() {
    auto* panel = new QWidget(this);
    panel->setFixedWidth(std::max(200, QFontMetrics(ui::fonts::font(-1, QFont::Bold)).horizontalAdvance(QString(20, QLatin1Char('M'))) + 28));

    auto* vl = new QVBoxLayout(panel);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    // Header
    auto* header = new QWidget(panel);
    header->setMinimumHeight(36);
    header->setObjectName("maLeftHeader");
    auto* hhl = new QHBoxLayout(header);
    hhl->setContentsMargins(12, 0, 12, 0);
    modules_title_ = new QLabel(tr("MODULES"), header);
    hhl->addWidget(modules_title_);
    hhl->addStretch();
    vl->addWidget(header);

    // Scrollable module list
    auto* scroll = new QScrollArea(panel);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet("QScrollArea { border:none; background:transparent; }");

    auto* list_widget = new QWidget(scroll);
    left_items_layout_ = new QVBoxLayout(list_widget);
    left_items_layout_->setContentsMargins(0, 8, 0, 8);
    left_items_layout_->setSpacing(0);

    QString last_cat;
    for (int i = 0; i < modules_.size(); ++i) {
        const auto& mod = modules_[i];

        // Category header
        if (mod.category != last_cat) {
            last_cat = mod.category;
            auto* cat_label = new QLabel(i18n::catalog_text(mod.category), list_widget);
            cat_label->setObjectName("maCategoryLabel");
            cat_label->setProperty("category", mod.category);
            left_items_layout_->addWidget(cat_label);
        }

        // Module button
        auto* btn = new QPushButton(i18n::catalog_text(mod.label), list_widget);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setAccessibleName(tr("%1 module").arg(i18n::catalog_text(mod.label)));
        connect(btn, &QPushButton::clicked, this, [this, i]() { on_module_selected(i); });
        left_items_layout_->addWidget(btn);
        module_buttons_.append(btn);
    }

    left_items_layout_->addStretch();
    scroll->setWidget(list_widget);
    vl->addWidget(scroll, 1);

    return panel;
}

// ── Right Sidebar ────────────────────────────────────────────────────────────
QWidget* MAAnalyticsScreen::build_right_sidebar() {
    auto* panel = new QWidget(this);
    panel->setFixedWidth(std::max(220, QFontMetrics(ui::fonts::font(-2)).horizontalAdvance(QString(28, QLatin1Char('M')))));

    auto* vl = new QVBoxLayout(panel);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    // Header
    auto* header = new QWidget(panel);
    header->setMinimumHeight(36);
    header->setObjectName("maRightHeader");
    auto* hhl = new QHBoxLayout(header);
    hhl->setContentsMargins(12, 0, 12, 0);
    info_title_ = new QLabel(tr("MODULE INFO"), header);
    hhl->addWidget(info_title_);
    hhl->addStretch();
    vl->addWidget(header);

    // Content area
    auto* scroll = new QScrollArea(panel);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet("QScrollArea { border:none; background:transparent; }");

    auto* content = new QWidget(scroll);
    auto* cl = new QVBoxLayout(content);
    cl->setContentsMargins(8, 8, 8, 8);
    cl->setSpacing(8);

    // Module info card
    auto* info_card = new QWidget(content);
    info_card->setObjectName("maInfoCard");
    auto* icl = new QVBoxLayout(info_card);
    icl->setContentsMargins(8, 8, 8, 8);
    icl->setSpacing(4);

    right_title_ = new QLabel(content);
    icl->addWidget(right_title_);

    right_category_ = new QLabel(content);
    icl->addWidget(right_category_);
    cl->addWidget(info_card);

    // Capabilities section
    cap_header_ = new QLabel(tr("CAPABILITIES"), content);
    cl->addWidget(cap_header_);

    auto* cap_container = new QWidget(content);
    capabilities_layout_ = new QVBoxLayout(cap_container);
    capabilities_layout_->setContentsMargins(0, 0, 0, 0);
    capabilities_layout_->setSpacing(4);
    cl->addWidget(cap_container);

    // Quick stats
    stats_card_ = new QWidget(content);
    auto* sl = new QVBoxLayout(stats_card_);
    sl->setContentsMargins(8, 8, 8, 8);
    sl->setSpacing(4);

    stats_title_ = new QLabel(tr("QUICK STATS"), stats_card_);
    sl->addWidget(stats_title_);

    auto add_stat = [&](const QString& label, const QString& value, QLabel*& label_out) {
        auto* row = new QWidget(stats_card_);
        row->setObjectName("maStatRow");
        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(0, 0, 0, 0);
        auto* lbl = new QLabel(label, row);
        lbl->setObjectName("maStatLabel");
        label_out = lbl;
        auto* val = new QLabel(value, row);
        val->setObjectName("maStatValue");
        rl->addWidget(lbl);
        rl->addStretch();
        rl->addWidget(val);
        sl->addWidget(row);
    };
    // These were hardcoded to "8 / 15+ / 30+ / 60+" — invented figures that
    // drifted from the module registry and could not be verified. Everything
    // shown here is now counted from the registry that drives the UI.
    QSet<QString> categories;
    int total_caps = 0;
    for (const auto& m : modules_) {
        categories.insert(m.category);
        total_caps += static_cast<int>(module_capabilities(m.id).size());
    }
    add_stat(tr("Total Modules"), QString::number(modules_.size()), stat_total_modules_lbl_);
    add_stat(tr("Categories"), QString::number(categories.size()), stat_valuation_methods_lbl_);
    add_stat(tr("Capabilities"), QString::number(total_caps), stat_python_scripts_lbl_);
    add_stat(tr("Engine"), QStringLiteral("Python + C++"), stat_analysis_tools_lbl_);
    cl->addWidget(stats_card_);

    // Tips
    tips_label_ = new QLabel(tr("Click sidebar modules to switch views. Every result has COPY, CSV, PNG and "
                                "ADD TO REPORT above it."),
                             content);
    tips_label_->setWordWrap(true);
    cl->addWidget(tips_label_);

    cl->addStretch();
    scroll->setWidget(content);
    vl->addWidget(scroll, 1);

    return panel;
}

// ── Status Bar ───────────────────────────────────────────────────────────────
QWidget* MAAnalyticsScreen::build_status_bar() {
    auto* bar = new QWidget(this);
    bar->setMinimumHeight(24);

    auto* hl = new QHBoxLayout(bar);
    hl->setContentsMargins(12, 0, 12, 0);
    hl->setSpacing(16);

    auto add_item = [&](const QString& label, const QString& value, const QString& obj_name, QLabel*& label_out,
                        QLabel** value_out = nullptr) {
        auto* lbl = new QLabel(label, bar);
        lbl->setObjectName("maStatusLabel");
        label_out = lbl;
        hl->addWidget(lbl);
        auto* val = new QLabel(value, bar);
        val->setObjectName(obj_name);
        if (value_out)
            *value_out = val;
        hl->addWidget(val);
    };

    add_item(tr("MODULE:"), QString::fromUtf8("\xe2\x80\x94"), "maStatusModule", status_module_lbl_);
    add_item(tr("ENGINE:"), "PYTHON + C++", "maStatusEngine", status_engine_lbl_);
    hl->addStretch();
    add_item(tr("STATUS:"), tr("READY"), "maStatusReady", status_status_lbl_, &status_ready_val_);

    return bar;
}

// ── Module selection ─────────────────────────────────────────────────────────
MAModulePanel* MAAnalyticsScreen::ensure_panel(int index) {
    if (index < 0 || index >= panels_.size())
        return nullptr;
    if (!panels_[index]) {
        auto* panel = new MAModulePanel(modules_[index], content_stack_);
        // "OPEN DEAL DATABASE" on an empty comparables state.
        connect(panel, &MAModulePanel::open_module_requested, this, [this](int module_id) {
            for (int i = 0; i < modules_.size(); ++i)
                if (static_cast<int>(modules_[i].id) == module_id) {
                    on_module_selected(i);
                    return;
                }
        });
        QWidget* slot = content_stack_->widget(index);
        content_stack_->insertWidget(index, panel);
        if (slot) {
            content_stack_->removeWidget(slot);
            slot->deleteLater();
        }
        panels_[index] = panel;
    }
    return panels_[index];
}

void MAAnalyticsScreen::on_module_selected(int index) {
    if (index < 0 || index >= modules_.size())
        return;
    active_index_ = index;
    ensure_panel(index);
    content_stack_->setCurrentIndex(index);
    update_sidebar_selection();
    update_right_panel();
    // The status bar's MODULE: value was created as an em-dash and then never
    // written to — it stayed "—" no matter which module was open.
    if (status_bar_)
        if (auto* mod_val = status_bar_->findChild<QLabel*>("maStatusModule"))
            mod_val->setText(i18n::catalog_text(modules_[index].label).toUpper());
    LOG_DEBUG("MAAnalytics", QString("Switched to module: %1").arg(modules_[index].label));
    ScreenStateManager::instance().notify_changed(this);
}

void MAAnalyticsScreen::update_sidebar_selection() {
    // Module colours are brand colours chosen for the dark theme: shown through
    // legible_color() so they read on the active theme (re-run by refresh_theme).
    for (int i = 0; i < module_buttons_.size(); ++i) {
        const auto& mod = modules_[i];
        bool active = (i == active_index_);
        const QColor fg = ui::colors::legible_color(mod.color);
        module_buttons_[i]->setStyleSheet(QString("QPushButton { text-align:left; padding:8px 12px; border:none;"
                                                  "border-left:2px solid %1; color:%2;"
                                                  "font-size:%3px; font-family:%4; font-weight:%5;"
                                                  "background:%6; }"
                                                  "QPushButton:hover { background:%7; color:%8;"
                                                  "border-left:2px solid %8; }")
                                              .arg(active ? fg.name() : "transparent")
                                              .arg(active ? fg.name() : ui::colors::TEXT_SECONDARY())
                                              .arg(ui::fonts::SMALL.get())
                                              .arg(ui::fonts::DATA_FAMILY)
                                              .arg(active ? "700" : "400")
                                              .arg(active ? ui::colors::alpha(fg, 0.08) : "transparent")
                                              .arg(ui::colors::alpha(fg, 0.1))
                                              .arg(fg.name()));
    }

    // Update quick buttons
    for (int i = 0; i < quick_buttons_.size(); ++i) {
        const auto& mod = modules_[i];
        bool active = (i == active_index_);
        const QColor fg = ui::colors::legible_color(mod.color);
        quick_buttons_[i]->setStyleSheet(QString("QPushButton { color:%1; font-size:%2px; font-family:%3;"
                                                 "padding:4px 8px; border:1px solid %4;"
                                                 "background:%5; font-weight:%6; }"
                                                 "QPushButton:hover { background:%7; color:%8; }")
                                             .arg(active ? fg.name() : ui::colors::TEXT_SECONDARY())
                                             .arg(ui::fonts::TINY.get())
                                             .arg(ui::fonts::DATA_FAMILY)
                                             .arg(active ? ui::colors::alpha(fg, 0.3) : "transparent")
                                             .arg(active ? ui::colors::alpha(fg, 0.12) : "transparent")
                                             .arg(active ? "700" : "400")
                                             .arg(ui::colors::alpha(fg, 0.1))
                                             .arg(fg.name()));
    }
}

void MAAnalyticsScreen::update_right_panel() {
    const auto& mod = modules_[active_index_];
    const QColor fg = ui::colors::legible_color(mod.color);

    right_title_->setText(i18n::catalog_text(mod.label).toUpper());
    right_title_->setStyleSheet(QString("color:%1; font-size:%2px; font-weight:700; font-family:%3;")
                                    .arg(fg.name())
                                    .arg(ui::fonts::SMALL.get())
                                    .arg(ui::fonts::DATA_FAMILY));
    right_category_->setText(tr("%1 module").arg(i18n::catalog_text(mod.category)));
    right_category_->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3;")
                                       .arg(ui::colors::TEXT_SECONDARY())
                                       .arg(ui::fonts::TINY.get())
                                       .arg(ui::fonts::DATA_FAMILY));

    // Update info card border
    auto* card = right_panel_->findChild<QWidget*>("maInfoCard");
    if (card) {
        card->setStyleSheet(QString("background:%1; border:1px solid %2;"
                                    "border-left:3px solid %3;")
                                .arg(ui::colors::alpha(fg, 0.04))
                                .arg(ui::colors::alpha(fg, 0.18))
                                .arg(fg.name()));
    }

    // Update capabilities
    while (capabilities_layout_->count() > 0) {
        auto* item = capabilities_layout_->takeAt(0);
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }
    for (const auto& cap : module_capabilities(mod.id)) {
        auto* row = new QLabel(QString("> %1").arg(i18n::catalog_text(cap)));
        row->setWordWrap(true);
        row->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3;")
                               .arg(ui::colors::TEXT_PRIMARY())
                               .arg(ui::fonts::TINY.get())
                               .arg(ui::fonts::DATA_FAMILY));
        capabilities_layout_->addWidget(row);
    }
}

// ── Theme refresh ───────────────────────────────────────────────────────────
void MAAnalyticsScreen::refresh_theme() {
    // Root background
    // Only when the text differs: setStyleSheet() re-styles this whole screen even for the
    // sheet already in place, and after a theme or font change the theme manager has
    // already rewritten it (ThemeRestyle.cpp) and styles the screen once itself.
    const QString root_css = QString("background:%1;").arg(ui::colors::BG_BASE());
    if (styleSheet() != root_css)
        setStyleSheet(root_css);

    // Top bar
    if (top_bar_)
        top_bar_->setStyleSheet(QString("background:%1; border-bottom:1px solid %2;")
                                    .arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));

    // Brand badge — uses theme accent
    if (brand_label_)
        brand_label_->setStyleSheet(QString("color:%1; font-size:%2px; font-weight:700; font-family:%3;"
                                            "padding:2px 6px; background:%4;"
                                            "border:1px solid %5;")
                                        .arg(ui::colors::AMBER())
                                        .arg(ui::fonts::TINY.get())
                                        .arg(ui::fonts::DATA_FAMILY())
                                        .arg(ui::colors::alpha(ui::colors::AMBER, 0.08))
                                        .arg(ui::colors::alpha(ui::colors::AMBER, 0.25)));

    // Top bar divider
    auto* div = top_bar_ ? top_bar_->findChild<QWidget*>("maTopDivider") : nullptr;
    if (div)
        div->setStyleSheet(QString("background:%1;").arg(ui::colors::BORDER_DIM()));

    // Ready badge (a state: always green)
    if (ready_label_) {
        ready_label_->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3; padding:2px 6px;"
                                            "background:%4; border:1px solid %5;")
                                        .arg(ui::colors::SUCCESS())
                                        .arg(ui::fonts::TINY.get())
                                        .arg(ui::fonts::DATA_FAMILY())
                                        .arg(ui::colors::alpha(ui::colors::SUCCESS, 0.08))
                                        .arg(ui::colors::alpha(ui::colors::SUCCESS, 0.25)));
    }

    // Top-bar badges and quick buttons: 22px at the default font size.
    {
        const int badge_h = std::max(22, QFontMetrics(ui::fonts::font(-2, QFont::Bold)).height() + 6);
        if (brand_label_)
            brand_label_->setFixedHeight(badge_h);
        if (ready_label_)
            ready_label_->setFixedHeight(badge_h);
        for (auto* b : quick_buttons_)
            b->setFixedHeight(badge_h);
    }

    // Subtitle
    if (subtitle_label_)
        subtitle_label_->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3; letter-spacing:1px;")
                                           .arg(ui::colors::TEXT_SECONDARY())
                                           .arg(ui::fonts::TINY.get())
                                           .arg(ui::fonts::DATA_FAMILY()));

    // Both side panels are sized from the font (build_left_sidebar /
    // build_right_sidebar): a font change re-sizes them here. They kept their
    // 14 px widths at 24 px before ("Valuation Tool", "Merger Analysi").
    if (left_panel_)
        left_panel_->setFixedWidth(std::max(
            200, QFontMetrics(ui::fonts::font(-1, QFont::Bold)).horizontalAdvance(QString(20, QLatin1Char('M'))) + 28));
    if (right_panel_)
        right_panel_->setFixedWidth(
            std::max(220, QFontMetrics(ui::fonts::font(-2)).horizontalAdvance(QString(28, QLatin1Char('M')))));

    // Left panel
    if (left_panel_)
        left_panel_->setStyleSheet(QString("background:%1; border-right:1px solid %2;")
                                       .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));

    // Left header
    auto* left_hdr = left_panel_ ? left_panel_->findChild<QWidget*>("maLeftHeader") : nullptr;
    if (left_hdr)
        left_hdr->setStyleSheet(QString("border-bottom:1px solid %1;").arg(ui::colors::BORDER_DIM()));

    // Modules title — uses theme accent
    if (modules_title_)
        modules_title_->setStyleSheet(
            QString("color:%1; font-size:%2px; font-weight:700; font-family:%3; letter-spacing:1px;")
                .arg(ui::colors::AMBER())
                .arg(ui::fonts::TINY.get())
                .arg(ui::fonts::DATA_FAMILY()));

    // Category labels in sidebar
    if (left_panel_) {
        auto cat_labels = left_panel_->findChildren<QLabel*>("maCategoryLabel");
        for (auto* cat : cat_labels)
            cat->setStyleSheet(QString("color:%1; font-size:%2px; font-weight:700; font-family:%3;"
                                       "padding:8px 12px 4px 12px; letter-spacing:1px;")
                                   .arg(ui::colors::TEXT_TERTIARY())
                                   .arg(ui::fonts::TINY.get())
                                   .arg(ui::fonts::DATA_FAMILY()));
    }

    // Right panel
    if (right_panel_)
        right_panel_->setStyleSheet(QString("background:%1; border-left:1px solid %2;")
                                        .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));

    // Right header
    auto* right_hdr = right_panel_ ? right_panel_->findChild<QWidget*>("maRightHeader") : nullptr;
    if (right_hdr)
        right_hdr->setStyleSheet(QString("border-bottom:1px solid %1;").arg(ui::colors::BORDER_DIM()));

    // Info title
    if (info_title_)
        info_title_->setStyleSheet(
            QString("color:%1; font-size:%2px; font-weight:700; font-family:%3; letter-spacing:1px;")
                .arg(ui::colors::CYAN())
                .arg(ui::fonts::TINY.get())
                .arg(ui::fonts::DATA_FAMILY()));

    // Capabilities header — uses theme accent
    if (cap_header_)
        cap_header_->setStyleSheet(
            QString("color:%1; font-size:%2px; font-weight:700; font-family:%3; letter-spacing:1px;")
                .arg(ui::colors::AMBER())
                .arg(ui::fonts::TINY.get())
                .arg(ui::fonts::DATA_FAMILY()));

    // Stats card
    if (stats_card_)
        stats_card_->setStyleSheet(QString("background:%1; border:1px solid %2; padding:8px;")
                                       .arg(ui::colors::BG_RAISED())
                                       .arg(ui::colors::BORDER_DIM()));

    // Stats title
    if (stats_title_)
        stats_title_->setStyleSheet(
            QString("color:%1; font-size:%2px; font-weight:700; font-family:%3; letter-spacing:1px;")
                .arg(ui::colors::CYAN())
                .arg(ui::fonts::TINY.get())
                .arg(ui::fonts::DATA_FAMILY()));

    // Stat labels and values
    if (stats_card_) {
        auto stat_labels = stats_card_->findChildren<QLabel*>("maStatLabel");
        for (auto* lbl : stat_labels)
            lbl->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3;")
                                   .arg(ui::colors::TEXT_SECONDARY())
                                   .arg(ui::fonts::TINY.get())
                                   .arg(ui::fonts::DATA_FAMILY()));
        auto stat_values = stats_card_->findChildren<QLabel*>("maStatValue");
        for (auto* val : stat_values)
            val->setStyleSheet(QString("color:%1; font-size:%2px; font-weight:700; font-family:%3;")
                                   .arg(ui::colors::TEXT_PRIMARY())
                                   .arg(ui::fonts::TINY.get())
                                   .arg(ui::fonts::DATA_FAMILY()));
    }

    // Tips label
    if (tips_label_)
        tips_label_->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3; line-height:1.4;"
                                           "background:%4; border:1px solid %5; padding:8px;")
                                       .arg(ui::colors::TEXT_SECONDARY())
                                       .arg(ui::fonts::TINY.get())
                                       .arg(ui::fonts::DATA_FAMILY())
                                       .arg(ui::colors::BG_RAISED())
                                       .arg(ui::colors::BORDER_DIM()));

    // Status bar
    if (status_bar_)
        status_bar_->setStyleSheet(
            QString("background:%1; border-top:1px solid %2;").arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));

    // Status bar labels
    if (status_bar_) {
        auto status_labels = status_bar_->findChildren<QLabel*>("maStatusLabel");
        for (auto* lbl : status_labels)
            lbl->setStyleSheet(QString("color:%1; font-size:%2px; font-family:%3;")
                                   .arg(ui::colors::TEXT_SECONDARY())
                                   .arg(ui::fonts::TINY.get())
                                   .arg(ui::fonts::DATA_FAMILY()));
        auto* mod_val = status_bar_->findChild<QLabel*>("maStatusModule");
        if (mod_val)
            mod_val->setStyleSheet(QString("color:%1; font-size:%2px; font-weight:700; font-family:%3;")
                                       .arg(ui::colors::TEXT_PRIMARY())
                                       .arg(ui::fonts::TINY.get())
                                       .arg(ui::fonts::DATA_FAMILY()));
        auto* eng_val = status_bar_->findChild<QLabel*>("maStatusEngine");
        if (eng_val)
            eng_val->setStyleSheet(QString("color:%1; font-size:%2px; font-weight:700; font-family:%3;")
                                       .arg(ui::colors::SUCCESS())
                                       .arg(ui::fonts::TINY.get())
                                       .arg(ui::fonts::DATA_FAMILY()));
        auto* ready_val = status_bar_->findChild<QLabel*>("maStatusReady");
        if (ready_val)
            ready_val->setStyleSheet(QString("color:%1; font-size:%2px; font-weight:700; font-family:%3;")
                                         .arg(ui::colors::SUCCESS())
                                         .arg(ui::fonts::TINY.get())
                                         .arg(ui::fonts::DATA_FAMILY()));
    }

    // Re-apply sidebar selection styles with current theme colors
    update_sidebar_selection();
    update_right_panel();

    // Propagate to the module panels built so far (the rest are built with the
    // current theme when first shown).
    for (auto* panel : panels_)
        if (panel)
            panel->refresh_theme();
}

// ── IStatefulScreen ───────────────────────────────────────────────────────────

QVariantMap MAAnalyticsScreen::save_state() const {
    return {{"module_index", active_index_}};
}

void MAAnalyticsScreen::restore_state(const QVariantMap& state) {
    const int idx = state.value("module_index", 0).toInt();
    if (idx >= 0 && idx < modules_.size())
        on_module_selected(idx);
}

// ── ISectionLinked ────────────────────────────────────────────────────────────

bool MAAnalyticsScreen::open_section(const QString& section, const QString& /*focus*/) {
    QString key = section.trimmed().toLower();
    if (key.startsWith(QLatin1String("module:")))
        key = key.mid(7).trimmed();
    if (key.isEmpty())
        return true;
    for (int i = 0; i < modules_.size(); ++i)
        if (modules_[i].key == key) {
            on_module_selected(i); // the sidebar / quick-selector click
            return true;
        }
    return false;
}

} // namespace fincept::screens
