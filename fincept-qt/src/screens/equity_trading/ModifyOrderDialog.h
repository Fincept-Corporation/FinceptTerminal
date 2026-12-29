#pragma once
// ModifyOrderDialog — change a resting order: its type, quantity, limit and trigger. Only what the
// user changed is sent (OrderEdit); a price that was left alone is never rounded or sent again.

#include "trading/TradingTypes.h"

#include <QDialog>

#include <optional>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace fincept::screens {

class ModifyOrderDialog : public QDialog {
    Q_OBJECT
  public:
    /// `order` as its book shows it; `live` = it is at a broker with real money.
    /// Nothing when the user cancelled.
    static std::optional<trading::OrderEdit> ask(QWidget* parent, const trading::BrokerOrderInfo& order, bool live);

  private:
    ModifyOrderDialog(QWidget* parent, const trading::BrokerOrderInfo& order, bool live);
    /// Reads the fields into edit_, shows what is wrong with them, and offers the fields the
    /// chosen type has.
    void review();

    trading::BrokerOrderInfo order_;
    trading::OrderType type_now_;
    trading::OrderEdit edit_;
    QComboBox* type_ = nullptr;
    QLineEdit* quantity_ = nullptr;
    QLineEdit* price_ = nullptr;
    QLineEdit* stop_ = nullptr;
    QLabel* message_ = nullptr;
    QPushButton* save_ = nullptr;
};

} // namespace fincept::screens
