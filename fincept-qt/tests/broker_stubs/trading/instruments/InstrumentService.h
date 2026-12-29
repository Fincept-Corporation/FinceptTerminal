#pragma once
// Stand-in for the instrument lists in unit tests: the real name lookup (InstrumentResolve.h)
// over the rows a test puts in.
#include "trading/TradingTypes.h"
#include "trading/instruments/InstrumentResolve.h"

#include <QObject>

#include <deque>
#include <optional>

namespace fincept::trading {

class InstrumentService : public QObject {
    Q_OBJECT
  public:
    static InstrumentService& instance() {
        static InstrumentService service;
        return service;
    }
    void refresh(const QString&, const BrokerCredentials&) {}
    void keep_current(const QString&, const BrokerCredentials&) {}
    void load_from_db_worker(const QString&) {}
    bool has_list(const QString&) const { return with_list; }
    bool is_loaded(const QString&) const { return loaded; }

    std::optional<Instrument> resolve(const QString& symbol, const QString&, const QString& exchange_hint = {}) const {
        InstrumentsByName by_symbol, by_brsymbol;
        for (const Instrument& inst : rows) {
            by_symbol.insert({inst.symbol, inst.exchange}, &inst);
            by_brsymbol.insert({inst.brsymbol.toUpper(), inst.brexchange}, &inst);
        }
        const Instrument* inst = resolve_listing(by_symbol, by_brsymbol, parse_instrument_query(symbol, exchange_hint));
        return inst ? std::optional<Instrument>(*inst) : std::nullopt;
    }
    std::optional<Instrument> find(const QString& symbol, const QString& exchange, const QString&) const {
        return first([&](const Instrument& i) { return i.symbol == symbol && i.exchange == exchange; });
    }
    std::optional<Instrument> find_by_token(qint64 token, const QString& exchange, const QString&) const {
        return first([&](const Instrument& i) { return i.instrument_token == token && i.exchange == exchange; });
    }
    std::optional<qint64> instrument_token(const QString& symbol, const QString& exchange, const QString& id) const {
        const auto inst = find(symbol, exchange, id);
        return inst ? std::optional<qint64>(inst->instrument_token) : std::nullopt;
    }
    std::optional<QString> to_brsymbol(const QString& symbol, const QString& exchange, const QString& id) const {
        const auto inst = find(symbol, exchange, id);
        return inst ? std::optional<QString>(inst->brsymbol) : std::nullopt;
    }
    std::optional<QString> from_brsymbol(const QString& name, const QString& exchange, const QString&) const {
        const auto inst = first([&](const Instrument& i) { return i.brsymbol == name && i.brexchange == exchange; });
        return inst ? std::optional<QString>(inst->symbol) : std::nullopt;
    }

    QVector<Instrument> find_options_for_underlying(const QString&, const QString& underlying, const QString& expiry,
                                                    const QString& exchange = "NFO") const {
        QVector<Instrument> contracts;
        for (const Instrument& inst : rows) {
            const bool contract =
                inst.instrument_type != InstrumentType::EQ && inst.instrument_type != InstrumentType::INDEX;
            if (contract && inst.name == underlying && inst.expiry == expiry && inst.exchange == exchange)
                contracts.append(inst);
        }
        return contracts;
    }

    bool with_list = true;
    bool loaded = true;
    std::deque<Instrument> rows;

  signals:
    void cache_ready(const QString& broker_id);
    void refresh_failed(const QString& broker_id, const QString& error);

  private:
    template <typename Matches>
    std::optional<Instrument> first(Matches matches) const {
        for (const Instrument& inst : rows) {
            if (matches(inst))
                return inst;
        }
        return std::nullopt;
    }
};

} // namespace fincept::trading
