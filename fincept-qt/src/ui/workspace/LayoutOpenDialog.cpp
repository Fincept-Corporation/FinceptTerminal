#include "ui/workspace/LayoutOpenDialog.h"

#include "core/layout/LayoutCatalog.h"
#include "core/layout/WorkspaceShell.h"
#include "core/profile/ProfilePaths.h"
#include "ui/workspace/LayoutPrompts.h"

#include <QDialogButtonBox>
#include <QFileInfo>
#include <QIcon>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPushButton>
#include <QSize>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace fincept::ui {

LayoutOpenDialog::LayoutOpenDialog(QWidget* parent, Purpose purpose) : QDialog(parent), purpose_(purpose) {
    setMinimumSize(560, 400);

    auto* vl = new QVBoxLayout(this);
    note_ = new QLabel;
    note_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    note_->setWordWrap(true);
    note_->hide();
    vl->addWidget(note_);
    list_ = new QListWidget;
    vl->addWidget(list_, 1);

    // The Open button carries the action of either purpose (see retranslateUi).
    buttons_ = new QDialogButtonBox(QDialogButtonBox::Open | QDialogButtonBox::Cancel, this);
    vl->addWidget(buttons_);

    connect(buttons_, &QDialogButtonBox::accepted, this, [this]() {
        if (auto* item = list_->currentItem()) {
            selected_id_ = LayoutId::from_string(item->data(Qt::UserRole).toString());
            accept();
        }
    });
    connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) { emit buttons_->accepted(); });

    retranslateUi();
    populate();
}

void LayoutOpenDialog::populate() {
    const auto r = LayoutCatalog::instance().list_layouts();
    QList<LayoutCatalog::Entry> entries = r.is_ok() ? r.value() : QList<LayoutCatalog::Entry>{};
    // What was kept automatically comes after what the user saved.
    std::stable_partition(entries.begin(), entries.end(),
                          [](const LayoutCatalog::Entry& e) { return e.kind != QLatin1String("auto"); });

    // Phase L5: thumbnail icons next to each name.
    list_->setIconSize(QSize(64, 36));
    const QString layouts_dir = ProfilePaths::layouts_dir();
    int current_row = 0;
    for (const auto& e : std::as_const(entries)) {
        auto* item = new QListWidgetItem(LayoutPrompts::row_text(e));
        item->setData(Qt::UserRole, e.id.to_string());
        if (!e.thumbnail_path.isEmpty()) {
            const QString abs = layouts_dir + "/" + e.thumbnail_path;
            if (QFileInfo::exists(abs))
                item->setIcon(QIcon(abs));
        }
        // To export, the open layout is the likely one; to open, another one is.
        if (purpose_ == Purpose::Export && e.id == layout::WorkspaceShell::current_id())
            current_row = list_->count();
        list_->addItem(item);
    }
    list_->setCurrentRow(current_row);

    if (r.is_err())
        note_->setText(tr("The saved layouts could not be read: %1").arg(QString::fromStdString(r.error())));
    else if (entries.isEmpty())
        note_->setText(tr("There are no saved layouts yet. File > Save Layout As… saves the open windows, their "
                          "panels and what they show."));
    note_->setVisible(entries.isEmpty());
    list_->setVisible(!entries.isEmpty());
    buttons_->button(QDialogButtonBox::Open)->setEnabled(!entries.isEmpty());
}

void LayoutOpenDialog::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QDialog::changeEvent(event);
}

void LayoutOpenDialog::retranslateUi() {
    const bool to_export = purpose_ == Purpose::Export;
    setWindowTitle(to_export ? tr("Export Layout") : tr("Open Layout"));
    list_->setAccessibleName(tr("Layouts"));
    // Qt translates the other buttons and "Open" itself.
    if (to_export)
        buttons_->button(QDialogButtonBox::Open)->setText(tr("Export…"));
}

} // namespace fincept::ui
