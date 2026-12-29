#pragma once
// LayoutOpenDialog — modal picker over LayoutCatalog::list_layouts().
// Replaces the legacy WorkspaceOpenDialog; reads from the new Phase 6
// per-profile layouts catalogue instead of the legacy .fwsp directory.

#include "core/identity/Uuid.h"

#include <QDialog>
#include <QEvent>

class QDialogButtonBox;
class QLabel;
class QListWidget;

namespace fincept::ui {

class LayoutOpenDialog : public QDialog {
    Q_OBJECT
  public:
    enum class Purpose { Open, Export };

    explicit LayoutOpenDialog(QWidget* parent = nullptr, Purpose purpose = Purpose::Open);

    /// Selected layout id. Null until exec() returns Accepted.
    LayoutId selected_id() const { return selected_id_; }

  protected:
    void changeEvent(QEvent* event) override;

  private:
    void populate();

    /// Re-apply tr() lookups to every widget whose text we keep a handle to.
    /// Called from changeEvent() on QEvent::LanguageChange.
    void retranslateUi();

    const Purpose purpose_;
    QListWidget* list_ = nullptr;
    QLabel* note_ = nullptr; ///< why the list is empty
    QDialogButtonBox* buttons_ = nullptr;
    LayoutId selected_id_;
};

} // namespace fincept::ui
