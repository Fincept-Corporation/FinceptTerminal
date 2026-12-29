#pragma once
// TEST STUB for tst_calendar_services: the user's holdings and watchlists, given by the test.

#include <QHash>
#include <QObject>
#include <QPair>
#include <QStringList>
#include <QVector>

namespace fincept::services {

class NewsSymbolDirectory : public QObject {
    Q_OBJECT
  public:
    static NewsSymbolDirectory& instance() {
        static NewsSymbolDirectory s;
        return s;
    }
    bool loaded() const { return is_loaded; }
    void request_reload() { ++reloads; }
    QStringList held_symbols() const { return held; }
    QHash<QString, QStringList> watchlist_symbols() const { return lists; }
    QVector<QPair<QString, QString>> watchlists() const { return names; }

    bool is_loaded = false;
    int reloads = 0;
    QStringList held;
    QHash<QString, QStringList> lists;
    QVector<QPair<QString, QString>> names;

  signals:
    void dictionary_changed();
};

} // namespace fincept::services
