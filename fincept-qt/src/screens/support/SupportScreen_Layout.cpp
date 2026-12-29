// src/screens/support/SupportScreen_Layout.cpp
//
// UI construction: build_sidebar, build_empty_state, build_create_page,
// build_detail_page, select_ticket_row, set_busy.
//
// Part of the partial-class split of SupportScreen.cpp.

#include "auth/UserApi.h"
#include "core/config/Brand.h"
#include "screens/support/SupportScreen.h"
#include "screens/support/SupportScreen_internal.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/EmptyState.h"
#include "ui/widgets/EnterprisePromo.h"
#include "ui/widgets/LoadingSkeleton.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeySequence>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace fincept::screens {

using namespace fincept::screens::support_internal;

QWidget* SupportScreen::build_sidebar() {
    auto* sidebar = new QWidget(this);
    sidebar->setMinimumWidth(240);
    sidebar->setMaximumWidth(360);
    sidebar->setStyleSheet(
        QString("background:%1;border-right:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));

    auto* vl = new QVBoxLayout(sidebar);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    // ── Sidebar header ────────────────────────────────────────────────────────
    {
        auto* hdr = new QWidget(this);
        hdr->setStyleSheet(QString("background:%1;border-bottom:1px solid %2;")
                               .arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
        auto* hl = new QVBoxLayout(hdr);
        hl->setContentsMargins(14, 10, 14, 10);
        hl->setSpacing(8);

        // New ticket button — text set in retranslateUi
        new_ticket_btn_ = new QPushButton;
        new_ticket_btn_->setMinimumHeight(34);
        new_ticket_btn_->setStyleSheet(SS_BTN_PRIMARY());
        connect(new_ticket_btn_, &QPushButton::clicked, this, [this]() { content_stack_->setCurrentIndex(1); });
        hl->addWidget(new_ticket_btn_);

        // Search — placeholder set in retranslateUi.
        // Previously created but never connected to anything: typing in the box
        // did nothing at all. It now filters the cached ticket list live.
        search_input_ = new QLineEdit;
        search_input_->setMinimumHeight(30);
        search_input_->setStyleSheet(SS_INPUT());
        search_input_->setClearButtonEnabled(true);
        search_input_->setAccessibleName(tr("Search tickets"));
        connect(search_input_, &QLineEdit::textChanged, this, [this]() { rebuild_ticket_rows(); });
        hl->addWidget(search_input_);

        // Filter — items populated in retranslateUi. Also previously inert.
        filter_combo_ = new QComboBox;
        filter_combo_->setMinimumHeight(28);
        filter_combo_->setStyleSheet(SS_INPUT());
        filter_combo_->setAccessibleName(tr("Filter tickets by status"));
        connect(filter_combo_, &QComboBox::currentIndexChanged, this, [this]() { rebuild_ticket_rows(); });
        hl->addWidget(filter_combo_);

        setTabOrder(new_ticket_btn_, search_input_);
        setTabOrder(search_input_, filter_combo_);

        vl->addWidget(hdr);
    }

    // ── Stats strip ───────────────────────────────────────────────────────────
    {
        auto* stats = new QWidget(this);
        stats->setFixedHeight(32);
        stats->setStyleSheet(
            QString("background:%1;border-bottom:1px solid %2;").arg(ui::colors::BG_BASE(), ui::colors::BORDER_DIM()));
        auto* sl = new QHBoxLayout(stats);
        sl->setContentsMargins(14, 0, 14, 0);
        sl->setSpacing(0);

        // Captions are stored as members and re-set in retranslateUi;
        // counts (stat_*_) are updated by load_tickets().
        auto add_stat = [&](QLabel*& caption_out, QLabel*& count_out, const QString& color) {
            auto* w = new QWidget(this);
            w->setStyleSheet("background:transparent;");
            auto* wl = new QHBoxLayout(w);
            wl->setContentsMargins(0, 0, 0, 0);
            wl->setSpacing(4);
            caption_out = lbl(QString(), ui::colors::TEXT_TERTIARY(), 10);
            wl->addWidget(caption_out);
            count_out = lbl("0", color, 10, true);
            wl->addWidget(count_out);
            return w;
        };

        sl->addWidget(add_stat(stat_total_caption_, stat_total_, ui::colors::TEXT_SECONDARY()));
        sl->addStretch();
        sl->addWidget(add_stat(stat_open_caption_, stat_open_, ui::colors::CYAN()));
        sl->addStretch();
        sl->addWidget(add_stat(stat_resolved_caption_, stat_resolved_, ui::colors::SUCCESS()));

        vl->addWidget(stats);
    }

    // ── Ticket list ───────────────────────────────────────────────────────────
    list_scroll_ = new QScrollArea;
    list_scroll_->setWidgetResizable(true);
    list_scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_scroll_->setStyleSheet(QString("QScrollArea { border:none; background:transparent; }"
                                "QScrollBar:vertical { background:transparent; width:4px; }"
                                "QScrollBar::handle:vertical { background:%1; border-radius:2px; }"
                                "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }")
                                    .arg(ui::colors::BORDER_MED()));

    ticket_container_ = new QWidget(this);
    ticket_container_->setStyleSheet("background:transparent;");
    auto* tcl = new QVBoxLayout(ticket_container_);
    tcl->setContentsMargins(0, 4, 0, 4);
    tcl->setSpacing(0);
    tcl->addStretch();

    list_scroll_->setWidget(ticket_container_);
    // The list area is a stack: the rows, or (created on first use) a skeleton
    // while the first list loads and a compact designed state (no tickets / no
    // match / could not load) — never a blank strip.
    list_stack_ = new QStackedWidget(sidebar);
    list_stack_->addWidget(list_scroll_);
    vl->addWidget(list_stack_, 1);

    // Enterprise customers do not have their tickets here: point them to their
    // own support. Text set in retranslateUi.
    auto* ent_hint = ui::enterprise::make_mention_label(sidebar);
    ent_hint->setObjectName("supportEnterpriseHint");
    ent_hint->setContentsMargins(14, 8, 14, 10);
    vl->addWidget(ent_hint);

    return sidebar;
}

// ── Empty state ───────────────────────────────────────────────────────────────
// Content page 0: what the right side shows when no ticket is open — a skeleton
// while the first list loads (a ticket opens by itself when it arrives), else a
// designed EmptyState (no tickets yet / could not load / pick a ticket).

QWidget* SupportScreen::build_empty_state() {
    auto* w = new QWidget(this);
    w->setStyleSheet(QString("background:%1;").arg(ui::colors::BG_BASE()));
    auto* vl = new QVBoxLayout(w);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    home_skeleton_ = new ui::LoadingSkeleton(ui::LoadingSkeleton::Shape::Text, w);
    home_skeleton_->set_message(tr("Loading your tickets…"));
    home_skeleton_->hide();
    vl->addWidget(home_skeleton_, 1);

    home_state_ = new ui::EmptyState(w);
    connect(home_state_, &ui::EmptyState::primary_clicked, this, &SupportScreen::on_home_action);
    connect(home_state_, &ui::EmptyState::secondary_clicked, this,
            []() { QDesktopServices::openUrl(QUrl(brand::support_mailto())); });
    vl->addWidget(home_state_, 1);

    update_home_page();
    return w;
}

void SupportScreen::update_home_page() {
    if (!home_state_ || !home_skeleton_)
        return;
    // Nothing to show yet: the first list (or the ticket just created) is on its way.
    const bool waiting = (!tickets_loaded_ && !load_failed_ && all_tickets_.isEmpty()) ||
                         (list_in_flight_ && open_after_load_id_ > 0);
    home_skeleton_->setVisible(waiting);
    home_state_->setVisible(!waiting);
    if (waiting)
        return;

    ui::EmptyState::Spec spec;
    if (load_failed_ && all_tickets_.isEmpty()) {
        spec = ui::EmptyState::error_spec(tr("Your tickets could not be loaded. Check your connection, then retry — or "
                                             "e-mail %1.")
                                              .arg(brand::kSupportEmail),
                                          tr("Could not load your tickets"), tr("RETRY"), last_error_);
        home_action_ = HomeAction::Retry;
    } else if (all_tickets_.isEmpty()) {
        spec = ui::EmptyState::no_data_spec(
            tr("No support tickets"),
            tr("Questions, bugs or billing issues — open a ticket and the Fincept team answers here. You also get "
               "an e-mail when they reply."),
            tr("CREATE NEW TICKET"));
        spec.glyph = QStringLiteral("✉");
        spec.glyph_tone = ui::EmptyState::Tone::Accent;
        home_action_ = HomeAction::Create;
    } else {
        spec = ui::EmptyState::no_data_spec(tr("Your support tickets"),
                                            tr("Pick a ticket on the left to read its conversation, or open a new "
                                               "one."),
                                            tr("CREATE NEW TICKET"));
        spec.glyph = QStringLiteral("✉");
        spec.glyph_tone = ui::EmptyState::Tone::Accent;
        home_action_ = HomeAction::Create;
    }
    spec.secondary = tr("E-MAIL SUPPORT");
    spec.secondary_tooltip = brand::kSupportEmail;
    home_state_->apply(spec);
}

void SupportScreen::on_home_action() {
    switch (home_action_) {
        case HomeAction::Create:
            content_stack_->setCurrentIndex(1);
            break;
        case HomeAction::Retry:
            load_tickets();
            break;
        case HomeAction::None:
            break;
    }
}

void SupportScreen::show_home() {
    // The ticket that was open before the create page (its detail page is intact).
    if (selected_ticket_id_ > 0) {
        for (const auto& v : all_tickets_) {
            if (v.toObject()["id"].toVariant().toInt() == selected_ticket_id_) {
                content_stack_->setCurrentIndex(2);
                return;
            }
        }
    }
    content_stack_->setCurrentIndex(0);
    if (open_default_ticket())
        rebuild_ticket_rows(); // highlight its row
    else
        update_home_page();
}

// ── Create page ───────────────────────────────────────────────────────────────

QWidget* SupportScreen::build_create_page() {
    auto* outer = new QScrollArea;
    outer->setWidgetResizable(true);
    outer->setStyleSheet(QString("QScrollArea { border:none; background:transparent; }"
                         "QScrollBar:vertical { background:transparent; width:4px; }"
                         "QScrollBar::handle:vertical { background:%1; border-radius:2px; }"
                         "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }")
                                    .arg(ui::colors::BORDER_MED()));

    auto* page = new QWidget(this);
    page->setStyleSheet(QString("background:%1;").arg(ui::colors::BG_BASE()));
    auto* vl = new QVBoxLayout(page);
    vl->setContentsMargins(32, 28, 32, 28);
    vl->setSpacing(0);

    // Page header
    {
        auto* cancel_btn = new QPushButton(tr("← Back"));
        cancel_btn->setFlat(true);
        cancel_btn->setStyleSheet(QString("QPushButton{background:transparent;color:%1;border:none;"
                                          "font-size:" + fincept::ui::fonts::px(-3) + "px;padding:0;%2}"
                                          "QPushButton:hover{color:%3;}")
                                      .arg(ui::colors::TEXT_SECONDARY(), MF(), ui::colors::AMBER()));
        connect(cancel_btn, &QPushButton::clicked, this, &SupportScreen::show_home);
        vl->addWidget(cancel_btn, 0, Qt::AlignLeft);
        vl->addSpacing(16);

        vl->addWidget(lbl(tr("Create Support Ticket"), ui::colors::TEXT_PRIMARY(), 18, true));
        vl->addSpacing(4);
        vl->addWidget(lbl(tr("Describe your issue in detail. We typically respond within 24 hours."),
                          ui::colors::TEXT_TERTIARY(), 12, false, true));
        vl->addSpacing(24);
    }

    // ── Form card ─────────────────────────────────────────────────────────────
    auto* card = new QWidget(this);
    card->setStyleSheet(
        QString("background:%1;border:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
    auto* cl = new QVBoxLayout(card);
    cl->setContentsMargins(24, 20, 24, 24);
    cl->setSpacing(16);

    // Field helper
    auto add_field = [&](const QString& label_text, QWidget* input, bool required = false) {
        auto* fw = new QWidget(this);
        fw->setStyleSheet("background:transparent;");
        auto* fvl = new QVBoxLayout(fw);
        fvl->setContentsMargins(0, 0, 0, 0);
        fvl->setSpacing(6);

        auto* row = new QHBoxLayout;
        row->addWidget(lbl(label_text, ui::colors::TEXT_SECONDARY(), 11, true));
        if (required) {
            auto* req = lbl("*", ui::colors::AMBER(), 11, true);
            row->addWidget(req);
        }
        row->addStretch();
        fvl->addLayout(row);
        fvl->addWidget(input);
        cl->addWidget(fw);
    };

    subject_input_ = new QLineEdit;
    subject_input_->setPlaceholderText(tr("Brief summary of your issue"));
    subject_input_->setMinimumHeight(38);
    subject_input_->setMaxLength(200); // the API stores at most 500; long subjects failed server-side
    subject_input_->setStyleSheet(SS_INPUT());
    subject_input_->setAccessibleName(tr("Ticket subject"));
    add_field(tr("Subject"), subject_input_, true);

    // Category + Priority side by side
    {
        auto* row_w = new QWidget(this);
        row_w->setStyleSheet("background:transparent;");
        auto* rl = new QHBoxLayout(row_w);
        rl->setContentsMargins(0, 0, 0, 0);
        rl->setSpacing(16);

        // Items are stored as (display_text, api_key) pairs so the API receives
        // a stable English key (e.g. "feature_request") regardless of UI locale.
        // on_create_ticket() reads currentData() instead of currentText().
        auto make_combo_field = [&](const QString& label_text, QComboBox*& ref,
                                    const QList<QPair<QString, QString>>& items, int def = 0) {
            auto* fw = new QWidget(this);
            fw->setStyleSheet("background:transparent;");
            auto* fvl = new QVBoxLayout(fw);
            fvl->setContentsMargins(0, 0, 0, 0);
            fvl->setSpacing(6);
            fvl->addWidget(lbl(label_text, ui::colors::TEXT_SECONDARY(), 11, true));
            ref = new QComboBox;
            for (const auto& [disp, key] : items)
                ref->addItem(disp, key);
            ref->setCurrentIndex(def);
            ref->setMinimumHeight(38);
            ref->setStyleSheet(SS_INPUT());
            fvl->addWidget(ref);
            rl->addLayout(fvl);
        };

        // Fallback until GET /support/categories answers — exactly the set the
        // API accepts. The old list also offered feature_request / account /
        // other, which the server rejects (422), losing the user's ticket.
        make_combo_field(tr("Category"), category_combo_,
                         {{tr("Technical"), "technical"},
                          {tr("Billing"), "billing"},
                          {tr("General"), "general"},
                          {tr("Bug Report"), "bug_report"}});
        make_combo_field(tr("Priority"), priority_combo_,
                         {{tr("Low"), "low"}, {tr("Medium"), "medium"}, {tr("High"), "high"}, {tr("Urgent"), "urgent"}},
                         /*def=*/1);

        cl->addWidget(row_w);
    }

    // Description with char counter
    {
        auto* hdr = new QHBoxLayout;
        hdr->addWidget(lbl(tr("Description"), ui::colors::TEXT_SECONDARY(), 11, true));
        auto* req = lbl("*", ui::colors::AMBER(), 11, true);
        hdr->addWidget(req);
        hdr->addStretch();
        char_count_lbl_ = lbl(tr("%1 / 2000").arg(0), ui::colors::TEXT_TERTIARY(), 10);
        hdr->addWidget(char_count_lbl_);
        cl->addLayout(hdr);

        desc_input_ = new QTextEdit;
        desc_input_->setPlaceholderText(tr("Please describe:\n"
                                           "• What were you doing?\n"
                                           "• What did you expect to happen?\n"
                                           "• What actually happened?\n"
                                           "• Steps to reproduce (if applicable)"));
        desc_input_->setMinimumHeight(160);
        desc_input_->setMaximumHeight(280);
        desc_input_->setStyleSheet(SS_INPUT());
        desc_input_->setAccessibleName(tr("Ticket description"));
        cl->addWidget(desc_input_);

        // Explicit tab order across the form — the default order follows widget
        // construction, which interleaves the two side-by-side combos oddly.
        setTabOrder(subject_input_, category_combo_);
        setTabOrder(category_combo_, priority_combo_);
        setTabOrder(priority_combo_, desc_input_);

        connect(desc_input_, &QTextEdit::textChanged, this, [this]() {
            int n = desc_input_->toPlainText().length();
            char_count_lbl_->setText(tr("%1 / 2000").arg(n));
            // Restyle only when the limit is crossed, not on every keystroke.
            const bool over = n > 2000;
            if (char_count_lbl_->property("over").toBool() != over) {
                char_count_lbl_->setProperty("over", over);
                char_count_lbl_->setStyleSheet(
                    QString("color:%1;font-size:" + fincept::ui::fonts::px(-4) + "px;background:transparent;%2")
                        .arg(over ? ui::colors::DANGER() : ui::colors::TEXT_TERTIARY(), MF()));
            }
        });
    }

    vl->addWidget(card);
    vl->addSpacing(16);

    // Action row
    {
        auto* ar = new QHBoxLayout;

        auto* cancel2 = new QPushButton(tr("Cancel"));
        cancel2->setMinimumHeight(38);
        cancel2->setStyleSheet(SS_BTN_GHOST());
        connect(cancel2, &QPushButton::clicked, this, &SupportScreen::show_home);
        ar->addWidget(cancel2);
        ar->addStretch();

        create_btn_ = new QPushButton(tr("Submit Ticket →"));
        create_btn_->setMinimumHeight(38);
        create_btn_->setMinimumWidth(160);
        create_btn_->setStyleSheet(SS_BTN_SUCCESS());
        connect(create_btn_, &QPushButton::clicked, this, &SupportScreen::on_create_ticket);
        ar->addWidget(create_btn_);

        vl->addLayout(ar);
    }

    // Tips panel below
    {
        vl->addSpacing(20);
        auto* tips = new QWidget(this);
        tips->setStyleSheet(QString("background:%1;border:1px solid %2;border-left:3px solid %3;")
                                .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));
        auto* tvl = new QVBoxLayout(tips);
        tvl->setContentsMargins(16, 12, 16, 14);
        tvl->setSpacing(8);

        tvl->addWidget(lbl(tr("Tips for a faster response"), ui::colors::AMBER(), 11, true));
        tvl->addWidget(hsep());

        const QString tip_items[] = {
            tr("✓  One issue per ticket — easier to track and resolve"),
            tr("✓  Include your OS, version, and any error messages (About → Diagnostics → Copy System Info)"),
            tr("✓  Describe steps to reproduce if it's a bug"),
            // No stated turnaround here: the previous "resolved within 4 hours"
            // was an unbacked SLA promise on a support surface.
            tr("✓  Attach the crash-dump path from About → Diagnostics if the app crashed"),
        };
        for (const auto& t : tip_items) {
            auto* tl = lbl(t, ui::colors::TEXT_SECONDARY(), 11, false, true);
            tvl->addWidget(tl);
        }
        vl->addWidget(tips);
    }

    vl->addStretch();
    outer->setWidget(page);
    return outer;
}

// ── Detail page ───────────────────────────────────────────────────────────────

QWidget* SupportScreen::build_detail_page() {
    auto* outer = new QWidget(this);
    outer->setStyleSheet(QString("background:%1;").arg(ui::colors::BG_BASE()));
    auto* root_vl = new QVBoxLayout(outer);
    root_vl->setContentsMargins(0, 0, 0, 0);
    root_vl->setSpacing(0);

    // ── Detail header bar ─────────────────────────────────────────────────────
    {
        auto* hdr = new QWidget(this);
        hdr->setFixedHeight(50);
        hdr->setStyleSheet(QString("background:%1;border-bottom:1px solid %2;")
                               .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
        auto* hl = new QHBoxLayout(hdr);
        hl->setContentsMargins(20, 0, 20, 0);
        hl->setSpacing(10);

        detail_id_lbl_ = lbl("", ui::colors::TEXT_TERTIARY(), 11);
        hl->addWidget(detail_id_lbl_);

        detail_subject_lbl_ = lbl("", ui::colors::TEXT_PRIMARY(), 14, true);
        detail_subject_lbl_->setTextFormat(Qt::PlainText); // user-authored
        detail_subject_lbl_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        detail_subject_lbl_->setWordWrap(false);
        hl->addWidget(detail_subject_lbl_, 1);

        detail_status_lbl_ = new QLabel;
        detail_status_lbl_->setFixedHeight(qMax(22, QFontMetrics(ui::fonts::font(-4)).height() + 6));
        detail_status_lbl_->setAlignment(Qt::AlignCenter);
        detail_status_lbl_->setStyleSheet(QString("background:%1;color:%2;font-size:" + fincept::ui::fonts::px(-4) + "px;font-weight:700;"
                                                  "padding:0 10px;letter-spacing:0.5px;%3")
                                              .arg(ui::colors::CYAN(), ui::colors::TEXT_ON_ACCENT(), MF()));
        hl->addWidget(detail_status_lbl_);

        close_btn_ = new QPushButton(tr("Close Ticket"));
        close_btn_->setProperty("fincept_agent_risk", "destructive");
        close_btn_->setMinimumHeight(28);
        close_btn_->setStyleSheet(SS_BTN_DANGER());
        close_btn_->hide();
        connect(close_btn_, &QPushButton::clicked, this, &SupportScreen::on_close_ticket);
        hl->addWidget(close_btn_);

        reopen_btn_ = new QPushButton(tr("Reopen"));
        reopen_btn_->setMinimumHeight(28);
        reopen_btn_->setStyleSheet(SS_BTN_OUTLINE());
        reopen_btn_->hide();
        connect(reopen_btn_, &QPushButton::clicked, this, &SupportScreen::on_reopen_ticket);
        hl->addWidget(reopen_btn_);

        root_vl->addWidget(hdr);
    }

    // ── Ticket info strip ─────────────────────────────────────────────────────
    {
        auto* info_strip = new QWidget(this);
        info_strip->setStyleSheet(QString("background:%1;border-bottom:1px solid %2;")
                                      .arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
        auto* il = new QVBoxLayout(info_strip);
        il->setContentsMargins(20, 10, 20, 10);
        il->setSpacing(6);

        detail_meta_lbl_ = lbl("", ui::colors::TEXT_SECONDARY(), 10);
        il->addWidget(detail_meta_lbl_);

        detail_body_lbl_ = new QLabel;
        detail_body_lbl_->setWordWrap(true);
        detail_body_lbl_->setTextFormat(Qt::PlainText);
        detail_body_lbl_->setStyleSheet(
            QString("color:%1;font-size:" + fincept::ui::fonts::px(-2) + "px;background:transparent;%2").arg(ui::colors::TEXT_SECONDARY(), MF()));
        il->addWidget(detail_body_lbl_);

        root_vl->addWidget(info_strip);
    }

    // ── Conversation area (scrollable) ────────────────────────────────────────
    detail_scroll_ = new QScrollArea;
    detail_scroll_->setWidgetResizable(true);
    detail_scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    detail_scroll_->setStyleSheet(QString("QScrollArea { border:none; background:transparent; }"
                                  "QScrollBar:vertical { background:transparent; width:4px; }"
                                  "QScrollBar::handle:vertical { background:%1; border-radius:2px; }"
                                  "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }")
                                    .arg(ui::colors::BORDER_MED()));

    messages_container_ = new QWidget(this);
    messages_container_->setStyleSheet("background:transparent;");
    auto* mcl = new QVBoxLayout(messages_container_);
    mcl->setContentsMargins(20, 16, 20, 16);
    mcl->setSpacing(12);
    mcl->addStretch();

    detail_scroll_->setWidget(messages_container_);
    root_vl->addWidget(detail_scroll_, 1);

    // ── Bottom area: reply / closed notices ───────────────────────────────────
    {
        // Closed notice
        closed_box_ = new QWidget(this);
        closed_box_->setStyleSheet(
            QString("background:%1;border-top:1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
        auto* cbl = new QHBoxLayout(closed_box_);
        cbl->setContentsMargins(20, 12, 20, 12);
        cbl->addWidget(lbl(tr("✓  This ticket is closed."), ui::colors::SUCCESS(), 11));
        cbl->addStretch();
        closed_box_->hide();
        root_vl->addWidget(closed_box_);

        // Reply box
        reply_box_ = new QWidget(this);
        reply_box_->setStyleSheet(
            QString("background:%1;border-top:2px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::SUCCESS()));
        auto* rbl = new QVBoxLayout(reply_box_);
        rbl->setContentsMargins(20, 12, 20, 14);
        rbl->setSpacing(10);

        auto* reply_hdr = new QHBoxLayout;
        reply_hdr->addWidget(lbl(tr("Reply"), ui::colors::TEXT_PRIMARY(), 12, true));
        reply_hdr->addStretch();
        reply_hdr->addWidget(lbl(tr("Ctrl+Enter to send"), ui::colors::TEXT_TERTIARY(), 10));
        rbl->addLayout(reply_hdr);

        msg_input_ = new QTextEdit;
        msg_input_->setPlaceholderText(tr("Type your reply…"));
        msg_input_->setFixedHeight(80);
        msg_input_->setStyleSheet(SS_INPUT());
        msg_input_->setAccessibleName(tr("Reply message"));
        rbl->addWidget(msg_input_);

        // The header above advertises "Ctrl+Enter to send" but no such shortcut
        // existed — pressing it did nothing. Scope it to the reply box so it
        // can't fire while the user is elsewhere on the screen.
        for (auto seq : {QKeySequence(Qt::CTRL | Qt::Key_Return), QKeySequence(Qt::CTRL | Qt::Key_Enter)}) {
            auto* sc = new QShortcut(seq, msg_input_);
            sc->setContext(Qt::WidgetShortcut);
            connect(sc, &QShortcut::activated, this, &SupportScreen::on_send_message);
        }

        auto* send_row = new QHBoxLayout;
        send_row->addStretch();
        send_btn_ = new QPushButton(tr("Send Reply →"));
        send_btn_->setMinimumHeight(34);
        send_btn_->setMinimumWidth(140);
        send_btn_->setStyleSheet(SS_BTN_SUCCESS());
        send_btn_->setAccessibleName(tr("Send reply"));
        connect(send_btn_, &QPushButton::clicked, this, &SupportScreen::on_send_message);
        send_row->addWidget(send_btn_);
        rbl->addLayout(send_row);

        root_vl->addWidget(reply_box_);
    }

    return outer;
}

// ── select_ticket_row ─────────────────────────────────────────────────────────

void SupportScreen::select_ticket_row(QPushButton* btn) {
    if (active_row_btn_ && active_row_btn_ != btn) {
        active_row_btn_->setStyleSheet(QString("QPushButton { background:transparent; border:none;"
                                               " border-bottom:1px solid %1; padding:0; text-align:left; }"
                                               "QPushButton:hover { background:%2; }")
                                           .arg(ui::colors::BORDER_DIM(), ui::colors::BG_RAISED()));
    }
    active_row_btn_ = btn;
    btn->setStyleSheet(QString("QPushButton { background:%1; border:none;"
                               " border-bottom:1px solid %2; border-left:3px solid %3;"
                               " padding:0; text-align:left; }")
                           .arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));
}

// ── set_busy ──────────────────────────────────────────────────────────────────

void SupportScreen::set_busy(bool busy) {
    // Colour by the "tone" property: the labels' sheets were set once in the
    // constructor, so a toggle no longer re-parses a stylesheet.
    support_set_tone(status_dot_, busy ? "busy" : "");
    support_set_tone(status_lbl_, busy ? "busy" : "");
    status_lbl_->setText(busy ? tr("Updating…") : tr("Ready"));
    refresh_btn_->setEnabled(!busy);
    if (create_btn_)
        create_btn_->setEnabled(!busy);
    if (send_btn_)
        send_btn_->setEnabled(!busy);
}

// ── load_tickets ──────────────────────────────────────────────────────────────

} // namespace fincept::screens
