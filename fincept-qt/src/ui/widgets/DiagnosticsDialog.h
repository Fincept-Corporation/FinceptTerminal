#pragma once
// DiagnosticsDialog — saves what a support request needs into one ZIP file. The user sees every file and
// its content first and can leave any of them out. Nothing is sent anywhere.

#include "core/diagnostics/DiagnosticsBundle.h"

#include <QDialog>
#include <QVector>

class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

namespace fincept::ui {

/// How the last session crashed, for the user; empty when it did not, or could leave no note.
QString last_crash_text();
/// Says it in a notification, unless last_crash_text() has been on screen already. Once a window is there.
void tell_about_last_crash();

class DiagnosticsDialog : public QDialog {
    Q_OBJECT
  public:
    explicit DiagnosticsDialog(QWidget* parent = nullptr);

    /// Non-modal; brings an open one to the front.
    static void show_now(QWidget* parent);

  private:
    void add(const QVector<diagnostics::File>& files);
    void show_content();
    void update_buttons();
    void save();

    QVector<diagnostics::File> files_;
    QListWidget* list_ = nullptr;
    QPlainTextEdit* content_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* save_ = nullptr;
    QPushButton* show_ = nullptr;
    QString saved_;
};

} // namespace fincept::ui
