#pragma once
// TriggerOrderDialog — a trigger order (GTT), new or changed: one trigger, or a stop and a target of
// which the first to fire cancels the other.

#include "trading/BrokerInterface.h"
#include "trading/TradingTypes.h"

#include <QDialog>

#include <optional>

class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;

namespace fincept::screens {

class TriggerOrderDialog : public QDialog {
    Q_OBJECT
  public:
    /// What the venue takes.
    struct Terms {
        bool live = true; // with real money
        bool one_cancels_other = false;
        QVector<trading::ProductTypeDef> products;
        double tick = 0.05;
        bool option = false;
    };
    /// `order`: the one to change, or for a new one its instrument and last price alone.
    /// Nothing when the user cancelled.
    static std::optional<trading::GttOrder> ask(QWidget* parent, const trading::GttOrder& order, const Terms& terms);

  private:
    TriggerOrderDialog(QWidget* parent, const trading::GttOrder& order, const Terms& terms);
    void review();

    trading::GttOrder order_;
    Terms terms_;
    QFormLayout* form_ = nullptr;
    QComboBox* side_ = nullptr;
    QComboBox* kind_ = nullptr;
    QComboBox* product_ = nullptr;
    QLineEdit* quantity_ = nullptr;
    QLineEdit* trigger_[2] = {}; // alone, or the stop and the target
    QLineEdit* limit_[2] = {};
    bool own_limit_[2] = {}; // typed by the user
    QLabel* outlook_ = nullptr;
    QLabel* message_ = nullptr;
    QPushButton* send_ = nullptr;
};

} // namespace fincept::screens
