#pragma once
// TEST STUB for tst_news_rule_service: the real built-in dictionary, without the database.

#include "services/news/NewsTickerTagger.h"

#include <QObject>
#include <QPair>
#include <QString>
#include <QVector>

#include <memory>

namespace fincept::services {

class NewsSymbolDirectory : public QObject {
    Q_OBJECT
  public:
    static NewsSymbolDirectory& instance() {
        static NewsSymbolDirectory s;
        return s;
    }
    static std::shared_ptr<const news_tags::SymbolDictionary> current() {
        static const auto builtin =
            std::make_shared<const news_tags::SymbolDictionary>(news_tags::SymbolDictionary::builtin());
        return builtin;
    }
    void set_alert_symbols(const QVector<QPair<QString, QString>>& symbol_names) { alert_symbols = symbol_names; }

    QVector<QPair<QString, QString>> alert_symbols;

  signals:
    void dictionary_changed();
};

} // namespace fincept::services
