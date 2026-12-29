#include "screens/node_editor/properties/NodePropertiesPanel.h"

#include "screens/node_editor/NodeTexts.h"
#include "screens/node_editor/properties/ParameterWidgets.h"
#include "services/workflow/WorkflowExecutor.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/EmptyState.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>

namespace fincept::workflow {

NodePropertiesPanel::NodePropertiesPanel(QWidget* parent) : QWidget(parent) {
    setFixedWidth(280);
    setObjectName("nodePropertiesPanel");
    build_ui();
}

void NodePropertiesPanel::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    stack_ = new QStackedWidget;

    // ── Empty state (nothing selected) ─────────────────────────────
    // The screen selects the entry node after a load, so this shows only on an
    // empty canvas or after the user clicks away.
    empty_state_ = new ui::EmptyState(stack_);
    empty_state_->set_compact(true);
    empty_state_->set_alignment(Qt::AlignTop);
    apply_empty_texts();
    empty_page_ = empty_state_;

    // ── Editor page (populated dynamically) ────────────────────────
    editor_page_ = new QWidget(this);
    auto* editor_root = new QVBoxLayout(editor_page_);
    editor_root->setContentsMargins(0, 0, 0, 0);
    editor_root->setSpacing(0);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QString("QScrollArea { background: %1; border: none; }"
                                  "QScrollBar:vertical {"
                                  "  background: %1; width: 6px; margin: 0;"
                                  "}"
                                  "QScrollBar::handle:vertical {"
                                  "  background: %2; min-height: 20px;"
                                  "}"
                                  "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {"
                                  "  height: 0; background: none;"
                                  "}")
                              .arg(ui::colors::BG_SURFACE(), ui::colors::TEXT_DIM()));

    auto* scroll_content = new QWidget(editor_page_);
    editor_layout_ = new QVBoxLayout(scroll_content);
    editor_layout_->setContentsMargins(10, 8, 10, 8);
    editor_layout_->setSpacing(0);
    editor_layout_->addStretch();

    scroll->setWidget(scroll_content);
    editor_root->addWidget(scroll, 1);

    stack_->addWidget(empty_page_);
    stack_->addWidget(editor_page_);
    stack_->setCurrentWidget(empty_page_);

    root->addWidget(stack_, 1);
}

void NodePropertiesPanel::show_properties(const NodeDef* node, const NodeTypeDef* type_def) {
    if (!node || !type_def) {
        clear();
        return;
    }

    current_node_id_ = node->id;
    build_editor(*node, *type_def);
    stack_->setCurrentWidget(editor_page_);
}

void NodePropertiesPanel::clear() {
    current_node_id_.clear();
    stack_->setCurrentWidget(empty_page_);
}

void NodePropertiesPanel::build_editor(const NodeDef& node, const NodeTypeDef& type_def) {
    // Clear existing editor widgets (keep trailing stretch)
    while (editor_layout_->count() > 1) {
        auto* item = editor_layout_->takeAt(0);
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }

    int pos = 0;

    // ── Header ─────────────────────────────────────────────────────
    auto* header = new QWidget(this);
    header->setMinimumHeight(34);
    header->setStyleSheet(QString("background: %1;").arg(ui::colors::BG_RAISED()));
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(10, 0, 10, 0);

    props_title_ = new QLabel(tr("PROPERTIES"));
    props_title_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-2) + "px;"
                                        "font-weight: bold; letter-spacing: 0.5px;")
                                    .arg(ui::colors::AMBER()));
    hl->addWidget(props_title_);
    hl->addStretch();

    del_btn_ = new QPushButton(tr("DEL"));
    del_btn_->setMinimumSize(36, 22);
    del_btn_->setStyleSheet(QString("QPushButton {"
                                    "  background: %1; color: %2;"
                                    "  border: 1px solid %4;"
                                    "  font-size: " + fincept::ui::fonts::px(-4) + "px; font-weight: bold;"
                                    "}"
                                    "QPushButton:hover { background: %2; color: %3; }")
                                .arg(ui::colors::tint(ui::colors::DANGER(), 0.14), ui::colors::DANGER(),
                                     ui::colors::TEXT_ON_ACCENT(), ui::colors::alpha(ui::colors::DANGER, 0.3)));
    QString node_id = node.id;
    connect(del_btn_, &QPushButton::clicked, this, [this, node_id]() { emit delete_requested(node_id); });
    hl->addWidget(del_btn_);

    editor_layout_->insertWidget(pos++, header);

    // ── Separator ──────────────────────────────────────────────────
    auto* sep = new QFrame;
    sep->setFixedHeight(1);
    sep->setStyleSheet(QString("background: %1; border: none;").arg(ui::colors::BORDER_MED()));
    editor_layout_->insertWidget(pos++, sep);

    // ── Node name ──────────────────────────────────────────────────
    auto* name_section = new QWidget(this);
    auto* nsl = new QVBoxLayout(name_section);
    nsl->setContentsMargins(0, 8, 0, 8);
    nsl->setSpacing(4);

    name_label_ = new QLabel(tr("NAME"));
    name_label_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px; font-weight: bold;")
                                   .arg(ui::colors::TEXT_SECONDARY()));
    nsl->addWidget(name_label_);

    auto* name_edit = new QLineEdit(node.name);
    name_edit->setStyleSheet(
        QString("QLineEdit {"
                "  background: %1; color: %2; border: 1px solid %3;"
                "  font-size: " + fincept::ui::fonts::px(-2) + "px; padding: 4px 6px;"
                "}"
                "QLineEdit:focus { border: 1px solid %4; }")
            .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(), ui::colors::AMBER()));
    nsl->addWidget(name_edit);

    connect(name_edit, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (!current_node_id_.isEmpty())
            emit name_changed(current_node_id_, text);
    });

    editor_layout_->insertWidget(pos++, name_section);

    // ── Type info ──────────────────────────────────────────────────
    auto* type_label = new QLabel(QString("%1  |  %2").arg(node_category_text(type_def.category), type_def.type_id));
    type_label->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-4) + "px; padding: 0 0 6px 0;")
                                  .arg(ui::colors::TEXT_TERTIARY()));
    editor_layout_->insertWidget(pos++, type_label);

    // ── Separator ──────────────────────────────────────────────────
    auto* sep2 = new QFrame;
    sep2->setFixedHeight(1);
    sep2->setStyleSheet(QString("background: %1; border: none;").arg(ui::colors::BORDER_MED()));
    editor_layout_->insertWidget(pos++, sep2);

    // ── Parameters ─────────────────────────────────────────────────
    if (!type_def.parameters.isEmpty()) {
        param_header_ = new QLabel(tr("PARAMETERS"));
        param_header_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px;"
                                             "font-weight: bold; padding: 8px 0 4px 0; letter-spacing: 0.5px;")
                                         .arg(ui::colors::AMBER()));
        editor_layout_->insertWidget(pos++, param_header_);

        for (const auto& param : type_def.parameters) {
            QJsonValue current = node.parameters.value(param.key);
            if (current.isUndefined())
                current = param.default_value;

            auto* widget = ParameterWidgetFactory::create(param, current, [this](const QString& key, QJsonValue value) {
                if (!current_node_id_.isEmpty())
                    emit param_changed(current_node_id_, key, value);
            });
            editor_layout_->insertWidget(pos++, widget);
        }
    }

    // ── Settings section ───────────────────────────────────────────
    auto* sep3 = new QFrame;
    sep3->setFixedHeight(1);
    sep3->setStyleSheet(QString("background: %1; border: none;").arg(ui::colors::BORDER_MED()));
    editor_layout_->insertWidget(pos++, sep3);

    settings_header_ = new QLabel(tr("SETTINGS"));
    settings_header_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px;"
                                            "font-weight: bold; padding: 8px 0 4px 0; letter-spacing: 0.5px;")
                                        .arg(ui::colors::AMBER()));
    editor_layout_->insertWidget(pos++, settings_header_);

    // Disabled toggle
    disabled_check_ = new QCheckBox(tr("Disabled"));
    disabled_check_->setChecked(node.disabled);
    disabled_check_->setStyleSheet(
        QString("QCheckBox { color: %1; font-size: " + fincept::ui::fonts::px(-2) + "px; }"
                "QCheckBox::indicator { width: 14px; height: 14px; background: %2; border: 1px solid %3; }"
                "QCheckBox::indicator:checked { background: %4; }")
            .arg(ui::colors::TEXT_PRIMARY(), ui::colors::BG_HOVER(), ui::colors::BORDER_MED(), ui::colors::AMBER()));
    disabled_check_->setToolTip(tr("Skip this node during execution"));
    connect(disabled_check_, &QCheckBox::toggled, this, [this](bool on) {
        if (!current_node_id_.isEmpty())
            emit node_flag_changed(current_node_id_, QStringLiteral("disabled"), on);
    });
    editor_layout_->insertWidget(pos++, disabled_check_);

    // Continue on fail toggle
    cof_check_ = new QCheckBox(tr("Continue on Fail"));
    cof_check_->setChecked(node.continue_on_fail);
    cof_check_->setStyleSheet(disabled_check_->styleSheet());
    cof_check_->setToolTip(tr("Keep running the workflow if this node errors"));
    connect(cof_check_, &QCheckBox::toggled, this, [this](bool on) {
        if (!current_node_id_.isEmpty())
            emit node_flag_changed(current_node_id_, QStringLiteral("continue_on_fail"), on);
    });
    editor_layout_->insertWidget(pos++, cof_check_);

    // Retry on fail + max tries (the executor re-runs a failed node with a short back-off).
    // Never offered for nodes that can place orders or move money.
    const bool retryable = WorkflowExecutor::is_retryable_type(type_def.type_id);
    retry_check_ = new QCheckBox(tr("Retry on Fail"));
    retry_check_->setChecked(retryable && node.retry_on_fail);
    retry_check_->setEnabled(retryable);
    retry_check_->setStyleSheet(disabled_check_->styleSheet());
    retry_check_->setToolTip(retryable ? tr("Run this node again when it fails, up to Max Tries attempts in total")
                                       : tr("Not available for trading, agent, MCP tool and sub-workflow nodes: a "
                                            "failed attempt may already have acted"));
    editor_layout_->insertWidget(pos++, retry_check_);

    auto* tries_row = new QWidget(this);
    auto* trl = new QHBoxLayout(tries_row);
    trl->setContentsMargins(20, 2, 0, 4);
    trl->setSpacing(6);
    max_tries_label_ = new QLabel(tr("Max Tries"));
    max_tries_label_->setStyleSheet(
        QString("color: %1; font-size: " + fincept::ui::fonts::px(-2) + "px;").arg(ui::colors::TEXT_SECONDARY()));
    trl->addWidget(max_tries_label_);
    max_tries_spin_ = new QSpinBox;
    max_tries_spin_->setRange(2, 10);
    max_tries_spin_->setValue(qBound(2, node.max_tries, 10));
    max_tries_spin_->setEnabled(retry_check_->isChecked());
    max_tries_spin_->setToolTip(tr("Attempts in total, the first run included"));
    max_tries_spin_->setStyleSheet(
        QString("QSpinBox { background: %1; color: %2; border: 1px solid %3; font-size: " +
                fincept::ui::fonts::px(-2) + "px; padding: 2px 4px; }"
                "QSpinBox:disabled { color: %4; }")
            .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(),
                 ui::colors::TEXT_TERTIARY()));
    trl->addWidget(max_tries_spin_);
    trl->addStretch();
    editor_layout_->insertWidget(pos++, tries_row);

    connect(retry_check_, &QCheckBox::toggled, this, [this](bool on) {
        if (max_tries_spin_)
            max_tries_spin_->setEnabled(on);
        if (current_node_id_.isEmpty())
            return;
        emit node_flag_changed(current_node_id_, QStringLiteral("retry_on_fail"), on);
        // A node saved with max_tries 1 would never retry: arm it with the spin's value.
        if (on && max_tries_spin_)
            emit node_max_tries_changed(current_node_id_, max_tries_spin_->value());
    });
    connect(max_tries_spin_, &QSpinBox::valueChanged, this, [this](int value) {
        if (!current_node_id_.isEmpty())
            emit node_max_tries_changed(current_node_id_, value);
    });
}

void NodePropertiesPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void NodePropertiesPanel::apply_empty_texts() {
    if (!empty_state_)
        return;
    ui::EmptyState::Spec spec;
    spec.glyph = QStringLiteral("◇");
    spec.glyph_tone = ui::EmptyState::Tone::Neutral;
    spec.title = tr("No node selected");
    spec.message = tr("Click a node on the canvas to edit its name, parameters and run settings.");
    spec.details = ui::EmptyState::bullet_rows({tr("Drag a node in from the palette, or right-click the canvas"),
                                                tr("Delete removes the selection; Ctrl+Z undoes it")});
    spec.details_heading = tr("TIPS");
    empty_state_->apply(spec);
}

void NodePropertiesPanel::retranslateUi() {
    apply_empty_texts();
    // Dynamic editor labels (recreated on each node selection) — update the
    // live instances if a node is currently shown.
    if (props_title_)
        props_title_->setText(tr("PROPERTIES"));
    if (del_btn_)
        del_btn_->setText(tr("DEL"));
    if (name_label_)
        name_label_->setText(tr("NAME"));
    if (param_header_)
        param_header_->setText(tr("PARAMETERS"));
    if (settings_header_)
        settings_header_->setText(tr("SETTINGS"));
    if (disabled_check_)
        disabled_check_->setText(tr("Disabled"));
    if (cof_check_)
        cof_check_->setText(tr("Continue on Fail"));
    if (retry_check_)
        retry_check_->setText(tr("Retry on Fail"));
    if (max_tries_label_)
        max_tries_label_->setText(tr("Max Tries"));
}

} // namespace fincept::workflow
