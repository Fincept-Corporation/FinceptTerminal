#pragma once
// DataHealthChip — the bottom bar's word on the data: hidden while all is well, else the most important
// problem in a few words ("NO INTERNET CONNECTION SINCE 10:42"). A click shows all of them with what can
// be done. A view over HealthMonitor.

#include <QWidget>

class QPushButton;

namespace fincept::ui {

class DataHealthChip : public QWidget {
    Q_OBJECT
  public:
    explicit DataHealthChip(QWidget* parent = nullptr);

  protected:
    void changeEvent(QEvent* e) override;

  private:
    void refresh();
    void refresh_theme();
    void open_details();

    QPushButton* button_ = nullptr;
};

} // namespace fincept::ui
