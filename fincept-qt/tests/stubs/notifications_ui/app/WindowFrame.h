#pragma once
// TEST STUB — shadows src/app/WindowFrame.h for tst_notifications_ui: a plain main window with
// the calls the notifier and WindowRegistry make.

#include <QMainWindow>

namespace fincept {

class WindowFrame : public QMainWindow {
    Q_OBJECT
  public:
    explicit WindowFrame(int id) : id_(id) {}
    int window_id() const { return id_; }
    void bring_to_front() {
        show();
        activateWindow();
    }

  private:
    int id_ = 0;
};

} // namespace fincept
