#pragma once
// OrderConfirmDialog — the one question before the legs of a strategy go out: every leg with its quantity,
// price and product, the account and whether that is LIVE or PAPER, and the margin the broker asks for.
// Account, product and kind of price can be changed here; what is confirmed is what the table shows.
//
// It places nothing: StrategyOrderFlow does, with account_id() and terms().

#include "screens/fno/StrategyTicket.h"
#include "services/options/StrategyOrders.h"

#include <QDialog>
#include <QString>

#include <optional>

class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;

namespace fincept::screens::fno {

class OrderConfirmDialog : public QDialog {
    Q_OBJECT
  public:
    explicit OrderConfirmDialog(const StrategyTicket& ticket, QWidget* parent = nullptr);

    QString account_id() const;
    fincept::services::options::StrategyTerms terms() const;
    /// What the broker asks for these legs; nothing before it has answered.
    const std::optional<fincept::services::options::StrategyMargin>& margin() const { return margin_; }

    /// Is there an account that can trade this broker's contracts?
    static bool has_account(const QString& broker_id);
    /// Why `legs` cannot be sent under `terms`, whatever the account; empty = they can.
    static QString objection_to(const QVector<fincept::services::options::StrategyOrderLeg>& legs,
                                const fincept::services::options::StrategyTerms& terms);

  protected:
    void changeEvent(QEvent* event) override;

  private:
    void setup_ui();
    void fill_choices();
    /// Another account, product or kind of price.
    void on_choice();
    void render();
    void render_legs();
    void render_margin();
    void ask_margin();
    /// Why the legs cannot be sent as they are; empty = they can.
    QString objection() const;

    StrategyTicket ticket_;
    std::optional<fincept::services::options::StrategyMargin> margin_;
    int margin_request_ = 0; ///< answers to an earlier choice are dropped
    bool margin_waiting_ = false;

    QLabel* mode_label_ = nullptr;
    QLabel* title_label_ = nullptr;
    QLabel* sub_label_ = nullptr;
    QComboBox* account_combo_ = nullptr;
    QComboBox* product_combo_ = nullptr;
    QComboBox* price_combo_ = nullptr;
    QLabel* account_key_ = nullptr;
    QLabel* product_key_ = nullptr;
    QLabel* price_key_ = nullptr;
    QTableWidget* legs_table_ = nullptr;
    QLabel* note_label_ = nullptr;
    QLabel* objection_label_ = nullptr;
    QLabel* premium_key_ = nullptr;
    QLabel* premium_value_ = nullptr;
    QLabel* bounds_key_ = nullptr;
    QLabel* bounds_value_ = nullptr;
    QLabel* margin_key_ = nullptr;
    QLabel* margin_value_ = nullptr;
    QLabel* funds_key_ = nullptr;
    QLabel* funds_value_ = nullptr;
    QPushButton* place_btn_ = nullptr;
    QPushButton* cancel_btn_ = nullptr;
};

} // namespace fincept::screens::fno
