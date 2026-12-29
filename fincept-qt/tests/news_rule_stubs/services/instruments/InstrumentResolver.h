#pragma once
// TEST STUB for tst_news_rule_service: answers from a table, later, as the real one does.

#include "core/instrument/Instrument.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>

namespace fincept::services {

struct ResolveResult {
    QVector<fincept::core::instrument::Instrument> matches;
    bool exact = false;
};

class InstrumentResolver {
  public:
    using Callback = std::function<void(const ResolveResult&)>;

    static InstrumentResolver& instance() {
        static InstrumentResolver r;
        return r;
    }
    quint64 resolve_stored(const QString& symbol, const QString&, QObject* context, Callback cb) {
        const ResolveResult answer = answers.value(symbol);
        QTimer::singleShot(0, context, [answer, cb]() { cb(answer); });
        return ++asked;
    }

    QHash<QString, ResolveResult> answers;
    quint64 asked = 0;
};

} // namespace fincept::services
