#include "screens/dashboard/widgets/AgentErrorsWidget.h"

#include "datahub/DataHub.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/theme/Theme.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonObject>
#include <QLabel>
#include <QSpinBox>

namespace fincept::screens::widgets {

AgentErrorsWidget::AgentErrorsWidget(const QJsonObject& cfg, QWidget* parent) : BaseWidget(tr("AGENT ERRORS"), parent) {
    auto* vl = content_layout();
    vl->setContentsMargins(8, 6, 8, 6);
    vl->setSpacing(4);

    table_ = new QTableWidget(0, 3, this);
    table_->setHorizontalHeaderLabels({tr("Time"), tr("Context"), tr("Message")});
    table_->verticalHeader()->setVisible(false);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionMode(QAbstractItemView::NoSelection);
    table_->setShowGrid(false);
    table_->horizontalHeader()->setStretchLastSection(true);
    // Fitted once after each fill (render), not re-measured on every cell set.
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
    vl->addWidget(table_, 1);

    set_configurable(true);
    // Push-only: errors arrive as agents publish them and there is nothing to
    // re-request, so the title-bar refresh button (wired to nothing) is hidden.
    set_refreshable(false);
    ui::formatting::on_format_changed(this, [this]() { render(); });
    apply_styles();
    AgentErrorsWidget::apply_config(cfg); // qualified: no dynamic dispatch inside a constructor
}

QJsonObject AgentErrorsWidget::config() const {
    QJsonObject o;
    o.insert("max_rows", max_rows_);
    return o;
}

void AgentErrorsWidget::apply_config(const QJsonObject& cfg) {
    max_rows_ = qBound(3, cfg.value("max_rows").toInt(10), 100);
    while (entries_.size() > max_rows_)
        entries_.removeLast();
    render();

    if (isVisible() && !hub_active_)
        hub_resubscribe();
}

void AgentErrorsWidget::hub_resubscribe() {
    auto& hub = datahub::DataHub::instance();
    hub.unsubscribe(this);
    hub.subscribe_pattern(this, QStringLiteral("agent:error:*"),
                          [this](const QString& topic, const QVariant& v) { on_error(topic, v); });
    hub_active_ = true;
}

void AgentErrorsWidget::hub_unsubscribe_all() {
    datahub::DataHub::instance().unsubscribe(this);
    hub_active_ = false;
}

void AgentErrorsWidget::showEvent(QShowEvent* e) {
    BaseWidget::showEvent(e);
    if (!hub_active_)
        hub_resubscribe();
}

void AgentErrorsWidget::hideEvent(QHideEvent* e) {
    BaseWidget::hideEvent(e);
    if (hub_active_)
        hub_unsubscribe_all();
}

void AgentErrorsWidget::on_error(const QString& /*topic*/, const QVariant& value) {
    const QJsonObject obj = value.toJsonObject();
    ErrorEntry e;
    e.when = QDateTime::currentDateTime();
    e.context = obj.value("context").toString();
    e.message = obj.value("message").toString();
    entries_.prepend(e);
    while (entries_.size() > max_rows_)
        entries_.removeLast();
    render();
}

void AgentErrorsWidget::render() {
    table_->setRowCount(entries_.size());
    for (int i = 0; i < entries_.size(); ++i) {
        const auto& e = entries_[i];
        auto* tm = new QTableWidgetItem(ui::formatting::when(e.when, true));
        auto* ctx = new QTableWidgetItem(e.context);
        auto* msg = new QTableWidgetItem(e.message);
        msg->setForeground(QColor(ui::colors::DANGER()));
        msg->setToolTip(e.message);
        table_->setItem(i, 0, tm);
        table_->setItem(i, 1, ctx);
        table_->setItem(i, 2, msg);
    }
    if (!entries_.isEmpty()) {
        table_->resizeColumnToContents(0);
        table_->resizeColumnToContents(1);
    }
    set_loading(false);
    // Already up: nothing to re-apply (render() also runs on theme changes).
    if (entries_.isEmpty()) {
        if (!is_empty_state_shown())
            show_no_errors_state();
    } else {
        hide_empty_state();
    }
}

void AgentErrorsWidget::show_no_errors_state() {
    // Push-only tile, nothing failed yet: a good state, said so, not a bare header.
    ui::EmptyState::Spec spec = ui::EmptyState::no_data_spec(
        tr("No agent errors this session"),
        tr("When an AI agent or automation fails, the time, the agent and the error appear here as it happens."));
    spec.glyph = QStringLiteral("✓"); // ✓
    spec.glyph_tone = ui::EmptyState::Tone::Success;
    show_empty_state(spec);
}

QDialog* AgentErrorsWidget::make_config_dialog(QWidget* parent) {
    auto* dlg = new QDialog(parent);
    dlg->setWindowTitle(tr("Configure — Agent Errors"));
    auto* form = new QFormLayout(dlg);

    auto* spin = new QSpinBox(dlg);
    spin->setRange(3, 100);
    spin->setValue(max_rows_);
    form->addRow(tr("Max rows"), spin);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dlg);
    form->addRow(buttons);

    connect(buttons, &QDialogButtonBox::accepted, dlg, [this, dlg, spin]() {
        QJsonObject cfg;
        cfg.insert("max_rows", spin->value());
        apply_config(cfg);
        emit config_changed(cfg);
        dlg->accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    return dlg;
}

void AgentErrorsWidget::on_theme_changed() {
    apply_styles();
    render(); // the message colour is baked into the table items
}

void AgentErrorsWidget::apply_styles() {
    set_css_cached(table_, 
        QString("QTableWidget{background:transparent;color:%1;gridline-color:%2;font-size:" + fincept::ui::fonts::px(-4) + "px;border:none;}"
                "QHeaderView::section{background:%3;color:%4;border:none;border-bottom:1px solid %2;"
                "padding:2px 4px;font-size:" + fincept::ui::fonts::px(-5) + "px;font-weight:bold;}"
                "QTableWidget::item{padding:2px 4px;}")
            .arg(ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::BG_RAISED(),
                 ui::colors::TEXT_SECONDARY()));
}

void AgentErrorsWidget::retranslateUi() {
    BaseWidget::retranslateUi();
    set_title(tr("AGENT ERRORS"));
    render(); // re-renders cached error rows in the new language
    if (entries_.isEmpty())
        show_no_errors_state(); // its text in the new language
}

} // namespace fincept::screens::widgets
