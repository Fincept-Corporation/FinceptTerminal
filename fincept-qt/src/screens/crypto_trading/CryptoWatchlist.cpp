// CryptoWatchlist.cpp — compact watchlist, 3-column, no horizontal scroll
#include "screens/crypto_trading/CryptoWatchlist.h"

#include "core/events/EventBus.h"
#include "core/symbol/SymbolDragSource.h"
#include "core/symbol/SymbolRef.h"
#include "screens/crypto_trading/CryptoTypes.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QMenu>
#include <QMutexLocker>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::screens::crypto {

using namespace fincept::ui;

// ── Color accessors (theme-aware) ───────────────────────────────────────────
namespace {
inline QColor kColorPrimary() {
    return QColor(colors::TEXT_PRIMARY());
}
inline QColor kColorDim() {
    return QColor(colors::TEXT_DIM());
}
inline QColor kColorSecondary() {
    return QColor(colors::TEXT_SECONDARY());
}
inline QColor kColorPos() {
    return QColor(colors::POSITIVE());
}
inline QColor kColorNeg() {
    return QColor(colors::NEGATIVE());
}
inline QColor kColorAmber() {
    return QColor(colors::AMBER());
}
inline QColor kRowEven() {
    return QColor(colors::BG_BASE());
}
inline QColor kRowOdd() {
    return QColor(colors::ROW_ALT());
}
// Faint wash of the gain / loss colour behind a row.
inline QColor kRowPosHint() {
    QColor c(colors::POSITIVE());
    c.setAlpha(12);
    return c;
}
inline QColor kRowNegHint() {
    QColor c(colors::NEGATIVE());
    c.setAlpha(12);
    return c;
}
// Width of the fixed Chg% column: 62 px at the default font size, enough for
// "-00.00%" in the table font (font-size px(-2)) at any size.
int chg_column_width() {
    return std::max(62, QFontMetrics(fonts::font(-2)).horizontalAdvance(QStringLiteral("-00.00%")) + 12);
}
} // namespace

// ── Constructor ─────────────────────────────────────────────────────────────
CryptoWatchlist::CryptoWatchlist(QWidget* parent) : QWidget(parent) {
    setObjectName("cryptoWatchlist");

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Header
    auto* header_widget = new QWidget(this);
    header_widget->setObjectName("cryptoWatchlistHeader");
    header_widget->setMinimumHeight(30);
    auto* header_layout = new QHBoxLayout(header_widget);
    header_layout->setContentsMargins(8, 0, 8, 0);

    title_label_ = new QLabel(tr("WATCHLIST"));
    title_label_->setObjectName("cryptoWatchlistTitle");
    header_layout->addWidget(title_label_);
    header_layout->addStretch();

    count_label_ = new QLabel("0/0");
    count_label_->setObjectName("cryptoWatchlistCount");
    header_layout->addWidget(count_label_);
    layout->addWidget(header_widget);

    // Search
    filter_edit_ = new QLineEdit;
    filter_edit_->setObjectName("cryptoWatchlistSearch");
    filter_edit_->setPlaceholderText(tr("Search..."));
    filter_edit_->setMinimumHeight(24);
    connect(filter_edit_, &QLineEdit::textChanged, this, &CryptoWatchlist::on_filter_changed);
    layout->addWidget(filter_edit_);

    search_timer_ = new QTimer(this); // UI-only debounce, not a data-refresh timer
    search_timer_->setSingleShot(true);
    search_timer_->setInterval(250);
    connect(search_timer_, &QTimer::timeout, this, [this]() { emit search_requested(pending_search_); });

    // Table — 3 columns: Symbol | Price | Chg%
    // No horizontal scrollbar — all 3 columns fit the watchlist width.
    table_ = new QTableWidget;
    table_->setObjectName("cryptoWatchlistTable");
    table_->setColumnCount(3);
    table_->setHorizontalHeaderLabels({tr("Symbol"), tr("Price"), tr("%")});
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    table_->setColumnWidth(2, chg_column_width());
    table_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->hide();
    table_->setShowGrid(false);
    table_->setFocusPolicy(Qt::NoFocus);
    table_->verticalHeader()->setDefaultSectionSize(table_row_height(-2, 22));

    // Item brushes keep the colours they were given: rebuild them in the new
    // appearance. The row height and the CHG% width follow the font — re-fitted
    // once the appearance has settled (geometry work inside theme_changed makes
    // Qt lay the window out mid-restyle).
    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { rebuild_table(); });
    connect(&ThemeManager::instance(), &ThemeManager::appearance_settled, this, [this]() {
        table_->verticalHeader()->setDefaultSectionSize(table_row_height(-2, 22));
        table_->setColumnWidth(2, chg_column_width());
    });
    // A currency / number-format change re-renders the held prices (no fetch).
    fincept::ui::formatting::on_format_changed(this, [this]() { rebuild_table(); });
    // Each row is priced in its own pair's quote asset (BTC/USDT in USDT, ETH/BTC in BTC).
    if (auto* price_hdr = table_->horizontalHeaderItem(1))
        price_hdr->setToolTip(tr("Last price, in each pair's quote asset (BTC/USDT: USDT; ETH/BTC: BTC)"));

    connect(table_, &QTableWidget::cellClicked, this, &CryptoWatchlist::on_cell_clicked);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(table_, &QTableWidget::customContextMenuRequested, this, &CryptoWatchlist::show_row_menu);
    layout->addWidget(table_, 1);

    // Drag-out: hold-and-drag a pair row to ship it to any drop target — drop
    // it on the pushpin bar at the top to pin + broadcast it, matching the
    // standalone Watchlist tab and the equity watchlist. The ref MUST carry
    // asset_class="crypto", or CryptoTradingScreen::on_group_symbol_changed
    // drops it as a non-crypto symbol. The provider reads the row under the
    // cursor at drag-start (the mouse press selects it first); the symbol is
    // the cell text (col 0), like on_cell_clicked. Group None: the pushpin chip
    // owns the broadcast group, so the source group is irrelevant here.
    symbol_dnd::installDragSource(table_->viewport(), [this]() -> SymbolRef {
        if (!table_)
            return {};
        const int r = table_->currentRow();
        if (r < 0)
            return {};
        auto* item = table_->item(r, 0);
        if (!item || item->text().isEmpty())
            return {};
        SymbolRef ref;
        ref.symbol = item->text();
        ref.asset_class = QStringLiteral("crypto");
        return ref;
    });
}

void CryptoWatchlist::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void CryptoWatchlist::retranslateUi() {
    if (title_label_)
        title_label_->setText(tr("WATCHLIST"));
    if (filter_edit_)
        filter_edit_->setPlaceholderText(tr("Search..."));
    if (table_) {
        table_->setHorizontalHeaderLabels({tr("Symbol"), tr("Price"), tr("%")});
        if (auto* price_hdr = table_->horizontalHeaderItem(1))
            price_hdr->setToolTip(tr("Last price, in each pair's quote asset (BTC/USDT: USDT; ETH/BTC: BTC)"));
    }
}

void CryptoWatchlist::set_symbols(const QStringList& symbols) {
    {
        QMutexLocker lock(&mutex_);
        entries_.resize(symbols.size());
        for (int i = 0; i < symbols.size(); ++i) {
            entries_[i].symbol = symbols[i];
            entries_[i].price = 0.0;
            entries_[i].change_pct = 0.0;
            entries_[i].has_data = false;
        }
    }
    rebuild_table();
}

void CryptoWatchlist::set_active_symbol(const QString& symbol) {
    active_symbol_ = symbol;
    rebuild_table();
}

void CryptoWatchlist::set_market_notes(const QHash<QString, QString>& shown_from,
                                       const QHash<QString, QString>& missing) {
    {
        QMutexLocker lock(&mutex_);
        shown_from_ = shown_from;
        missing_ = missing;
    }
    rebuild_table();
}

void CryptoWatchlist::update_prices(const QVector<trading::TickerData>& tickers) {
    if (showing_search_)
        return;

    QHash<QString, const trading::TickerData*> ticker_map;
    ticker_map.reserve(tickers.size());
    for (const auto& t : tickers)
        ticker_map.insert(t.symbol, &t);

    int loaded = 0;
    bool any_new = false;
    {
        QMutexLocker lock(&mutex_);
        for (auto& entry : entries_) {
            auto it = ticker_map.find(entry.symbol);
            if (it == ticker_map.end())
                continue;
            const auto* t = *it;
            if (t->last <= 0.0)
                continue;

            const bool was_loaded = entry.has_data;
            entry.price = t->last;
            // Preserve last known non-zero change_pct — OB-derived tickers
            // have percentage=0 (no 24h stats), so only update when we get a real value.
            if (t->percentage != 0.0)
                entry.change_pct = t->percentage;
            entry.has_data = true;
            if (!was_loaded)
                any_new = true;
            ++loaded;
        }
    }

    count_label_->setText(QString("%1/%2").arg(loaded).arg(entries_.size()));

    // If new symbols just got their first tick, do a full structural rebuild.
    // Otherwise fast-patch in-place.
    const QString filter = filter_edit_->text().trimmed().toUpper();
    if (any_new || !filter.isEmpty() || table_->rowCount() != static_cast<int>(entries_.size())) {
        rebuild_table();
        return;
    }

    // Fast-path: patch visible items in-place
    table_->setUpdatesEnabled(false);
    for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
        const auto& e = entries_[i];
        if (!e.has_data)
            continue;

        auto* sym_item = table_->item(i, 0);
        auto* price_item = table_->item(i, 1);
        auto* chg_item = table_->item(i, 2);
        if (!sym_item || !price_item || !chg_item)
            continue;

        // In the pair's quote asset, decimals scaled to the magnitude (same as the
        // rest of the screen) — the old fixed 6 dp rendered 0.0000085 as "0.000009".
        // A pair shown from a related market keeps rebuild_table()'s "≈" and is
        // priced in that market's quote asset; a pair with no market stays "n/a".
        if (!missing_.value(e.symbol).isEmpty())
            continue;
        const QString shown_from = shown_from_.value(e.symbol);
        price_item->setText((shown_from.isEmpty() ? QString() : QStringLiteral("≈")) +
                            pair_price(e.price, shown_from.isEmpty() ? e.symbol : shown_from));
        price_item->setForeground(kColorPrimary());

        chg_item->setText(fincept::ui::formatting::pct(e.change_pct, 2)); // signed: never colour alone
        chg_item->setForeground(e.change_pct >= 0 ? kColorPos() : kColorNeg());

        QColor bg = (i % 2 == 0) ? kRowEven() : kRowOdd();
        if (e.change_pct > 0.0)
            bg = kRowPosHint();
        else if (e.change_pct < 0.0)
            bg = kRowNegHint();

        sym_item->setForeground(e.symbol == active_symbol_ ? kColorAmber() : kColorPrimary());
        for (int c = 0; c < 3; ++c) {
            auto* it = table_->item(i, c);
            if (it)
                it->setBackground(bg);
        }
    }
    table_->setUpdatesEnabled(true);
}

void CryptoWatchlist::set_search_results(const QVector<trading::MarketInfo>& markets) {
    {
        QMutexLocker lock(&mutex_);
        search_results_ = markets;
    }
    if (showing_search_)
        rebuild_table();
}

void CryptoWatchlist::on_cell_clicked(int row, int /*col*/) {
    auto* item = table_->item(row, 0);
    if (item)
        emit symbol_selected(item->text());
}

void CryptoWatchlist::show_row_menu(const QPoint& pos) {
    auto* item = table_->itemAt(pos);
    if (!item)
        return;
    auto* sym_item = table_->item(item->row(), 0);
    const QString pair = sym_item ? sym_item->text().trimmed() : QString();
    if (pair.isEmpty())
        return;
    // News is a substring search over headlines: coin names ("Bitcoin") appear there far more
    // often than tickers ("BTC"), so search the name for the majors and the ticker otherwise.
    const QString base = pair.section(QLatin1Char('/'), 0, 0).section(QLatin1Char(':'), 0, 0).toUpper();
    static const QHash<QString, QString> kCoinNames = {
        {QStringLiteral("BTC"), QStringLiteral("Bitcoin")},   {QStringLiteral("XBT"), QStringLiteral("Bitcoin")},
        {QStringLiteral("ETH"), QStringLiteral("Ethereum")},  {QStringLiteral("SOL"), QStringLiteral("Solana")},
        {QStringLiteral("XRP"), QStringLiteral("XRP")},       {QStringLiteral("DOGE"), QStringLiteral("Dogecoin")},
        {QStringLiteral("XDG"), QStringLiteral("Dogecoin")},  {QStringLiteral("ADA"), QStringLiteral("Cardano")},
        {QStringLiteral("AVAX"), QStringLiteral("Avalanche")}, {QStringLiteral("DOT"), QStringLiteral("Polkadot")},
        {QStringLiteral("LINK"), QStringLiteral("Chainlink")}, {QStringLiteral("LTC"), QStringLiteral("Litecoin")},
        {QStringLiteral("TRX"), QStringLiteral("Tron")},      {QStringLiteral("TON"), QStringLiteral("Toncoin")},
        {QStringLiteral("SHIB"), QStringLiteral("Shiba")},    {QStringLiteral("BNB"), QStringLiteral("BNB")},
    };
    const QString news_query = kCoinNames.value(base, base);

    auto open_in = [](const QString& screen_id, const QString& symbol, const QString& asset_class) {
        EventBus::instance().publish(QStringLiteral("nav.open_symbol"),
                                     {{QStringLiteral("screen_id"), screen_id},
                                      {QStringLiteral("symbol"), symbol},
                                      {QStringLiteral("asset_class"), asset_class}});
    };
    QMenu menu(this);
    connect(menu.addAction(tr("Open in News (\"%1\")").arg(news_query)), &QAction::triggered, this,
            [open_in, news_query]() { open_in(QStringLiteral("news"), news_query, QStringLiteral("equity")); });
    // Equity Research maps a crypto pair onto its yfinance symbol (BTC/USDT -> BTC-USD); drop a
    // perpetual's settlement suffix ("BTC/USDC:USDC") first.
    const QString research_pair = pair.section(QLatin1Char(':'), 0, 0);
    connect(menu.addAction(tr("Open in Equity Research")), &QAction::triggered, this, [open_in, research_pair]() {
        open_in(QStringLiteral("equity_research"), research_pair, QStringLiteral("crypto"));
    });
    menu.addSeparator();
    connect(menu.addAction(tr("Copy Symbol")), &QAction::triggered, this,
            [pair]() { QApplication::clipboard()->setText(pair); });
    menu.exec(table_->viewport()->mapToGlobal(pos));
}

void CryptoWatchlist::on_filter_changed(const QString& text) {
    const QString filter = text.trimmed().toUpper();
    showing_search_ = (filter.length() >= 2);
    if (showing_search_) {
        pending_search_ = filter;
        search_timer_->start(); // restarts the debounce window on every keystroke
    } else {
        search_timer_->stop();
    }
    rebuild_table();
}

// ── rebuild_table ────────────────────────────────────────────────────────────
void CryptoWatchlist::rebuild_table() {
    QMutexLocker lock(&mutex_);
    const QString filter = filter_edit_->text().trimmed().toUpper();

    if (showing_search_ && !search_results_.isEmpty()) {
        QVector<trading::MarketInfo> filtered;
        filtered.reserve(50);
        // The results of an earlier keystroke, until the ones for this text arrive. "BTCUSDT" finds "BTC/USDT".
        static const QRegularExpression kSigns(QStringLiteral("[^A-Z0-9]"));
        const QString wanted = QString(filter).remove(kSigns);
        for (const auto& m : search_results_) {
            if (m.symbol.toUpper().remove(kSigns).contains(wanted)) {
                filtered.append(m);
                if (filtered.size() >= 50)
                    break;
            }
        }

        const int n = filtered.size();
        table_->setUpdatesEnabled(false);
        if (table_->rowCount() != n)
            table_->setRowCount(n);

        for (int i = 0; i < n; ++i) {
            const QColor bg = (i % 2 == 0) ? kRowEven() : kRowOdd();
            auto ensure = [&](int col, const QString& text, const QColor& fg,
                              Qt::Alignment align = Qt::AlignLeft | Qt::AlignVCenter) {
                auto* it = table_->item(i, col);
                if (!it) {
                    it = new QTableWidgetItem;
                    table_->setItem(i, col, it);
                }
                it->setText(text);
                it->setForeground(fg);
                it->setBackground(bg);
                it->setTextAlignment(align);
            };
            ensure(0, filtered[i].symbol, kColorPrimary());
            ensure(1, filtered[i].type == QLatin1String("swap") ? tr("perpetual") : tr("spot"), kColorSecondary());
            ensure(2, "--", kColorDim(), Qt::AlignRight | Qt::AlignVCenter);
        }
        table_->setUpdatesEnabled(true);
        return;
    }

    // Normal watchlist
    QVector<WatchlistEntry> visible;
    visible.reserve(entries_.size());
    for (const auto& e : entries_) {
        if (filter.isEmpty() || e.symbol.toUpper().contains(filter))
            visible.append(e);
    }

    const int n = visible.size();
    table_->setUpdatesEnabled(false);
    if (table_->rowCount() != n)
        table_->setRowCount(n);

    for (int i = 0; i < n; ++i) {
        const auto& e = visible[i];
        QColor bg = (i % 2 == 0) ? kRowEven() : kRowOdd();
        if (e.has_data && e.change_pct > 0.0)
            bg = kRowPosHint();
        else if (e.has_data && e.change_pct < 0.0)
            bg = kRowNegHint();

        auto ensure = [&](int col, const QString& text, const QColor& fg,
                          Qt::Alignment align = Qt::AlignLeft | Qt::AlignVCenter) {
            auto* it = table_->item(i, col);
            if (!it) {
                it = new QTableWidgetItem;
                table_->setItem(i, col, it);
            }
            it->setText(text);
            it->setForeground(fg);
            it->setBackground(bg);
            it->setTextAlignment(align);
        };

        QColor sym_color = (e.symbol == active_symbol_) ? kColorAmber() : kColorPrimary();
        ensure(0, e.symbol, sym_color);

        // Price — adaptive decimal places. A pair this exchange does not list
        // exactly is either shown from a related market (marked "≈", the market
        // named in the tooltip) or has no market at all ("n/a").
        const QString shown_from = shown_from_.value(e.symbol);
        const QString missing = missing_.value(e.symbol);
        QString price_str = "--";
        if (!missing.isEmpty())
            price_str = tr("n/a");
        else if (e.has_data)
            price_str = (shown_from.isEmpty() ? QString() : QStringLiteral("≈")) +
                        pair_price(e.price, shown_from.isEmpty() ? e.symbol : shown_from);
        ensure(1, price_str, e.has_data && missing.isEmpty() ? kColorPrimary() : kColorDim(),
               Qt::AlignRight | Qt::AlignVCenter);
        const QString note = !missing.isEmpty()      ? missing
                             : !shown_from.isEmpty() ? tr("Showing %1 — %2 is not listed here; orders need %1 "
                                                          "selected explicitly")
                                                           .arg(shown_from, e.symbol)
                                                     : QString();
        for (int col : {0, 1}) {
            if (auto* it = table_->item(i, col))
                it->setToolTip(note);
        }

        ensure(2, e.has_data ? fincept::ui::formatting::pct(e.change_pct, 2) : QString("--"),
               e.has_data ? (e.change_pct >= 0.0 ? kColorPos() : kColorNeg()) : kColorDim(),
               Qt::AlignRight | Qt::AlignVCenter);
    }
    table_->setUpdatesEnabled(true);
}

} // namespace fincept::screens::crypto
