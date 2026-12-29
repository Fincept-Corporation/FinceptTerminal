#include "screens/fno/LegEditorTable.h"

#include "screens/fno/FnoFormat.h"
#include "services/options/ChainMath.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/StyleSheets.h"
#include "ui/theme/Theme.h"

#include <QFontMetrics>
#include <QHeaderView>
#include <QMouseEvent>

#include <algorithm>
#include <cmath>

namespace fincept::screens::fno {

using fincept::services::options::StrategyLeg;
using fincept::trading::InstrumentType;
using namespace fincept::ui;

namespace {

QString type_str(InstrumentType t) {
    switch (t) {
        case InstrumentType::CE:
            return "CE";
        case InstrumentType::PE:
            return "PE";
        case InstrumentType::FUT:
            return "FUT";
        default:
            return "—";
    }
}

const fincept::services::options::OptionChainRow*
find_row_in_chain(const fincept::services::options::OptionChain& chain, double strike) {
    for (const auto& row : chain.rows) {
        if (std::abs(row.strike - strike) < 1e-6)
            return &row;
    }
    return nullptr;
}

// Premium and delta come from the leg's own contract: the same strike of the series on
// screen now may be another expiry, or another underlying.
double lookup_ltp(const StrategyLeg& leg, const fincept::services::options::OptionChain& chain) {
    const auto* row = fincept::services::options::chain_math::leg_row(chain, leg);
    if (!row)
        return 0;
    const bool is_call = (leg.type == InstrumentType::CE);
    return is_call ? row->ce_quote.ltp : row->pe_quote.ltp;
}

double lookup_delta(const StrategyLeg& leg, const fincept::services::options::OptionChain& chain) {
    const auto* row = fincept::services::options::chain_math::leg_row(chain, leg);
    if (!row)
        return 0;
    const bool is_call = (leg.type == InstrumentType::CE);
    const auto& g = is_call ? row->ce_greeks : row->pe_greeks;
    return g.valid ? g.delta : 0;
}

} // namespace

// ── LegEditorModel ─────────────────────────────────────────────────────────

LegEditorModel::LegEditorModel(QObject* parent) : QAbstractTableModel(parent) {}

double LegEditorModel::resolve_ltp(const StrategyLeg& leg) const {
    return lookup_ltp(leg, chain_);
}

double LegEditorModel::resolve_delta(const StrategyLeg& leg) const {
    // POSITION delta, not per-share delta. The chain publishes per-share Greeks
    // (see OptionChainTypes.h); a sold call has a *negative* position delta even
    // though its per-share delta is positive. Showing the raw per-share number
    // here contradicted the Builder ribbon's "Delta" (which is
    // Σ delta × lots × lot_size) and read as long-delta on a short leg.
    // Without a lot size the position is not known (0 here, shown as "—").
    return lookup_delta(leg, chain_) * double(leg.lots) * double(std::max(leg.lot_size, 0));
}

double LegEditorModel::resolve_pnl(const StrategyLeg& leg) const {
    double ltp = resolve_ltp(leg);
    if (ltp <= 0 || leg.lot_size <= 0)
        return 0;
    return (ltp - leg.entry_price) * double(leg.lots) * double(leg.lot_size);
}

int LegEditorModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid())
        return 0;
    return legs_.size();
}

int LegEditorModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid())
        return 0;
    return ColCount;
}

QVariant LegEditorModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= legs_.size())
        return {};
    const StrategyLeg& leg = legs_.at(index.row());
    const int col = index.column();

    if (role == Qt::CheckStateRole && col == ColActive)
        return leg.is_active ? Qt::Checked : Qt::Unchecked;

    if (role == Qt::TextAlignmentRole) {
        if (col == ColStrike || col == ColLots || col == ColEntry || col == ColIv || col == ColLtp || col == ColDelta ||
            col == ColPnl)
            return int(Qt::AlignRight | Qt::AlignVCenter);
        return int(Qt::AlignCenter | Qt::AlignVCenter);
    }

    // Why a live column is empty.
    if (role == Qt::ToolTipRole && (col == ColLtp || col == ColDelta || col == ColPnl)) {
        if (!chain_.rows.isEmpty() && !fincept::services::options::chain_math::leg_row(chain_, leg))
            return tr("This contract is not in the option chain on screen (%1 %2). Open its underlying and expiry on "
                      "the Chain tab.")
                .arg(chain_.underlying, chain_.expiry);
        if (leg.lot_size <= 0 && col != ColLtp)
            return tr("The lot size of this contract is not known.");
        return {};
    }

    if (role == Qt::ForegroundRole) {
        if (col == ColBuySell)
            return leg.lots >= 0 ? QColor(colors::POSITIVE()) : QColor(colors::NEGATIVE());
        if (col == ColDelete)
            return QColor(colors::TEXT_SECONDARY());
        if (col == ColLtp)
            return QColor(colors::TEXT_PRIMARY());
        if (col == ColDelta) {
            double delta = resolve_delta(leg);
            if (delta != 0)
                return delta > 0 ? QColor(colors::POSITIVE()) : QColor(colors::NEGATIVE());
            return QColor(colors::TEXT_PRIMARY());
        }
        if (col == ColPnl) {
            double pnl = resolve_pnl(leg);
            if (pnl != 0)
                return pnl > 0 ? QColor(colors::POSITIVE()) : QColor(colors::NEGATIVE());
            return QColor(colors::TEXT_PRIMARY());
        }
    }

    if (role == Qt::DisplayRole || role == Qt::EditRole) {
        switch (col) {
            case ColActive:
                return QVariant(); // checkstate-only
            case ColBuySell:
                return leg.lots >= 0 ? tr("BUY") : tr("SELL");
            case ColType:
                return type_str(leg.type);
            case ColStrike:
                // The edit text must carry the exact strike: a rounded label here would
                // turn an Enter with no change into a different (1272.5 -> 1273) strike.
                if (role == Qt::EditRole)
                    return QString::number(leg.strike, 'g', 10);
                return fincept::services::options::format_strike(leg.strike);
            case ColLots:
                return leg.lots;
            case ColEntry:
                // The edit text is parsed back with toDouble(): plain C-locale digits.
                if (role == Qt::EditRole)
                    return QString::number(leg.entry_price, 'f', 2);
                return fno_price(leg.entry_price, ccy()); // the header names the unit
            case ColIv:
                return leg.iv_at_entry > 0 ? fincept::ui::formatting::pct(leg.iv_at_entry * 100.0, 2, false)
                                           : QString::fromUtf8("—");
            case ColLtp: {
                double ltp = resolve_ltp(leg);
                return ltp > 0 ? fno_price(ltp, ccy()) : QString::fromUtf8("—");
            }
            case ColDelta: {
                // Position delta (not money); signed so the direction never rests on colour.
                double delta = resolve_delta(leg);
                return delta != 0 ? fincept::ui::formatting::signed_number(delta, 2) : QString::fromUtf8("—");
            }
            case ColPnl: {
                double pnl = resolve_pnl(leg);
                if (pnl == 0 && (resolve_ltp(leg) <= 0 || leg.lot_size <= 0))
                    return QString::fromUtf8("—");
                return fno_signed_money(pnl, ccy()); // the user's decimals setting
            }
            case ColDelete:
                return QString::fromUtf8("✕");
            default:
                break;
        }
    }
    return {};
}

bool LegEditorModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (!index.isValid() || index.row() < 0 || index.row() >= legs_.size())
        return false;
    StrategyLeg& leg = legs_[index.row()];
    const int col = index.column();
    bool mutated = false;

    if (role == Qt::CheckStateRole && col == ColActive) {
        const bool active = value.toInt() == Qt::Checked;
        if (active != leg.is_active) {
            leg.is_active = active;
            mutated = true;
        }
    } else if (role == Qt::EditRole) {
        if (col == ColLots) {
            // Signed: + buy, - sell. Zero is rejected (a zero-lot leg is never
            // submitted, so allowing it would only desync the preview from the
            // order). Clamped so a fat-finger paste can't build a basket that
            // would be rejected — or worse, accepted — at the broker.
            constexpr int kMaxLots = 10000;
            int v = value.toInt();
            v = std::clamp(v, -kMaxLots, kMaxLots);
            if (v != 0 && v != leg.lots) {
                leg.lots = v;
                mutated = true;
            }
        } else if (col == ColEntry) {
            bool ok = false;
            const double v = value.toDouble(&ok);
            if (ok && v >= 0 && std::abs(v - leg.entry_price) > 1e-6) {
                leg.entry_price = v;
                mutated = true;
            }
        } else if (col == ColStrike) {
            bool ok = false;
            const double v = value.toString().trimmed().remove(QLatin1Char(',')).toDouble(&ok);
            if (ok && std::isfinite(v) && v > 0 && std::abs(v - leg.strike) > 1e-6) {
                leg.strike = v;
                resolve_leg_from_chain(leg);
                mutated = true;
            }
        } else if (col == ColType) {
            const QString t = value.toString().trimmed().toUpper();
            InstrumentType nt = leg.type;
            if (t == QLatin1String("CE") || t == QLatin1String("C"))
                nt = InstrumentType::CE;
            else if (t == QLatin1String("PE") || t == QLatin1String("P"))
                nt = InstrumentType::PE;
            if (nt != leg.type && leg.type != InstrumentType::FUT) {
                leg.type = nt;
                resolve_leg_from_chain(leg);
                mutated = true;
            }
        }
    }
    if (mutated) {
        const QModelIndex left = this->index(index.row(), 0);
        const QModelIndex right = this->index(index.row(), ColCount - 1);
        emit dataChanged(left, right);
        emit legs_changed();
    }
    return mutated;
}

Qt::ItemFlags LegEditorModel::flags(const QModelIndex& index) const {
    if (!index.isValid())
        return Qt::NoItemFlags;
    Qt::ItemFlags f = Qt::ItemIsSelectable | Qt::ItemIsEnabled;
    const int col = index.column();
    if (col == ColActive)
        f |= Qt::ItemIsUserCheckable;
    if (col == ColLots || col == ColEntry || col == ColStrike)
        f |= Qt::ItemIsEditable;
    // Type is only switchable between CE and PE; a futures leg has no call/put side.
    if (col == ColType && legs_.at(index.row()).type != InstrumentType::FUT)
        f |= Qt::ItemIsEditable;
    return f;
}

QVariant LegEditorModel::headerData(int section, Qt::Orientation orient, int role) const {
    if (orient != Qt::Horizontal)
        return {};
    if (section < 0 || section >= ColCount)
        return {};
    if (role == Qt::ToolTipRole) {
        // Units are the single biggest source of misreading on an options
        // blotter — spell them out rather than leaving "Delta" ambiguous.
        const QString tips[ColCount] = {
            tr("Include this leg in analytics and in the order basket."),
            tr("Buy when Lots is positive, Sell when negative."),
            tr("CE = call, PE = put. Double-click to switch side."),
            tr("Strike price. Double-click to change - the contract, lot size, premium and IV are re-read "
               "from the live chain (a strike the chain doesn't carry stays a what-if row that can't be traded)."),
            tr("Signed lots: positive = buy, negative = sell. Quantity = lots × lot size."),
            tr("Entry premium per share (not per lot)."),
            tr("Implied volatility captured when the leg was added."),
            tr("Live premium per share from the option chain."),
            tr("Position delta = per-share delta × lots × lot size (signed)."),
            tr("Mark-to-market P&L = (LTP − entry) × lots × lot size, in %1.")
                .arg(fincept::ui::formatting::currency_name(ccy())),
            QString(),
        };
        return tips[section];
    }
    if (role != Qt::DisplayRole)
        return {};
    // tr() per-call — owning QHeaderView re-polls on QEvent::LanguageChange. The
    // premium columns name the chain's currency unit as the user's settings print it.
    namespace fmt = fincept::ui::formatting;
    const QString headers[ColCount] = {tr("On"),
                                       tr("B/S"),
                                       tr("Type"),
                                       tr("Strike"),
                                       tr("Lots"),
                                       fmt::header(tr("Entry"), ccy()),
                                       tr("IV"),
                                       fmt::header(tr("LTP"), ccy()),
                                       tr("Delta"),
                                       tr("P&L"),
                                       QString()};
    return headers[section];
}

void LegEditorModel::set_legs(const QVector<StrategyLeg>& legs) {
    beginResetModel();
    legs_ = legs;
    endResetModel();
    emit legs_changed();
}

void LegEditorModel::append_leg(const StrategyLeg& leg) {
    beginInsertRows({}, legs_.size(), legs_.size());
    legs_.append(leg);
    endInsertRows();
    emit legs_changed();
}

void LegEditorModel::resolve_leg_from_chain(StrategyLeg& leg) const {
    const auto* row = find_row_in_chain(chain_, leg.strike);
    if (!row || (leg.type != InstrumentType::CE && leg.type != InstrumentType::PE)) {
        // Not a strike the chain carries: keep it as a what-if row, but drop the old
        // contract identity so it can never be sent as the previous strike's order.
        leg.instrument_token = 0;
        leg.symbol.clear();
        return;
    }
    const bool call = (leg.type == InstrumentType::CE);
    leg.instrument_token = call ? row->ce_token : row->pe_token;
    leg.symbol = call ? row->ce_symbol : row->pe_symbol;
    leg.expiry = chain_.expiry;
    leg.iv_at_entry = call ? row->ce_iv : row->pe_iv;
    const double ltp = call ? row->ce_quote.ltp : row->pe_quote.ltp;
    if (ltp > 0)
        leg.entry_price = ltp; // the old premium belonged to a different contract
    // Never invent a lot size (an order quantity multiplier): take the chain row's,
    // else a sibling leg's - every contract on one underlying/expiry shares it. 0
    // stays 0 and Trade All refuses the leg.
    if (row->lot_size > 0) {
        leg.lot_size = row->lot_size;
    } else if (leg.lot_size <= 0) {
        for (const auto& other : legs_)
            if (other.lot_size > 0) {
                leg.lot_size = other.lot_size;
                break;
            }
    }
}

void LegEditorModel::append_blank_leg() {
    StrategyLeg leg;
    leg.type = InstrumentType::CE;
    leg.lots = 1;
    leg.lot_size = 0;
    if (chain_.atm_strike > 0) {
        leg.strike = chain_.atm_strike;
        resolve_leg_from_chain(leg);
    }
    append_leg(leg);
}

void LegEditorModel::remove_row(int row) {
    if (row < 0 || row >= legs_.size())
        return;
    beginRemoveRows({}, row, row);
    legs_.removeAt(row);
    endRemoveRows();
    emit legs_changed();
}

QString LegEditorModel::ccy() const {
    return fno_chain_ccy(chain_.broker_id);
}

void LegEditorModel::set_chain(const fincept::services::options::OptionChain& chain) {
    const bool ccy_changed = fno_chain_ccy(chain.broker_id) != ccy();
    chain_ = chain;
    if (ccy_changed)
        emit headerDataChanged(Qt::Horizontal, 0, ColCount - 1); // the premium columns' unit
    if (legs_.isEmpty())
        return;
    const QModelIndex top_left = index(0, ccy_changed ? ColEntry : ColLtp);
    const QModelIndex bottom_right = index(legs_.size() - 1, ColPnl);
    emit dataChanged(top_left, bottom_right, {Qt::DisplayRole, Qt::ForegroundRole});
}

// ── LegEditorTable ─────────────────────────────────────────────────────────

LegEditorTable::LegEditorTable(QWidget* parent) : QTableView(parent) {
    model_ = new LegEditorModel(this);
    setModel(model_);
    // The model formats in data(): a currency / number-format change repaints its
    // cells and headers from the legs and chain it holds.
    fincept::ui::formatting::refresh_model_on_format_change(model_);

    setAccessibleName(tr("Strategy legs"));
    setAccessibleDescription(
        tr("Editable list of option legs. Space toggles a leg on or off; edit Lots (signed) and Entry premium."));

    setShowGrid(false);
    setAlternatingRowColors(true);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed |
                    QAbstractItemView::SelectedClicked);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);

    horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    horizontalHeader()->setStretchLastSection(true);
    horizontalHeader()->setHighlightSections(false);
    horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
    verticalHeader()->setVisible(false);
    apply_metrics();
    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { apply_metrics(); });

    setStyleSheet(styles::fno_dense_table());
}

void LegEditorTable::apply_metrics() {
    // The widths below are sized for the table's 11px text at the default font
    // size; they scale with the user's font so figures are not elided.
    const int px = fonts::font_px(-3);
    if (px == metrics_font_px_)
        return;
    metrics_font_px_ = px;
    const auto w = [px](int design) { return qMax(design, qRound(design * px / 11.0)); };
    horizontalHeader()->setMinimumSectionSize(w(28));
    horizontalHeader()->resizeSection(LegEditorModel::ColActive, w(32));
    horizontalHeader()->resizeSection(LegEditorModel::ColBuySell, w(40));
    horizontalHeader()->resizeSection(LegEditorModel::ColType, w(36));
    horizontalHeader()->resizeSection(LegEditorModel::ColStrike, w(65));
    horizontalHeader()->resizeSection(LegEditorModel::ColLots, w(45));
    horizontalHeader()->resizeSection(LegEditorModel::ColEntry, w(65));
    horizontalHeader()->resizeSection(LegEditorModel::ColIv, w(52));
    horizontalHeader()->resizeSection(LegEditorModel::ColLtp, w(60));
    horizontalHeader()->resizeSection(LegEditorModel::ColDelta, w(52));
    horizontalHeader()->resizeSection(LegEditorModel::ColPnl, w(78)); // signed amount with its unit
    horizontalHeader()->resizeSection(LegEditorModel::ColDelete, w(28));
    verticalHeader()->setDefaultSectionSize(qMax(24, QFontMetrics(fonts::font(-3)).height() + 8));
}

void LegEditorTable::mousePressEvent(QMouseEvent* event) {
    const QModelIndex idx = indexAt(event->pos());
    if (idx.isValid() && idx.column() == LegEditorModel::ColDelete && event->button() == Qt::LeftButton) {
        model_->remove_row(idx.row());
        return;
    }
    QTableView::mousePressEvent(event);
}

} // namespace fincept::screens::fno
