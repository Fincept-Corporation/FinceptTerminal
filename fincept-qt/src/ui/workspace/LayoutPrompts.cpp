#include "ui/workspace/LayoutPrompts.h"

#include "core/actions/ActionDef.h"
#include "core/agent/AgentRiskMarkers.h"
#include "core/layout/WorkspaceShell.h"
#include "ui/formatting/DateFormat.h"
#include "ui/workspace/LayoutOpenDialog.h"
#include "ui/workspace/LayoutSaveAsDialog.h"

#include <QDir>
#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>

namespace fincept::ui {

namespace {

/// `name` as a file may be called: a layout can be named "Day / Night".
QString layout_file_name(QString name) {
    static const QRegularExpression kNotInFileNames(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]+"));
    name = name.replace(kNotInFileNames, QStringLiteral("_")).trimmed();
    return (name.isEmpty() ? QStringLiteral("layout") : name) + QStringLiteral(".flayout");
}

} // namespace

LayoutPrompts::Answer LayoutPrompts::ask(const QString& action_id, QWidget* parent, CommandContext& ctx) {
    const auto answer = [&ctx](const char* arg, const QVariant& value) {
        ctx.args.insert(QString::fromLatin1(arg), value);
        return Answer::Given;
    };

    if (ctx.args.contains(QStringLiteral("name")) || ctx.args.contains(QStringLiteral("path")))
        return Answer::NotNeeded; // typed along with the command

    const bool save = action_id == QLatin1String("layout.save");
    if (save && !layout::WorkspaceShell::current_id().is_null())
        return Answer::NotNeeded; // the open layout is saved
    if (save || action_id == QLatin1String("layout.save_as")) {
        LayoutSaveAsDialog dlg(parent, layout::WorkspaceShell::current_name());
        if (dlg.exec() != QDialog::Accepted)
            return Answer::Cancelled;
        answer("name", dlg.name());
        return answer("replace", true); // the dialog has asked
    }
    if (action_id == QLatin1String("layout.new")) {
        LayoutSaveAsDialog dlg(parent, {}, LayoutSaveAsDialog::Purpose::NewLayout);
        if (dlg.exec() != QDialog::Accepted)
            return Answer::Cancelled;
        answer("name", dlg.name());
        return answer("replace", true);
    }
    if (action_id == QLatin1String("layout.switch")) {
        LayoutOpenDialog dlg(parent);
        if (dlg.exec() != QDialog::Accepted || dlg.selected_id().is_null())
            return Answer::Cancelled;
        return answer("name", dlg.selected_id().to_string());
    }
    if (action_id == QLatin1String("layout.export")) {
        LayoutOpenDialog pick(parent, LayoutOpenDialog::Purpose::Export);
        if (pick.exec() != QDialog::Accepted || pick.selected_id().is_null())
            return Answer::Cancelled;
        const auto entry = LayoutCatalog::instance().find(pick.selected_id());
        QFileDialog file(parent, tr("Export Layout"), QDir::homePath(),
                         tr("Fincept layout (*.flayout);;JSON (*.json);;All files (*)"));
        file.setAcceptMode(QFileDialog::AcceptSave);
        file.setDefaultSuffix(QStringLiteral("flayout"));
        file.selectFile(layout_file_name(entry ? entry->name : QString()));
        if (file.exec() != QDialog::Accepted || file.selectedFiles().isEmpty())
            return Answer::Cancelled;
        answer("name", pick.selected_id().to_string());
        return answer("path", file.selectedFiles().constFirst());
    }
    if (action_id == QLatin1String("layout.import")) {
        const QString path =
            QFileDialog::getOpenFileName(parent, tr("Import Layout"), QDir::homePath(),
                                         tr("Fincept layouts (*.flayout *.json *.fwsp);;All files (*)"));
        if (path.isEmpty())
            return Answer::Cancelled;
        return answer("path", path);
    }
    return Answer::NotNeeded;
}

bool LayoutPrompts::confirm_replace(const QString& name, QWidget* parent) {
    QMessageBox box(QMessageBox::Question, tr("Replace the saved layout?"),
                    tr("There is a saved layout named \"%1\" already. What it holds will be replaced.").arg(name),
                    QMessageBox::NoButton, parent);
    box.setTextFormat(Qt::PlainText); // the name is the user's text
    auto* replace = box.addButton(tr("Replace"), QMessageBox::AcceptRole);
    replace->setProperty(core::agent::kAgentRiskProperty, "destructive"); // the layout under that name is gone
    box.setDefaultButton(box.addButton(QMessageBox::Cancel));
    box.exec();
    return box.clickedButton() == replace;
}

QString LayoutPrompts::row_text(const LayoutCatalog::Entry& entry) {
    const QString kind = entry.kind == QLatin1String("builtin")          ? tr("Template")
                         : entry.kind == QLatin1String("auto")           ? tr("Kept automatically")
                         : entry.kind == QLatin1String("crash_recovery") ? tr("Recovered session")
                                                                         : tr("Saved layout");
    const bool is_open = entry.id == layout::WorkspaceShell::current_id();
    return QStringLiteral("%1\n%2 · %3")
        .arg(is_open ? tr("%1 (open now)").arg(entry.name) : entry.name, kind,
             formatting::date_time(qint64(entry.updated_at_unix)));
}

} // namespace fincept::ui
