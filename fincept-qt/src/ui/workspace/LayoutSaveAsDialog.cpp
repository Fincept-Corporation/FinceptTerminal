#include "ui/workspace/LayoutSaveAsDialog.h"

#include "core/layout/LayoutCatalog.h"
#include "core/layout/WorkspaceShell.h"
#include "ui/workspace/LayoutPrompts.h"

#include <QDialogButtonBox>
#include <QEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace fincept::ui {

LayoutSaveAsDialog::LayoutSaveAsDialog(QWidget* parent, const QString& initial_name, Purpose purpose)
    : QDialog(parent), purpose_(purpose) {
    setMinimumWidth(400);

    auto* vl = new QVBoxLayout(this);
    explain_label_ = new QLabel;
    explain_label_->setWordWrap(true);
    vl->addWidget(explain_label_);

    name_label_ = new QLabel;
    vl->addWidget(name_label_);

    name_edit_ = new QLineEdit;
    name_edit_->setText(initial_name);
    name_edit_->selectAll();
    name_label_->setBuddy(name_edit_);
    vl->addWidget(name_edit_);

    // Enter presses the default button, which is Save.
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    vl->addWidget(buttons);

    auto* save = buttons->button(QDialogButtonBox::Save);
    save->setEnabled(!name().isEmpty());
    connect(name_edit_, &QLineEdit::textChanged, save, [this, save]() { save->setEnabled(!name().isEmpty()); });
    connect(buttons, &QDialogButtonBox::accepted, this, &LayoutSaveAsDialog::on_accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    retranslateUi();
    name_edit_->setFocus();
}

void LayoutSaveAsDialog::on_accept() {
    const QString wanted = name();
    if (wanted.isEmpty())
        return;
    // Saving the open layout under its own name is an ordinary save.
    const LayoutId same = LayoutCatalog::instance().find_by_name(wanted);
    const bool is_open_layout = purpose_ == Purpose::SaveAs && same == layout::WorkspaceShell::current_id();
    if (!same.is_null() && !is_open_layout && !LayoutPrompts::confirm_replace(wanted, this))
        return; // the dialog stays, for another name
    accept();
}

QString LayoutSaveAsDialog::name() const {
    return name_edit_ ? name_edit_->text().trimmed() : QString();
}

void LayoutSaveAsDialog::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QDialog::changeEvent(event);
}

void LayoutSaveAsDialog::retranslateUi() {
    const bool is_new = purpose_ == Purpose::NewLayout;
    setWindowTitle(is_new ? tr("New Layout") : tr("Save Layout As"));
    explain_label_->setText(
        is_new ? tr("The new layout starts with the Dashboard alone in this window. The panels open now are "
                    "kept: you find them in File > Open Layout….")
               : tr("Saves every open window, its panels and what they show."));
    name_label_->setText(tr("Layout name:"));
}

} // namespace fincept::ui
