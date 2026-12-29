#pragma once
// ProtectPositionDialog — the stop-loss and target of a position that is held already: set them,
// move them, let the stop follow the price, take them away. ExitPlans carries it out.

#include "trading/ExitPlan.h"

#include <QDialog>
#include <QVector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace fincept::screens {

/// What is held, as the ticket's account sees it.
struct HeldPosition {
    QString account_id;
    QString portfolio_id; // set where the terminal simulates the account
    QString symbol;
    QString exchange;
    QString product;                                   // as product_to_broker_str()
    trading::OrderSide side = trading::OrderSide::Buy; // Buy = long
    double quantity = 0;                               // without a sign
    double average = 0;
    double last = 0;  // 0 = not known
    double worth = 1; // money per 1.00 of price for one unit; 0 = not known
    QString currency; // of its price; empty = not known
};

/// The open stops and targets of exactly this position, those on their way to the broker too.
QVector<trading::ExitPlan> plans_of_position(const HeldPosition& held);
/// Why this one is not in place right now, or nothing when it is.
QString protection_waits_for(const trading::ExitPlan& plan);

class ProtectPositionDialog : public QDialog {
    Q_OBJECT
  public:
    ProtectPositionDialog(QWidget* parent, const HeldPosition& held);

  private:
    const trading::ExitPlan* chosen() const; // null: a new one
    void show_chosen();
    /// Reads the fields, says what the levels mean, and offers what can be done.
    void review();
    void save();

    HeldPosition held_;
    QVector<trading::ExitPlan> plans_;
    double uncovered_ = 0;
    double stop_value_ = 0, target_value_ = 0, trail_value_ = 0, quantity_value_ = 0; // as read by review()

    QComboBox* which_ = nullptr;
    QLineEdit* stop_ = nullptr;
    QLineEdit* target_ = nullptr;
    QCheckBox* trail_ = nullptr;
    QLineEdit* quantity_ = nullptr;
    QLabel* outlook_ = nullptr;
    QLabel* message_ = nullptr;
    QPushButton* save_ = nullptr;
    QPushButton* remove_ = nullptr;
};

} // namespace fincept::screens
