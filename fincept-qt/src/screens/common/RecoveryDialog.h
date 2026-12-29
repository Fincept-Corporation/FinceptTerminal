// src/screens/common/RecoveryDialog.h
// The documents whose unsaved changes were kept (RecoveryStore) and that no panel works on:
// open one, or delete it after a question.
#pragma once

#include "screens/common/RecoveryStore.h"

#include <QDialog>
#include <QString>

class QPushButton;
class QTableWidget;

namespace fincept::screens {

class RecoveryDialog : public QDialog {
    Q_OBJECT
  public:
    RecoveryDialog(const RecoveryStore& store, QWidget* parent);

    /// The copy to open once the dialog was accepted.
    QString chosen() const { return chosen_; }

    /// Copies a panel could open now, newest first.
    static QVector<RecoveryStore::Copy> available(const RecoveryStore& store);

  private:
    void refresh();
    void open_selected();
    void delete_selected();
    int selected() const; // index into copies_, -1 = none

    const RecoveryStore store_;
    QVector<RecoveryStore::Copy> copies_;
    QString chosen_;
    QTableWidget* table_ = nullptr;
    QPushButton* open_btn_ = nullptr;
    QPushButton* delete_btn_ = nullptr;
};

} // namespace fincept::screens
