#pragma once
#include "ui/notifications/PopupQueue.h"

#include <QFrame>
#include <QString>

class QEnterEvent;
class QEvent;
class QMouseEvent;

namespace fincept::ui {

/// One pop-up message: a small window of its own that never takes the keyboard. Its owner,
/// DesktopNotifier, places it and decides how long it stays.
class NotifToast : public QFrame {
    Q_OBJECT
  public:
    NotifToast(const PopupMessage& message, const QString& time_text);

    static int card_width();

  signals:
    /// The pointer came over it (true) or left it.
    void hovered(bool over);
    void clicked();

  protected:
    void enterEvent(QEnterEvent* e) override;
    void leaveEvent(QEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
};

} // namespace fincept::ui
