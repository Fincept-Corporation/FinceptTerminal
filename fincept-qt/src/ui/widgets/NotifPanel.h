#pragma once
#include <QFrame>
#include <QPointer>

class QLabel;
class QPushButton;
class QScrollArea;

namespace fincept::ui {

/// The list of notifications that NotifBell opens: what happened, when, and what became of
/// it on each channel it was sent to. It follows NotificationService while it is open.
class NotifPanel : public QFrame {
    Q_OBJECT
  public:
    explicit NotifPanel(QWidget* parent = nullptr);

    /// Show the current list above `bell`, whole on the bell's screen.
    void open_at(QWidget* bell);

  protected:
    void mousePressEvent(QMouseEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    void rebuild();
    /// rebuild() once, after everything that is happening now has happened.
    void rebuild_soon();
    void ask_to_clear();
    void refresh_theme();
    void retranslateUi();

    QPointer<QWidget> bell_;
    QLabel* title_lbl_ = nullptr;
    QPushButton* mark_all_btn_ = nullptr;
    QPushButton* clear_btn_ = nullptr;
    QScrollArea* scroll_ = nullptr;
    bool show_all_ = false;
    bool rebuild_queued_ = false;
};

} // namespace fincept::ui
