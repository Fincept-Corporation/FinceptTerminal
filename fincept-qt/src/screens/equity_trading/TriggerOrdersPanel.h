#pragma once
// TriggerOrdersPanel — the trigger orders (GTT) of the account: those the user placed and those that
// protect a position (ExitPlans). New, change, cancel.

#include "trading/BrokerAccount.h"
#include "trading/TradingTypes.h"

#include <QVector>
#include <QWidget>

#include <functional>

class QLabel;
class QPushButton;
class QTableWidget;
class QTimer;

namespace fincept::screens {

class TriggerOrdersPanel : public QWidget {
    Q_OBJECT
  public:
    explicit TriggerOrdersPanel(QWidget* parent = nullptr);

    /// Whether the account can have trigger orders at all.
    static bool available(const trading::BrokerAccount& account);
    void set_account(const QString& account_id);
    /// A new one for this instrument; `last_price` 0 = not known.
    void create(const QString& symbol, const QString& exchange, double last_price);

  signals:
    /// NEW was pressed: the screen knows which instrument is on show.
    void new_requested();
    void told(const QString& text, bool ok);

  protected:
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    void refresh();
    void show_orders();
    void change(const trading::GttOrder& order);
    void cancel(const trading::GttOrder& order);
    void send(const trading::GttOrder& order);
    /// Runs a broker call on a worker; what it answers ("" = done) is told, and the list read again.
    void run(std::function<QString()> call, const QString& done);
    void say(const QString& text);
    void retranslate();

    QString account_id_;
    QVector<trading::GttOrder> orders_;
    int asked_ = 0; // answers for an earlier account or request are dropped
    QLabel* hint_ = nullptr;
    QPushButton* new_btn_ = nullptr;
    QPushButton* refresh_btn_ = nullptr;
    QTableWidget* table_ = nullptr;
    QTimer* again_ = nullptr; // a stop has changed: read the list soon
};

} // namespace fincept::screens
