// src/screens/trade_journal/JournalTradesView.cpp
#include "screens/trade_journal/JournalTradesView.h"

#include "core/agent/AgentRiskMarkers.h"
#include "screens/equity_trading/EquitySymbolMap.h"
#include "screens/trade_journal/JournalKit.h"
#include "trading/charges/ContractName.h"
#include "ui/charts/ChartExport.h"
#include "ui/formatting/AmountInput.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/widgets/KeySortProxy.h"
#include "ui/widgets/PanelHeader.h"

#include <QComboBox>
#include <QCompleter>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyle>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace fincept::screens {

using namespace journal_kit;
using namespace services::journal;
namespace fmt = fincept::ui::formatting;

namespace {

constexpr int kSaveDelayMs = 900;
constexpr qint64 kOpenFirst = 4'000'000'000'000; // in the order of closing, open trades come last

enum Column {
    kClosed,
    kSymbol,
    kSide,
    kSize,
    kEntry,
    kExit,
    kNet,
    kCharges,
    kSlippage,
    kHeld,
    kR,
    kSetup,
    kProduct,
    kAccount,
    kState,
    kColumns
};

enum LegColumn { kLegTime, kLegWhat, kLegQuantity, kLegPrice, kLegCharges, kLegSlippage, kLegSource, kLegColumns };

enum Which { kAll, kDone, kStillOpen, kNeedData };

bool needs_data(const Trade& t) {
    return t.state == TradeState::EntryMissing || !(t.multiplier > 0) ||
           (t.state == TradeState::Open && t.expiry.isValid() &&
            t.expiry < journal_day(QDateTime::currentMSecsSinceEpoch(), t.utc_offset_s));
}

QString source_text(const Fill& fill) {
    if (fill.source == kFromBroker)
        return JournalText::tr("broker");
    if (fill.source == kFromPaper)
        return JournalText::tr("paper engine");
    if (fill.source == kAtExpiry)
        return JournalText::tr("expiry, by hand");
    return fill.source == kByHand ? JournalText::tr("by hand") : JournalText::tr("imported");
}

/// An empty field is no price; `wrong` marks one that cannot be read.
std::optional<double> read_price(QLineEdit* edit) {
    std::optional<double> value;
    bool wrong = false;
    if (!edit->text().trimmed().isEmpty()) {
        const fmt::AmountInput typed = fmt::read_number_input(edit->text());
        if (typed.ok() && *typed.value > 0)
            value = typed.value;
        else
            wrong = true;
    }
    if (edit->property("wrong").toBool() != wrong) {
        edit->setProperty("wrong", wrong);
        edit->style()->unpolish(edit);
        edit->style()->polish(edit);
    }
    return value;
}

} // namespace

JournalTradesView::JournalTradesView(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setObjectName(QStringLiteral("tjSplitter"));
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(build_list());
    splitter->addWidget(build_detail());
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    layout->addWidget(splitter);

    save_timer_.setSingleShot(true);
    save_timer_.setInterval(kSaveDelayMs);
    connect(&save_timer_, &QTimer::timeout, this, &JournalTradesView::flush);
    retranslate();
    show_selected();
}

JournalTradesView::~JournalTradesView() {
    flush();
}

void JournalTradesView::hideEvent(QHideEvent* event) {
    flush();
    QWidget::hideEvent(event);
}

// ── The list ─────────────────────────────────────────────────────────────────

QWidget* JournalTradesView::build_list() {
    const Panel panel = make_panel(this);
    list_header_ = panel.header;
    which_ = new QComboBox(panel.frame);
    which_->setObjectName(QStringLiteral("tjField"));
    for (int i = kAll; i <= kNeedData; ++i)
        which_->addItem(QString(), i);
    panel.header->add_control(which_);

    trades_.set_key(&JournalTradesView::id_of);
    trades_.set_cell([this](const Trade& t, int column, int role) { return cell(t, column, role); });
    trades_.set_headers(QStringList(kColumns, QString()));
    sorted_ = new ui::KeySortProxy(this);
    sorted_->setSourceModel(&trades_);
    sorted_->setSortRole(ui::LiveTableModel<Trade>::SortRole);
    sorted_->set_row_filter([this](int row, const QModelIndex&) {
        const Trade& t = trades_.rows().at(row);
        switch (which_->currentData().toInt()) {
            case kDone:
                return t.has_result();
            case kStillOpen:
                return t.state == TradeState::Open;
            case kNeedData:
                return needs_data(t);
            default:
                return true;
        }
    });
    table_ = make_table(panel.frame, sorted_, {}, {20, 35, 8, 8, 11, 11, 13, 14, 14, 11, 8, 16, 14, 18, 16});
    table_->sortByColumn(kClosed, Qt::DescendingOrder);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    panel.body->addWidget(table_, 1);

    connect(which_, &QComboBox::currentIndexChanged, this, [this]() {
        sorted_->refilter();
        list_header_->set_badge(QString::number(sorted_->rowCount()));
    });
    connect(table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex& now, const QModelIndex&) {
                if (!now.isValid() || filling_)
                    return;
                flush();
                selected_ = now.data(ui::LiveTableModel<Trade>::KeyRole).toString();
                show_selected();
            });
    connect(table_, &QTableView::doubleClicked, this, [this](const QModelIndex& index) {
        const Trade* t = trades_.row_at(sorted_->mapToSource(index));
        if (!t)
            return;
        const bool share = !equity::research_ticker_for(t->symbol, t->exchange).isEmpty();
        emit open_symbol(t->symbol.contains(QLatin1Char('/')) ? QStringLiteral("crypto_trading")
                         : share                              ? QStringLiteral("equity_research")
                                                              : QStringLiteral("equity_trading"),
                         t->symbol, t->exchange);
    });
    connect(table_, &QWidget::customContextMenuRequested, this, &JournalTradesView::context_menu);
    return panel.frame;
}

void JournalTradesView::context_menu(const QPoint& at) {
    QMenu menu(this);
    if (const Trade* t = trades_.row_at(sorted_->mapToSource(table_->indexAt(at)))) {
        const QString symbol = t->symbol;
        const QString exchange = t->exchange;
        const bool coin = symbol.contains(QLatin1Char('/'));
        const bool share = !coin && !equity::research_ticker_for(symbol, exchange).isEmpty();
        const auto add = [&](const QString& text, const char* screen) {
            connect(menu.addAction(text), &QAction::triggered, this, [this, symbol, exchange, screen]() {
                emit open_symbol(QString::fromLatin1(screen), symbol, exchange);
            });
        };
        if (coin) {
            add(tr("Open %1 in Crypto Trading").arg(symbol), "crypto_trading");
        } else {
            add(tr("Open %1 in Equity Trading").arg(symbol), "equity_trading");
            if (share) {
                add(tr("Open %1 in Equity Research").arg(symbol), "equity_research");
                add(tr("News on %1").arg(symbol), "news");
            }
        }
        if (!t->paper && trading::contract_parts(symbol)) {
            const Trade trade = *t;
            connect(menu.addAction(tr("Contract size…")), &QAction::triggered, this,
                    [this, trade]() { emit contract_size_wanted(trade); });
        }
        menu.addSeparator();
    }
    ui::ChartExport::MenuSpec spec;
    spec.suggested_name = QStringLiteral("trades");
    spec.csv = [this]() { return ui::ChartExport::table_from_model(sorted_); };
    ui::ChartExport::populate_menu(&menu, table_, spec);
    menu.exec(table_->viewport()->mapToGlobal(at));
}

QVariant JournalTradesView::cell(const Trade& t, int column, int role) const {
    const bool sort = role == ui::LiveTableModel<Trade>::SortRole;
    if (role == Qt::TextAlignmentRole) {
        const bool number = (column >= kSize && column <= kR);
        return QVariant::fromValue(
            Qt::Alignment(number ? Qt::AlignRight | Qt::AlignVCenter : Qt::AlignLeft | Qt::AlignVCenter));
    }
    if (role == Qt::ForegroundRole) {
        if (column == kNet && std::isfinite(t.net))
            return tone_color(tone_of(t.net));
        if (column == kState && (needs_data(t)))
            return tone_color(Tone::Warn);
        if (column == kR && t.r_multiple)
            return tone_color(tone_of(*t.r_multiple));
        return {};
    }
    if (role != Qt::DisplayRole && role != Qt::ToolTipRole && !sort)
        return {};
    const bool untouched = t.state == TradeState::Open && t.exit_quantity <= 0; // nothing booked yet
    const auto price = [&t](double v) { return fmt::price(v, {t.currency}); };
    const auto result = [&](double v, bool sign) -> QVariant {
        if (sort)
            return v;
        return sign ? fmt::signed_number(v) : fmt::number(v);
    };
    switch (column) {
        case kClosed: {
            const bool open = t.state == TradeState::Open;
            if (sort)
                return open ? t.opened_ms + kOpenFirst : t.closed_ms;
            const QString opened = moment_text(t.opened_ms, t.utc_offset_s, t.times_known);
            if (role == Qt::ToolTipRole)
                return tr("Opened %1").arg(opened);
            return open ? tr("since %1").arg(moment_text(t.opened_ms, t.utc_offset_s, false))
                        : moment_text(t.closed_ms, t.utc_offset_s, t.times_known);
        }
        case kSymbol:
            return t.symbol;
        case kSide:
            return side_text(t);
        case kSize:
            return sort ? QVariant(t.max_quantity) : fmt::quantity(t.max_quantity);
        case kEntry:
            return sort ? QVariant(t.avg_entry) : price(t.avg_entry);
        case kExit:
            return sort ? QVariant(t.avg_exit) : price(t.avg_exit);
        case kNet:
            if (role == Qt::ToolTipRole && t.state == TradeState::Open && std::isfinite(t.net))
                return tr("Booked so far on the part that was closed");
            return untouched ? QVariant(sort ? QVariant() : dash()) : result(t.net, true);
        case kCharges:
            return untouched || (t.charges_missing && t.charges <= 0) ? QVariant(sort ? QVariant() : dash())
                                                                      : result(t.charges, false);
        case kSlippage:
            if (role == Qt::ToolTipRole)
                return t.slippage_fills > 0 ? tr("Better or worse than the market when the orders were sent. Measured "
                                                 "on %1 of %2 executions")
                                                  .arg(t.slippage_fills)
                                                  .arg(t.legs.size())
                                            : tr("Only orders sent from this terminal can be measured");
            return result(t.slippage, true);
        case kHeld: {
            const double held =
                t.state == TradeState::Closed && t.times_known ? double(t.closed_ms - t.opened_ms) : kNoValue;
            return sort ? QVariant(held) : held_text(held);
        }
        case kR:
            if (sort)
                return t.r_multiple ? QVariant(*t.r_multiple) : QVariant();
            return t.r_multiple ? fmt::signed_number(*t.r_multiple) : dash();
        case kSetup:
            return t.note.setup;
        case kProduct:
            return product_text(t.product);
        case kAccount:
            return t.account_name;
        case kState:
            return state_text(t);
        default:
            return {};
    }
}

void JournalTradesView::show_trades(const BookPtr& book, const QVector<Trade>& trades) {
    book_ = book;
    const QString currency = trades.isEmpty() ? QString() : trades.first().currency;
    trades_.set_headers({tr("CLOSED"), tr("SYMBOL"), tr("SIDE"), tr("SIZE"), tr("ENTRY"), tr("EXIT"),
                         fmt::header(tr("NET"), currency), fmt::header(tr("CHARGES"), currency),
                         fmt::header(tr("SLIPPAGE"), currency), tr("HELD"), tr("R"), tr("SETUP"), tr("PRODUCT"),
                         tr("ACCOUNT"), tr("STATE")});
    // A reset of the rows drops the selection; it comes back by its key.
    filling_ = true;
    trades_.upsert(trades);
    filling_ = false;
    sorted_->refilter();
    table_->viewport()->update(); // the model knows new values, not a new way to write them
    list_header_->set_badge(QString::number(sorted_->rowCount()));
    QSet<QString> accounts;
    for (const Trade& t : trades)
        accounts.insert(t.account_id);
    table_->setColumnHidden(kAccount, accounts.size() < 2);
    table_->setColumnHidden(
        kSlippage, std::none_of(trades.cbegin(), trades.cend(), [](const Trade& t) { return t.slippage_fills > 0; }));
    select(selected_);
}

void JournalTradesView::select(const QString& id) {
    if (trades_.rowCount() == 0) {
        flush();
        selected_ = id;
        show_selected();
        return;
    }
    QModelIndex row = sorted_->mapFromSource(trades_.index(trades_.index_of_key(id), 0));
    if (!row.isValid())
        row = sorted_->index(0, 0);
    const QString now = row.data(ui::LiveTableModel<Trade>::KeyRole).toString();
    if (now != selected_)
        flush(); // the fields still hold the other trade's note
    selected_ = now;
    if (row.isValid() && table_->currentIndex().row() != row.row()) {
        const bool was = std::exchange(filling_, true);
        table_->selectRow(row.row());
        filling_ = was;
    }
    show_selected();
}

// ── The selected trade ───────────────────────────────────────────────────────

QWidget* JournalTradesView::build_detail() {
    const Panel panel = make_panel(this);
    detail_header_ = panel.header;
    detail_ = new QWidget(panel.frame);
    panel.body->addWidget(detail_, 1);
    auto* layout = new QVBoxLayout(detail_);
    layout->setContentsMargins(10, 6, 10, 8);
    layout->setSpacing(6);

    result_ = make_label("tjHero", detail_);
    summary_ = make_label("tjNote", detail_);
    layout->addWidget(result_);
    layout->addWidget(summary_);
    problem_ = make_label("tjNote", detail_);
    set_tone(problem_, Tone::Warn);
    repair_ = make_button({}, {}, detail_, true);
    layout->addWidget(problem_);
    layout->addWidget(repair_, 0, Qt::AlignLeft);
    connect(repair_, &QPushButton::clicked, this, [this]() {
        const Trade* t = current();
        if (!t)
            return;
        const Trade trade = *t; // the dialog behind the signal may change the list
        if (trade.state == TradeState::EntryMissing)
            emit entry_wanted(trade);
        else if (!(trade.multiplier > 0))
            emit contract_size_wanted(trade);
        else
            emit settlement_wanted(trade);
    });

    legs_.set_key([](const LegRow& l) { return l.fill.key + (l.entry ? QStringLiteral("+") : QStringLiteral("-")); });
    legs_.set_cell([this](const LegRow& l, int column, int role) { return leg_cell(l, column, role); });
    legs_.set_headers(QStringList(kLegColumns, QString()));
    legs_sorted_ = new ui::KeySortProxy(this);
    legs_sorted_->setSourceModel(&legs_);
    legs_sorted_->setSortRole(ui::LiveTableModel<LegRow>::SortRole);
    legs_table_ = make_table(detail_, legs_sorted_, QStringLiteral("executions"), {20, 7, 11, 12, 14, 14, 12});
    legs_table_->sortByColumn(kLegTime, Qt::AscendingOrder);
    layout->addWidget(legs_table_, 2);
    remove_ = make_button({}, {}, detail_);
    remove_->setProperty(core::agent::kAgentRiskProperty, "delete");
    remove_->hide();
    layout->addWidget(remove_, 0, Qt::AlignLeft);
    const auto chosen_leg = [this]() -> const LegRow* {
        return legs_.row_at(legs_sorted_->mapToSource(legs_table_->currentIndex()));
    };
    const auto offer_removal = [this, chosen_leg]() {
        const LegRow* leg = chosen_leg();
        remove_->setVisible(leg && leg->fill.id > 0 && leg->fill.source != kFromBroker);
    };
    connect(legs_table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this, offer_removal);
    connect(&legs_, &QAbstractItemModel::modelReset, this, offer_removal);
    connect(remove_, &QPushButton::clicked, this, [this, chosen_leg]() {
        if (const LegRow* leg = chosen_leg())
            emit fill_removal_wanted(Fill(leg->fill));
    });

    // ── Plan and notes ──
    auto* form = new QGridLayout;
    form->setHorizontalSpacing(8);
    form->setVerticalSpacing(4);
    for (int i = 0; i < 5; ++i)
        labels_[i] = make_label("tjKey", detail_);
    setup_ = new QComboBox(detail_);
    setup_->setEditable(true);
    setup_->setInsertPolicy(QComboBox::NoInsert);
    tags_ = new QLineEdit(detail_);
    stop_ = new QLineEdit(detail_);
    target_ = new QLineEdit(detail_);
    rating_ = new QComboBox(detail_);
    for (int i = 0; i <= 5; ++i)
        rating_->addItem(i == 0 ? dash() : QString(i, QChar(0x2605)), i);
    text_ = new QPlainTextEdit(detail_);
    text_->setTabChangesFocus(true);
    text_->setMinimumHeight(60);
    r_ = make_label("tjNote", detail_);
    for (QWidget* field : std::initializer_list<QWidget*>{setup_, tags_, stop_, target_, rating_, text_})
        field->setObjectName(QStringLiteral("tjField"));
    form->addWidget(labels_[0], 0, 0);
    form->addWidget(setup_, 0, 1);
    form->addWidget(labels_[1], 0, 2);
    form->addWidget(tags_, 0, 3);
    form->addWidget(labels_[2], 1, 0);
    form->addWidget(stop_, 1, 1);
    form->addWidget(labels_[3], 1, 2);
    form->addWidget(target_, 1, 3);
    form->addWidget(labels_[4], 2, 0);
    form->addWidget(rating_, 2, 1);
    form->addWidget(r_, 2, 2, 1, 2);
    form->setColumnStretch(1, 1);
    form->setColumnStretch(3, 1);
    layout->addLayout(form);
    layout->addWidget(text_, 1);

    connect(setup_, &QComboBox::editTextChanged, this, &JournalTradesView::note_edited);
    connect(tags_, &QLineEdit::textEdited, this, &JournalTradesView::note_edited);
    connect(stop_, &QLineEdit::textEdited, this, &JournalTradesView::note_edited);
    connect(target_, &QLineEdit::textEdited, this, &JournalTradesView::note_edited);
    connect(rating_, &QComboBox::activated, this, &JournalTradesView::note_edited);
    connect(text_, &QPlainTextEdit::textChanged, this, &JournalTradesView::note_edited);
    return panel.frame;
}

QVariant JournalTradesView::leg_cell(const LegRow& l, int column, int role) const {
    const bool sort = role == ui::LiveTableModel<LegRow>::SortRole;
    if (role == Qt::TextAlignmentRole)
        return QVariant::fromValue(Qt::Alignment(
            (column >= kLegQuantity && column <= kLegSlippage ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter));
    if (role != Qt::DisplayRole && role != Qt::ToolTipRole && !sort)
        return {};
    switch (column) {
        case kLegTime:
            return sort ? QVariant(l.fill.time_ms)
                        : moment_text(l.fill.time_ms, l.fill.utc_offset_s, l.fill.time_known);
        case kLegWhat:
            return l.fill.buy ? tr("BUY") : tr("SELL");
        case kLegQuantity:
            return sort ? QVariant(l.quantity) : fmt::quantity(l.quantity);
        case kLegPrice:
            return sort ? QVariant(l.fill.price) : fmt::price(l.fill.price, {l.fill.currency});
        case kLegCharges:
            if (l.cost.kind == FillCost::Kind::Unknown)
                return sort ? QVariant() : QVariant(dash());
            if (role == Qt::ToolTipRole)
                return l.cost.kind == FillCost::Kind::Reported
                           ? tr("As reported")
                           : charge_lines(l.cost.items, l.fill.currency).join(QLatin1Char('\n'));
            return sort ? QVariant(l.cost.total) : fmt::number(l.cost.total);
        case kLegSlippage: {
            if (role == Qt::ToolTipRole) {
                if (!l.slip.kind)
                    return tr("Only orders sent from this terminal can be measured");
                const QString then = fmt::price(l.slip.arrival, {l.fill.currency});
                return l.slip.is_measured() ? tr("The market stood at %1 when the order was sent").arg(then)
                                            : tr("A stop, or an order for the next session: it waited for its price. "
                                                 "The market stood at %1 when it was sent")
                                                  .arg(then);
            }
            if (!l.slip.is_measured())
                return sort ? QVariant() : QVariant(l.slip.kind ? tr("waited") : dash());
            return sort ? QVariant(l.slip.money) : fmt::signed_number(l.slip.money);
        }
        case kLegSource:
            return source_text(l.fill);
        default:
            return {};
    }
}

void JournalTradesView::show_selected() {
    const Trade* t = current();
    detail_->setVisible(t != nullptr);
    detail_header_->set_title(t ? t->symbol : tr("NO TRADE SELECTED"));
    detail_header_->set_badge(t ? QStringLiteral("%1 · %2").arg(side_text(*t), state_text(*t)) : QString());
    if (!t || !book_) {
        fill_note(nullptr);
        return;
    }

    const bool known = std::isfinite(t->net) && !(t->state == TradeState::Open && t->exit_quantity <= 0);
    result_->setText(known ? result_text(t->net, t->currency) : dash());
    set_tone(result_, known ? tone_of(t->net) : Tone::Dim);
    QStringList about;
    if (known)
        about
            << tr("gross %1, charges %2").arg(result_text(t->gross, t->currency), fmt::money(t->charges, t->currency));
    if (t->state == TradeState::Open)
        about << tr("%1 still open").arg(fmt::quantity(t->open_quantity));
    if (t->times_known && t->state == TradeState::Closed)
        about << tr("held %1").arg(held_text(double(t->closed_ms - t->opened_ms)));
    if (t->slippage_fills > 0)
        about << tr("slippage %1").arg(result_text(t->slippage, t->currency));
    if (t->multiplier > 0 && t->multiplier != 1)
        about << tr("one point of price = %1 per unit").arg(fmt::money_precise(t->multiplier, t->currency));
    about << product_text(t->product) << t->account_name;
    summary_->setText(about.join(QStringLiteral(" · ")));
    QStringList costs = charge_lines(t->charge_items, t->currency);
    if (t->charges_estimated)
        costs << QString() << estimate_text();
    if (t->charges_missing)
        costs << QString() << tr("What some of the executions cost is not known; they count as free of charge.");
    summary_->setToolTip(costs.join(QLatin1Char('\n')));

    const bool expired = t->state == TradeState::Open && needs_data(*t) && t->multiplier > 0;
    QString problem;
    QString repair;
    if (t->paper) {
        // Nothing can be missing: the engine has all of it, and its book is not the user's to complete.
    } else if (t->state == TradeState::EntryMissing) {
        problem =
            tr("These shares were sold, but the journal never saw them bought: before it began, by a bonus issue, "
               "or by a transfer. Import the broker's trade history, or enter the purchase.");
        repair = tr("ENTER THE PURCHASE");
    } else if (!(t->multiplier > 0)) {
        problem = tr("The contract's size is not known, so neither is the result.");
        repair = tr("ENTER THE CONTRACT SIZE");
    } else if (expired) {
        problem = tr("The contract expired. Brokers do not list what the exchange settled.");
        repair = tr("ENTER THE SETTLEMENT");
    }
    problem_->setText(problem);
    problem_->setVisible(!problem.isEmpty());
    repair_->setText(repair);
    repair_->setVisible(!problem.isEmpty());

    QVector<LegRow> rows;
    for (const Leg& leg : t->legs) {
        const Fill& fill = book_->fills.at(leg.fill);
        FillCost cost = book_->costs.at(leg.fill);
        Slippage slip = book_->slips.at(leg.fill);
        const double share = leg.quantity / fill.quantity;
        cost.total *= share;
        cost.items = cost.items.scaled(share);
        slip.money *= share;
        slip.value *= share;
        rows.append({fill, cost, slip, leg.quantity, leg.entry});
    }
    legs_.set_headers({tr("TIME"), tr("SIDE"), tr("QUANTITY"), tr("PRICE"), fmt::header(tr("CHARGES"), t->currency),
                       fmt::header(tr("SLIPPAGE"), t->currency), tr("FROM")});
    legs_.upsert(rows);
    legs_table_->viewport()->update();
    legs_table_->setColumnHidden(kLegSlippage, std::none_of(rows.cbegin(), rows.cend(),
                                                            [](const LegRow& l) { return l.slip.kind.has_value(); }));
    fill_note(t);
}

// ── The note ─────────────────────────────────────────────────────────────────

void JournalTradesView::fill_note(const Trade* t) {
    if (edited_ && t && id_of(*edited_) == id_of(*t))
        return; // the user is typing: what comes back is what was typed a moment ago
    const bool was = std::exchange(filling_, true);
    auto& journal = services::TradeJournalService::instance();
    const Note note = t ? t->note : Note{};
    const auto text = [](const std::optional<double>& v) { return v ? fmt::amount_input_text(*v) : QString(); };
    setup_->clear();
    setup_->addItems(journal.setups());
    setup_->setEditText(note.setup);
    tags_->setText(note.tags.join(QLatin1Char(' ')));
    stop_->setText(text(note.stop));
    target_->setText(text(note.target));
    read_price(stop_);
    read_price(target_);
    rating_->setCurrentIndex(note.rating);
    text_->setPlainText(note.text);
    review_r();
    filling_ = was;
}

void JournalTradesView::note_edited() {
    if (filling_)
        return;
    const Trade* t = current();
    if (!t)
        return;
    if (!edited_)
        edited_ = *t;
    review_r();
    save_timer_.start();
}

void JournalTradesView::review_r() {
    const Trade* t = current();
    if (!t) {
        r_->clear();
        return;
    }
    const auto stop = read_price(stop_);
    read_price(target_);
    if (!std::isfinite(t->avg_entry)) {
        r_->clear();
        return;
    }
    if (!stop) {
        r_->setText(tr("With a planned stop the result is also shown in units of the risk (R)."));
        return;
    }
    const double risk = (t->is_long ? t->avg_entry - *stop : *stop - t->avg_entry) * t->max_quantity * t->multiplier;
    const auto r = r_multiple(*t, stop);
    if (r)
        r_->setText(tr("%1 R (planned risk %2)").arg(fmt::signed_number(*r), fmt::money(risk, t->currency)));
    else if (risk > 0)
        r_->setText(tr("Planned risk %1").arg(fmt::money(risk, t->currency)));
    else
        r_->setText(t->is_long ? tr("The stop of a purchase belongs below the entry.")
                               : tr("The stop of a short sale belongs above the entry."));
}

void JournalTradesView::flush() {
    save_timer_.stop();
    if (!edited_)
        return;
    const Trade trade = *std::exchange(edited_, std::nullopt);
    Note note = trade.note;
    note.setup = setup_->currentText().simplified();
    note.tags.clear();
    for (QString tag : tags_->text().split(QRegularExpression(QStringLiteral("[\\s,;]+")), Qt::SkipEmptyParts)) {
        while (tag.startsWith(QLatin1Char('#')))
            tag.remove(0, 1);
        if (!tag.isEmpty() && !note.tags.contains(tag, Qt::CaseInsensitive))
            note.tags << tag;
    }
    note.stop = read_price(stop_);
    note.target = read_price(target_);
    note.rating = rating_->currentData().toInt();
    note.text = text_->toPlainText();
    if (note == trade.note)
        return;
    if (const auto saved = services::TradeJournalService::instance().save_note(trade, note); saved.is_err())
        emit failed(tr("The note could not be saved: %1").arg(QString::fromStdString(saved.error())));
}

void JournalTradesView::retranslate() {
    list_header_->set_title(tr("TRADES"));
    table_->setAccessibleName(tr("Trades"));
    which_->setAccessibleName(tr("Which trades"));
    which_->setItemText(kAll, tr("All"));
    which_->setItemText(kDone, tr("Closed"));
    which_->setItemText(kStillOpen, tr("Open"));
    which_->setItemText(kNeedData, tr("Something is missing"));
    const QString names[] = {tr("SETUP"), tr("TAGS"), tr("PLANNED STOP"), tr("PLANNED TARGET"), tr("RATING")};
    for (int i = 0; i < 5; ++i)
        labels_[i]->setText(names[i]);
    setup_->setAccessibleName(tr("Setup"));
    setup_->lineEdit()->setPlaceholderText(tr("breakout, pullback, …"));
    tags_->setAccessibleName(tr("Tags"));
    tags_->setPlaceholderText(tr("news late-entry"));
    stop_->setAccessibleName(tr("Planned stop"));
    target_->setAccessibleName(tr("Planned target"));
    rating_->setAccessibleName(tr("Rating"));
    text_->setAccessibleName(tr("Notes on the trade"));
    text_->setPlaceholderText(tr("Why this trade, what went well, what to do better"));
    legs_table_->setAccessibleName(tr("Executions of the selected trade"));
    remove_->setText(tr("REMOVE THIS EXECUTION"));
    remove_->setToolTip(tr("Only what was imported or entered by hand can be removed"));
    show_selected();
}

} // namespace fincept::screens
