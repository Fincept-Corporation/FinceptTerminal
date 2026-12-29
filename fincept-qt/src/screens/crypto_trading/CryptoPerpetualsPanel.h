#pragma once
// CryptoPerpetualsPanel — every perpetual contract of the exchange: funding, open interest, volume. The FUNDING page
// of the bottom panel; reads crypto:perpetuals:<exchange> while it is shown.

#include "services/crypto/Perpetuals.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QStackedWidget;
class QTableWidget;

namespace fincept::ui {
class EmptyState;
}

namespace fincept::screens::crypto {

class CryptoPerpetualsPanel : public QWidget {
    Q_OBJECT
  public:
    explicit CryptoPerpetualsPanel(QWidget* parent = nullptr);

    void set_exchange(const QString& exchange_id);

  signals:
    /// A contract was double-clicked.
    void symbol_selected(const QString& symbol);

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    void subscribe();
    void rebuild();
    void retranslate();

    QLineEdit* filter_ = nullptr;
    QComboBox* least_volume_ = nullptr;
    QLabel* summary_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    QTableWidget* table_ = nullptr;
    ui::EmptyState* state_ = nullptr;

    QString exchange_;
    services::crypto::PerpetualList list_;
    QString error_; ///< why the last read failed
};

} // namespace fincept::screens::crypto
