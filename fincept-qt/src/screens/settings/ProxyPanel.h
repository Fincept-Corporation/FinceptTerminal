#pragma once
// ProxyPanel.h — how the terminal reaches the internet: as the computer does, directly, or through a
// proxy named here. A block of Settings › Data Sources; services/connectivity/ProxyService does the work.

#include "core/net/ProxyConfig.h"

#include <QFrame>

class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;

namespace fincept::screens {

class ProxyPanel : public QFrame {
    Q_OBJECT
  public:
    explicit ProxyPanel(QWidget* parent = nullptr);

  protected:
    void showEvent(QShowEvent* e) override;
    void changeEvent(QEvent* e) override;

  private:
    void apply_theme();
    void retranslateUi();
    void load();
    /// What the form says; `problem` is set when it cannot be used.
    net::ProxySettings entered(QString* problem) const;
    /// Form, notes and buttons follow the choice and the state.
    void refresh();
    void test();
    void apply();
    void say(const QString& text, bool good);

    QLabel* title_ = nullptr;
    QLabel* info_ = nullptr;
    QComboBox* mode_ = nullptr;
    QLabel* state_ = nullptr;
    QWidget* form_ = nullptr;
    QFormLayout* fields_ = nullptr;
    QLineEdit* address_ = nullptr;
    QLineEdit* user_ = nullptr;
    QLineEdit* password_ = nullptr;
    QLineEdit* direct_ = nullptr;
    QLabel* result_ = nullptr;
    QPushButton* test_btn_ = nullptr;
    QPushButton* apply_btn_ = nullptr;
    bool testing_ = false;
};

} // namespace fincept::screens
