#pragma once
#include <QPointer>
#include <QPushButton>

namespace fincept::ui {

class NotifPanel;

/// "ALERTS" in the status bar of every window, with the number of unread notifications. A
/// click opens the list (NotifPanel), another one closes it.
class NotifBell : public QPushButton {
    Q_OBJECT
  public:
    explicit NotifBell(QWidget* parent = nullptr);

  protected:
    void changeEvent(QEvent* event) override;

  private:
    void toggle_panel();
    void update_label();
    void refresh_theme();

    QPointer<NotifPanel> panel_; ///< built at the first click
};

} // namespace fincept::ui
