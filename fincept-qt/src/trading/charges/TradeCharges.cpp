#include "trading/charges/TradeCharges.h"

#include "trading/charges/ContractName.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QLatin1String>
#include <QVarLengthArray>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace fincept::trading::charges {

namespace tch_detail {

// ── The rates ────────────────────────────────────────────────────────────────

enum Segment : unsigned {
    kDelivery = 1U << 0U,
    kIntraday = 1U << 1U,
    kFutures = 1U << 2U,
    kOptions = 1U << 3U,
    kCurrencyFutures = 1U << 4U,
    kCurrencyOptions = 1U << 5U,
    kCommodityFutures = 1U << 6U,
    kCommodityOptions = 1U << 7U,
    kShares = kDelivery | kIntraday,
    kCommodities = kCommodityFutures | kCommodityOptions,
    kEverything = 0xFFU,
};

enum class Item {
    Tax,          ///< STT, for commodities CTT
    ExerciseTax,  ///< STT on the value an option is worth when it is exercised at expiry
    Exchange,     ///< transaction charge
    Fund,         ///< contribution to the exchange's investor protection fund, charged beside it
    Regulator,    ///< SEBI turnover fee
    Stamp,        ///< stamp duty
    Gst,          ///< on brokerage, transaction charge and fund
    RegulatorGst, ///< on the SEBI fee
};

struct Rate {
    int from; ///< first day, yyyymmdd
    Item item;
    unsigned segments;
    const char* exchange;  ///< "" = all of them
    const char* contracts; ///< only contracts on these, before a row for all ("")
    double buy;            ///< percent of the order's value
    double sell;
    int until = 0; ///< last day of an exception; 0 = until the next row
};

constexpr int kRatesChecked = 20261228;

// No tax on them, and a tenth of the SEBI fee.
constexpr const char* kFarmGoods = "CARDAMOM CASTORSEED COTTON COTTONCNDY COTTONOIL CPO KAPAS MENTHAOIL PEPPER "
                                   "RBDPMOLEIN RUBBER SUNOIL";

// Percent of the order's value, for options of the premium. A trade takes the newest row that is
// not younger than itself. Read on 28 December 2026 from https://zerodha.com/charges, its archived
// copies since July 2020 and its bulletins, and from the sources named at each block. To add a
// change: one row with its first day.
//
// Until September 2024 NSE and BSE billed brokers by the size of their business; the rows hold the
// highest step, which is what brokers passed on to their clients. Not in here: BSE's higher fees for
// its restricted share groups (X, XT, Z, ZP, SS, ST), NSE's rebate of August to October 2020 on
// smaller shares, and MCX's lower fees for some farm goods before October 2024.
constexpr Rate kRates[] = {
    // Transaction tax. Finance Acts of 2013, 2016 and 2019 (in force when the table starts), 2023
    // (circular NSE/FATAX/56235), 2024 (No. 2) and 2026. Unchanged for shares and commodities.
    {20200701, Item::Tax, kDelivery, "", "", 0.1, 0.1},
    {20200701, Item::Tax, kIntraday, "", "", 0, 0.025},
    {20200701, Item::Tax, kFutures, "", "", 0, 0.01},
    {20230401, Item::Tax, kFutures, "", "", 0, 0.0125},
    {20241001, Item::Tax, kFutures, "", "", 0, 0.02},
    {20260401, Item::Tax, kFutures, "", "", 0, 0.05},
    {20200701, Item::Tax, kOptions, "", "", 0, 0.05},
    {20230401, Item::Tax, kOptions, "", "", 0, 0.0625},
    {20241001, Item::Tax, kOptions, "", "", 0, 0.1},
    {20260401, Item::Tax, kOptions, "", "", 0, 0.15},
    {20200701, Item::ExerciseTax, kOptions, "", "", 0, 0.125},
    {20260401, Item::ExerciseTax, kOptions, "", "", 0, 0.15},
    {20200701, Item::Tax, kCurrencyFutures | kCurrencyOptions, "", "", 0, 0},
    {20200701, Item::Tax, kCommodityFutures, "", "", 0, 0.01},
    {20200701, Item::Tax, kCommodityFutures, "", kFarmGoods, 0, 0},
    {20200701, Item::Tax, kCommodityOptions, "", "", 0, 0.05},

    // Stamp duty, the same in every state since 1 July 2020 (Indian Stamp Act, Schedule I).
    {20200701, Item::Stamp, kDelivery, "", "", 0.015, 0},
    {20200701, Item::Stamp, kIntraday, "", "", 0.003, 0},
    {20200701, Item::Stamp, kFutures | kCommodityFutures, "", "", 0.002, 0},
    {20200701, Item::Stamp, kOptions | kCommodityOptions, "", "", 0.003, 0},
    {20200701, Item::Stamp, kCurrencyFutures | kCurrencyOptions, "", "", 0.0001, 0},

    // SEBI: 10 rupees a crore, half of it from June 2020 to March 2021 (circular NSE/FA/44514).
    {20200701, Item::Regulator, kEverything, "", "", 0.00005, 0.00005},
    {20210401, Item::Regulator, kEverything, "", "", 0.0001, 0.0001},
    {20200701, Item::Regulator, kCommodities, "", kFarmGoods, 0.00001, 0.00001},

    // GST: 18 %, since 18 July 2022 on SEBI's fee too (SEBI/HO/GSD/TAD/CIR/P/2022/0097).
    {20200701, Item::Gst, kEverything, "", "", 18, 18},
    {20200701, Item::RegulatorGst, kEverything, "", "", 0, 0},
    {20220718, Item::RegulatorGst, kEverything, "", "", 18, 18},

    // NSE. Circulars NSE/FA/46730 (from 1 January 2021), 56129 (1 April 2023), 64323 (1 October
    // 2024) and 73061 (1 March 2026). The last one moved the contribution to the investor protection
    // fund into the transaction charge: the two together have been 307, 183 and 3,553 rupees a crore
    // since October 2024.
    {20200701, Item::Exchange, kShares, "NSE", "", 0.00325, 0.00325},
    {20210101, Item::Exchange, kShares, "NSE", "", 0.00345, 0.00345},
    {20230401, Item::Exchange, kShares, "NSE", "", 0.00325, 0.00325},
    {20240401, Item::Exchange, kShares, "NSE", "", 0.00322, 0.00322},
    {20241001, Item::Exchange, kShares, "NSE", "", 0.00297, 0.00297},
    {20260301, Item::Exchange, kShares, "NSE", "", 0.0030699, 0.0030699},
    {20200701, Item::Exchange, kFutures, "NFO", "", 0.0019, 0.0019},
    {20210101, Item::Exchange, kFutures, "NFO", "", 0.002, 0.002},
    {20230401, Item::Exchange, kFutures, "NFO", "", 0.0019, 0.0019},
    {20240401, Item::Exchange, kFutures, "NFO", "", 0.00188, 0.00188},
    {20241001, Item::Exchange, kFutures, "NFO", "", 0.00173, 0.00173},
    {20260301, Item::Exchange, kFutures, "NFO", "", 0.0018299, 0.0018299},
    {20200701, Item::Exchange, kOptions, "NFO", "", 0.05, 0.05},
    {20210101, Item::Exchange, kOptions, "NFO", "", 0.053, 0.053},
    {20230401, Item::Exchange, kOptions, "NFO", "", 0.05, 0.05},
    {20240401, Item::Exchange, kOptions, "NFO", "", 0.0495, 0.0495},
    {20241001, Item::Exchange, kOptions, "NFO", "", 0.03503, 0.03503},
    {20260301, Item::Exchange, kOptions, "NFO", "", 0.0355299, 0.0355299},
    {20200701, Item::Fund, kShares, "NSE", "", 0.0000001, 0.0000001},
    {20230401, Item::Fund, kShares, "NSE", "", 0.0001, 0.0001},
    {20260301, Item::Fund, kShares, "NSE", "", 0.0000001, 0.0000001},
    {20200701, Item::Fund, kFutures | kOptions, "NFO", "", 0.0000001, 0.0000001},
    {20230401, Item::Fund, kFutures, "NFO", "", 0.0001, 0.0001},
    {20230401, Item::Fund, kOptions, "NFO", "", 0.0005, 0.0005},
    {20260301, Item::Fund, kFutures | kOptions, "NFO", "", 0.0000001, 0.0000001},
    // Free of charge while the contracts are new (circular NSE/FA/75961).
    {20260812, Item::Exchange, kFutures | kOptions, "NFO", "NIFTYFPI", 0, 0, 20270228},
    // Currencies; their share for the fund since 2011 (circular NSE/F&A/18608).
    {20200701, Item::Exchange, kCurrencyFutures, "CDS", "", 0.0009, 0.0009},
    {20241001, Item::Exchange, kCurrencyFutures, "CDS", "", 0.00035, 0.00035},
    {20200701, Item::Exchange, kCurrencyOptions, "CDS", "", 0.035, 0.035},
    {20241001, Item::Exchange, kCurrencyOptions, "CDS", "", 0.0311, 0.0311},
    {20200701, Item::Fund, kCurrencyFutures, "CDS", "", 0.00005, 0.00005},
    {20200701, Item::Fund, kCurrencyOptions, "CDS", "", 0.002, 0.002},
    // Commodities on NSE (circular NSE/FA/61380).
    {20240401, Item::Exchange, kCommodityFutures, "NCO", "", 0.0001, 0.0001},
    {20240401, Item::Exchange, kCommodityOptions, "NCO", "", 0.001, 0.001},

    // BSE. Shares: raised on 1 March 2021 and 1 December 2022, lowered on 1 January 2027. Options on
    // SENSEX and BANKEX: 1 November 2023 (SENSEX, nearest expiry), 13 May 2024, 1 October 2024, 1 January 2027.
    // Currency futures: the changes of 2023 from the first day the price list showed them.
    {20200701, Item::Exchange, kShares, "BSE", "", 0.003, 0.003},
    {20210301, Item::Exchange, kShares, "BSE", "", 0.00345, 0.00345},
    {20221201, Item::Exchange, kShares, "BSE", "", 0.00375, 0.00375},
    {20270101, Item::Exchange, kShares, "BSE", "", 0.003, 0.003},
    {20200701, Item::Exchange, kFutures, "BFO", "", 0, 0},
    {20200701, Item::Exchange, kOptions, "BFO", "", 0.005, 0.005},
    {20200701, Item::Exchange, kOptions, "BFO", "FOCIT", 0, 0},
    {20231101, Item::Exchange, kOptions, "BFO", "SENSEX", 0.0375, 0.0375},
    {20240513, Item::Exchange, kOptions, "BFO", "SENSEX BANKEX", 0.0495, 0.0495},
    {20241001, Item::Exchange, kOptions, "BFO", "SENSEX BANKEX", 0.0325, 0.0325},
    {20270101, Item::Exchange, kOptions, "BFO", "SENSEX BANKEX", 0.0355, 0.0355},
    {20200701, Item::Exchange, kCurrencyFutures, "BCD", "", 0.00022, 0.00022},
    {20230531, Item::Exchange, kCurrencyFutures, "BCD", "", 0.00025, 0.00025},
    {20230922, Item::Exchange, kCurrencyFutures, "BCD", "", 0.0009, 0.0009},
    {20241001, Item::Exchange, kCurrencyFutures, "BCD", "", 0.00045, 0.00045},
    {20200701, Item::Exchange, kCurrencyOptions, "BCD", "", 0.001, 0.001},

    // MCX. Options were free until 30 September 2021 (circular MCX/TRD/594/2021); from 1 October 2024
    // MCX/F&A/631/2024.
    {20200701, Item::Exchange, kCommodityFutures, "MCX", "", 0.0026, 0.0026},
    {20241001, Item::Exchange, kCommodityFutures, "MCX", "", 0.0021, 0.0021},
    {20200701, Item::Exchange, kCommodityOptions, "MCX", "", 0, 0},
    {20211001, Item::Exchange, kCommodityOptions, "MCX", "", 0.05, 0.05},
    {20241001, Item::Exchange, kCommodityOptions, "MCX", "", 0.0418, 0.0418},
};

// ── Contract sizes ───────────────────────────────────────────────────────────

struct LotValue {
    const char* exchange;
    const char* contracts;
    double rupees; ///< that one lot gains when the price rises by one
};

// Read on 28 December 2026 from the contract lists of Upstox, 5paisa, Groww and Shoonya, which agree.
// Not in here: futures on MCX's indices, whose size the exchange changes, and contracts that are not
// settled in rupees.
constexpr LotValue kLotValues[] = {
    {"MCX", "GOLDGUINEA GOLDPETAL GOLDTEN SILVERMIC", 1},
    {"MCX", "SILVERM STEELREBAR", 5},
    {"MCX", "CRUDEOILM GOLDM SILVER100", 10},
    {"MCX", "COTTON", 25},
    {"MCX", "SILVER", 30},
    {"MCX", "ELECDMBL", 50},
    {"MCX", "CARDAMOM CRUDEOIL GOLD", 100},
    {"MCX", "KAPAS", 200},
    {"MCX", "NATGASMINI NICKEL", 250},
    {"MCX", "MENTHAOIL", 360},
    {"MCX", "COTTONOIL NATGASLITE SUNOIL", 500},
    {"MCX", "ALUMINI LEADMINI ZINCMINI", 1000},
    {"MCX", "NATURALGAS", 1250},
    {"MCX", "COPPER", 2500},
    {"MCX", "ALUMINIUM LEAD ZINC", 5000},
    {"NCO", "GOLD10G GOLD1G GOLDGUINEA SILVER100", 1},
    {"NCO", "SILVERM", 5},
    {"NCO", "CRUDEOILM GOLDM", 10},
    {"NCO", "SILVER", 30},
    {"NCO", "ELECMBL", 50},
    {"NCO", "BRCRUDEOIL CRUDEOIL GOLD", 100},
    {"NCO", "NATGASIND NATGASMINI", 250},
    {"NCO", "ALUMINI LEADMINI ZINCMINI", 1000},
    {"NCO", "NATURALGAS", 1250},
    {"NCO", "NICKEL", 1500},
    {"NCO", "COPPER", 2500},
    {"NCO", "ALUMINIUM LEAD ZINC", 5000},
    {"CDS", "EURINR GBPINR JPYINR USDINR", 1000},
    {"BCD", "EURINR GBPINR JPYINR USDINR", 1000},
};

// ── Reading them ─────────────────────────────────────────────────────────────

int day_number(const QDate& day) {
    return day.year() * 10000 + day.month() * 100 + day.day();
}

QDate date_of(int number) {
    return QDate(number / 10000, number / 100 % 100, number % 100);
}

/// Is `name` one of the words of `list`?
bool listed(QLatin1String list, const QString& name) {
    for (const auto word : list.tokenize(QLatin1Char(' '))) {
        if (word == name)
            return true;
    }
    return false;
}

struct Where {
    QString exchange;
    QString underlying;
    int day = 0;
};

const Rate* find_rate(Item item, Segment segment, const Where& where) {
    const Rate* best = nullptr;
    for (const Rate& rate : kRates) {
        if (rate.item != item || (rate.segments & segment) == 0 || rate.from > where.day ||
            (rate.until != 0 && where.day > rate.until))
            continue;
        if (*rate.exchange != '\0' && where.exchange != QLatin1String(rate.exchange))
            continue;
        const bool particular = *rate.contracts != '\0';
        if (particular && !listed(QLatin1String(rate.contracts), where.underlying))
            continue;
        const bool best_particular = best && *best->contracts != '\0';
        if (!best || (particular && !best_particular) || (particular == best_particular && rate.from > best->from))
            best = &rate;
    }
    return best;
}

std::optional<Segment> segment_of(const QString& exchange, const std::optional<ContractParts>& contract) {
    if (exchange == QLatin1String("NSE") || exchange == QLatin1String("BSE"))
        return kDelivery; // the caller splits off what is intraday
    if (!contract)
        return std::nullopt;
    const bool option = contract->is_option();
    if (exchange == QLatin1String("NFO") || exchange == QLatin1String("BFO"))
        return option ? kOptions : kFutures;
    if (exchange == QLatin1String("CDS") || exchange == QLatin1String("BCD"))
        return option ? kCurrencyOptions : kCurrencyFutures;
    return option ? kCommodityOptions : kCommodityFutures;
}

/// The part of an order in one segment.
struct Part {
    Segment segment = kDelivery;
    double value = 0;
};

/// Adds up one order's items, and notices when a rate is missing.
class Bill {
  public:
    Bill(Where where, bool buy) : where_(std::move(where)), buy_(buy) {}

    /// `value`'s share for `item`.
    double take(Item item, const Part& part) {
        const Rate* rate = find_rate(item, part.segment, where_);
        if (!rate) {
            complete_ = false;
            return 0;
        }
        return part.value * (buy_ ? rate->buy : rate->sell) / 100.0;
    }

    bool complete() const { return complete_; }

  private:
    Where where_;
    bool buy_;
    bool complete_ = true;
};

double broker_fee(const BrokeragePlan& plan, double percentage_part, const Order& order, double flat) {
    double fee = percentage_part;
    if (plan.max_per_order > 0)
        fee = std::min(fee, plan.max_per_order);
    fee += flat + plan.per_order + plan.per_unit * order.quantity;
    return std::max(fee, plan.min_per_order);
}

std::optional<Charges> work_out(const Order& order, const BrokeragePlan& plan) {
    if (!(order.quantity > 0) || !(order.price >= 0) || !(order.multiplier > 0) || !std::isfinite(order.quantity) ||
        !std::isfinite(order.price) || !std::isfinite(order.multiplier))
        return std::nullopt;
    const double value = order.quantity * order.price * order.multiplier;
    Charges c;
    if (!is_indian_exchange(order.exchange)) {
        c.brokerage = broker_fee(plan, value * plan.percent / 100.0, order, 0);
        return c;
    }
    const QString exchange = order.exchange.trimmed().toUpper();
    const auto contract = contract_parts(order.symbol);
    const auto segment = segment_of(exchange, contract);
    if (!segment || !order.day.isValid())
        return std::nullopt;

    QVarLengthArray<Part, 2> parts;
    double delivered = 0;
    if (*segment == kDelivery) {
        const double same_day = std::clamp(order.intraday_quantity, 0.0, order.quantity) / order.quantity * value;
        delivered = value - same_day;
        if (same_day > 0)
            parts.append({kIntraday, same_day});
        if (delivered > 0 || same_day <= 0)
            parts.append({kDelivery, delivered});
    } else {
        parts.append({*segment, value});
    }

    Bill bill({exchange, contract ? contract->underlying : order.symbol.trimmed().toUpper(), day_number(order.day)},
              order.buy);
    const bool option = contract && contract->is_option();
    const double percentage =
        option ? 0.0 : ((value - delivered) * plan.percent + delivered * plan.delivery_percent) / 100.0;
    c.brokerage = broker_fee(plan, percentage, order, option ? plan.per_option_order : 0.0);
    for (const Part& part : parts) {
        if (order.settled_at_expiry) {
            // Only the holder of an option that was worth something pays: the tax on what it was
            // worth. Closing his position is a sale.
            if (option && part.segment == kOptions)
                c.stt += bill.take(Item::ExerciseTax, part);
            continue;
        }
        c.stt += bill.take(Item::Tax, part);
        c.exchange += bill.take(Item::Exchange, part);
        if (exchange == QLatin1String("NSE") || exchange == QLatin1String("NFO") || exchange == QLatin1String("CDS"))
            c.exchange += bill.take(Item::Fund, part);
        c.regulator += bill.take(Item::Regulator, part);
        c.stamp += bill.take(Item::Stamp, part);
    }
    if (!order.buy && *segment == kDelivery && delivered > 0)
        c.depository = plan.per_delivery_sale;
    c.gst = bill.take(Item::Gst, {parts.first().segment, c.brokerage + c.exchange}) +
            bill.take(Item::RegulatorGst, {parts.first().segment, c.regulator});
    return bill.complete() ? std::optional(c) : std::nullopt;
}

} // namespace tch_detail

// ── Interface ────────────────────────────────────────────────────────────────

Charges& Charges::operator+=(const Charges& other) {
    brokerage += other.brokerage;
    stt += other.stt;
    exchange += other.exchange;
    regulator += other.regulator;
    stamp += other.stamp;
    gst += other.gst;
    depository += other.depository;
    return *this;
}

Charges Charges::scaled(double share) const {
    return {brokerage * share, stt * share, exchange * share,  regulator * share,
            stamp * share,     gst * share, depository * share};
}

BrokeragePlan indian_plan() {
    BrokeragePlan plan;
    plan.percent = 0.03;
    plan.max_per_order = 20;
    plan.per_option_order = 20;
    return plan;
}

namespace {
// Name in the stored plan, and the field it is.
struct TchPlanField {
    const char* name;
    double BrokeragePlan::*field;
};
constexpr TchPlanField kTchPlanFields[] = {
    {"percent", &BrokeragePlan::percent},
    {"max_per_order", &BrokeragePlan::max_per_order},
    {"delivery_percent", &BrokeragePlan::delivery_percent},
    {"per_option_order", &BrokeragePlan::per_option_order},
    {"per_delivery_sale", &BrokeragePlan::per_delivery_sale},
    {"per_order", &BrokeragePlan::per_order},
    {"per_unit", &BrokeragePlan::per_unit},
    {"min_per_order", &BrokeragePlan::min_per_order},
};
} // namespace

QString plan_to_json(const BrokeragePlan& plan) {
    QJsonObject o;
    for (const TchPlanField& f : kTchPlanFields)
        o.insert(QLatin1String(f.name), plan.*f.field);
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

std::optional<BrokeragePlan> plan_from_json(const QString& json) {
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isObject() || doc.object().isEmpty())
        return std::nullopt;
    const QJsonObject o = doc.object();
    BrokeragePlan plan;
    for (const TchPlanField& f : kTchPlanFields) {
        const double value = o.value(QLatin1String(f.name)).toDouble();
        plan.*f.field = std::isfinite(value) && value > 0 ? value : 0;
    }
    return plan;
}

bool is_indian_exchange(const QString& exchange) {
    static constexpr const char* kExchanges[] = {"NSE", "BSE", "NFO", "BFO", "CDS", "BCD", "MCX", "NCO", "NCDEX"};
    const QString name = exchange.trimmed().toUpper();
    return std::any_of(std::begin(kExchanges), std::end(kExchanges),
                       [&name](const char* e) { return name == QLatin1String(e); });
}

std::optional<double> point_value(const QString& exchange, const QString& symbol, double lot_size) {
    using namespace tch_detail;
    const QString market = exchange.trimmed().toUpper();
    const auto contract = contract_parts(symbol);
    if (market == QLatin1String("NSE") || market == QLatin1String("BSE") || market == QLatin1String("NFO") ||
        market == QLatin1String("BFO"))
        return 1;
    if (is_indian_exchange(market)) {
        if (!contract || !(lot_size > 0))
            return std::nullopt;
        for (const LotValue& lot : kLotValues) {
            if (market == QLatin1String(lot.exchange) && listed(QLatin1String(lot.contracts), contract->underlying))
                return lot.rupees / lot_size;
        }
        return std::nullopt;
    }
    // Futures and MetaTrader's lots: each instrument has a size of its own.
    if (listed(QLatin1String("FOREX CME CBOT NYMEX COMEX CFE GLOBEX EUREX ICE IFUS IFEU HKFE"), market))
        return std::nullopt;
    if (!contract)
        return 1;
    // A digit behind the ticker marks a contract that a split or a merger has changed.
    if (contract->us_option && !contract->underlying.back().isDigit())
        return 100;
    return std::nullopt;
}

std::optional<Charges> order_charges(const Order& order, const BrokeragePlan& plan) {
    return tch_detail::work_out(order, plan);
}

std::optional<double> break_even_price(const Order& entry, const BrokeragePlan& plan) {
    const auto in = order_charges(entry, plan);
    if (!in)
        return std::nullopt;
    Order exit = entry;
    exit.buy = !entry.buy;
    const double size = entry.quantity * entry.multiplier;
    // What the exit costs hardly depends on its price, so putting the price back in settles at once.
    for (int i = 0; i < 100; ++i) {
        const auto out = order_charges(exit, plan);
        if (!out)
            return std::nullopt;
        const double move = (in->total() + out->total()) / size;
        const double price = entry.buy ? entry.price + move : entry.price - move;
        if (!(price > 0) || !std::isfinite(price))
            return std::nullopt;
        if (std::abs(price - exit.price) <= 1e-10 * price)
            return price;
        exit.price = price;
    }
    return exit.price;
}

QDate rates_checked() {
    return tch_detail::date_of(tch_detail::kRatesChecked);
}

} // namespace fincept::trading::charges
