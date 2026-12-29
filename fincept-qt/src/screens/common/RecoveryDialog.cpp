// src/screens/common/RecoveryDialog.cpp
#include "screens/common/RecoveryDialog.h"

#include "core/agent/AgentRiskMarkers.h"
#include "ui/formatting/DateFormat.h"

#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace fincept::screens {

RecoveryDialog::RecoveryDialog(const RecoveryStore& store, QWidget* parent) : QDialog(parent), store_(store) {
    setWindowTitle(tr("Unsaved changes that were kept"));
    resize(640, 320);
    auto* root = new QVBoxLayout(this);

    auto* intro = new QLabel(tr("These documents were not saved before their panel or the terminal closed. "
                                "They stay here until you save or delete them."),
                             this);
    intro->setWordWrap(true);
    root->addWidget(intro);

    table_ = new QTableWidget(0, 3, this);
    table_->setAccessibleName(tr("Documents with unsaved changes"));
    table_->setHorizontalHeaderLabels({tr("Document"), tr("Folder"), tr("Last change")});
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    root->addWidget(table_, 1);

    auto* buttons = new QDialogButtonBox(this);
    open_btn_ = buttons->addButton(tr("Open"), QDialogButtonBox::AcceptRole);
    delete_btn_ = buttons->addButton(tr("Delete…"), QDialogButtonBox::DestructiveRole);
    delete_btn_->setProperty(core::agent::kAgentRiskProperty, "delete");
    buttons->addButton(QDialogButtonBox::Close);
    root->addWidget(buttons);

    connect(open_btn_, &QPushButton::clicked, this, &RecoveryDialog::open_selected);
    connect(delete_btn_, &QPushButton::clicked, this, &RecoveryDialog::delete_selected);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int, int) { open_selected(); });
    connect(table_, &QTableWidget::itemSelectionChanged, this, [this]() {
        open_btn_->setEnabled(selected() >= 0);
        delete_btn_->setEnabled(selected() >= 0);
    });
    refresh();
}

QVector<RecoveryStore::Copy> RecoveryDialog::available(const RecoveryStore& store) {
    QVector<RecoveryStore::Copy> out;
    for (const RecoveryStore::Copy& copy : store.copies())
        if (!store.is_held(copy.id))
            out.append(copy);
    return out;
}

void RecoveryDialog::refresh() {
    copies_ = available(store_);
    table_->clearSelection();
    table_->setRowCount(static_cast<int>(copies_.size()));
    for (int row = 0; row < copies_.size(); ++row) {
        const RecoveryStore::Copy& copy = copies_[row];
        const QString folder =
            copy.path.isEmpty() ? tr("never saved") : QDir::toNativeSeparators(QFileInfo(copy.path).absolutePath());
        const QString texts[] = {copy.title, folder,
                                 ui::formatting::date_time(copy.saved_at, ui::formatting::DateStyle::Medium)};
        for (int col = 0; col < 3; ++col) {
            auto* item = new QTableWidgetItem(texts[col]);
            item->setToolTip(texts[col]);
            table_->setItem(row, col, item);
        }
    }
    if (!copies_.isEmpty())
        table_->selectRow(0);
    open_btn_->setEnabled(selected() >= 0);
    delete_btn_->setEnabled(selected() >= 0);
}

int RecoveryDialog::selected() const {
    const auto ranges = table_->selectedRanges();
    const int row = ranges.isEmpty() ? -1 : ranges.first().topRow();
    return row < copies_.size() ? row : -1;
}

void RecoveryDialog::open_selected() {
    const int row = selected();
    if (row < 0)
        return;
    chosen_ = copies_[row].id;
    accept();
}

void RecoveryDialog::delete_selected() {
    const int row = selected();
    if (row < 0)
        return;
    const RecoveryStore::Copy copy = copies_[row];
    const QPointer<RecoveryDialog> self = this;
    const auto answer =
        QMessageBox::question(this, tr("Delete unsaved changes"),
                              tr("Delete the unsaved changes of \"%1\"? This cannot be undone.").arg(copy.title),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (!self || answer != QMessageBox::Yes)
        return;
    if (!store_.is_held(copy.id)) // a panel may have opened it while the question was up
        store_.remove(copy.id);
    refresh();
    if (copies_.isEmpty())
        reject();
}

} // namespace fincept::screens
