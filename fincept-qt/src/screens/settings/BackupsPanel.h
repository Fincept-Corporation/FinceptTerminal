#pragma once
// BackupsPanel.h — the copies of the terminal's data on this computer: the daily one, "back up now",
// restore, export. A block of Settings › Storage & Cache over storage/LocalBackups.

#include "storage/LocalBackups.h"

#include <QFrame>
#include <QVector>

class QCheckBox;
class QLabel;
class QPushButton;
class QTableWidget;

namespace fincept::screens {

class BackupsPanel : public QFrame {
    Q_OBJECT
  public:
    explicit BackupsPanel(QWidget* parent = nullptr);

  protected:
    void showEvent(QShowEvent* e) override;
    void changeEvent(QEvent* e) override;

  private:
    void apply_theme();
    void retranslateUi();
    void reload();
    void update_buttons();
    /// The selected copy, or null.
    const LocalBackup* selected() const;
    void on_done(bool ok, const QString& message, const QString& path);
    void restore();
    void export_selected();
    void delete_selected();
    void from_file();
    /// `tone`: "ok", "bad" or "plain".
    void say(const QString& text, const char* tone);

    QVector<LocalBackup> copies_;
    /// A file that was just brought in is restored next.
    bool restore_after_bring_in_ = false;

    QLabel* title_ = nullptr;
    QCheckBox* daily_ = nullptr;
    QLabel* info_ = nullptr;
    QLabel* status_ = nullptr;
    QWidget* scheduled_ = nullptr;
    QLabel* scheduled_text_ = nullptr;
    QPushButton* close_now_ = nullptr;
    QPushButton* call_off_ = nullptr;
    QTableWidget* table_ = nullptr;
    QPushButton* now_btn_ = nullptr;
    QPushButton* restore_btn_ = nullptr;
    QPushButton* export_btn_ = nullptr;
    QPushButton* delete_btn_ = nullptr;
    QPushButton* file_btn_ = nullptr;
    QPushButton* folder_btn_ = nullptr;
};

} // namespace fincept::screens
