// PythonEnvSection.cpp — Python venv package manager panel.
#include "screens/settings/PythonEnvSection.h"

#include "core/logging/Logger.h"
#include "core/privacy/LogRedact.h"
#include "python/PythonSetupManager.h"
#include "ui/formatting/DateFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/EmptyState.h"
#include "ui/widgets/HealthFix.h"
#include "ui/widgets/LoadingSkeleton.h"

#include <QCheckBox>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QShowEvent>
#include <QStackedWidget>
#include <QStyle>
#include <QVBoxLayout>

namespace fincept::screens {

// ── Style helpers (live — read active theme tokens) ───────────────────────────

static QString section_title_ss() {
    return QString("color:%1;font-weight:bold;letter-spacing:0.5px;background:transparent;").arg(ui::colors::AMBER());
}
static QString label_ss() {
    return QString("color:%1;background:transparent;").arg(ui::colors::TEXT_SECONDARY());
}
static QString input_ss() {
    return QString("QLineEdit{background:%1;color:%2;border:1px solid %3;padding:5px 8px;}"
                   "QLineEdit:focus{border:1px solid %4;}")
        .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(), ui::colors::AMBER());
}
static QString combo_ss() {
    return QString("QComboBox{background:%1;color:%2;border:1px solid %3;padding:5px 8px;min-width:120px;}"
                   "QComboBox:focus{border:1px solid %4;}"
                   "QComboBox::drop-down{border:none;width:20px;}"
                   "QComboBox QAbstractItemView{background:%1;color:%2;"
                   "selection-background-color:%5;border:1px solid %3;}")
        .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(), ui::colors::AMBER(),
             ui::colors::BG_HOVER());
}
static QString btn_primary_ss() {
    return QString("QPushButton{background:%1;color:%2;border:none;font-weight:700;"
                   "padding:0 14px;height:30px;}"
                   "QPushButton:hover{background:%3;}"
                   "QPushButton:disabled{background:%4;color:%5;}")
        .arg(ui::colors::AMBER(), ui::colors::TEXT_ON_ACCENT(), ui::colors::AMBER_DIM(), ui::colors::BG_RAISED(),
             ui::colors::TEXT_TERTIARY());
}
static QString btn_secondary_ss() {
    return QString("QPushButton{background:%1;color:%2;border:1px solid %3;"
                   "padding:0 12px;height:30px;}"
                   "QPushButton:hover{background:%4;}"
                   "QPushButton:disabled{color:%5;border-color:%6;}")
        .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_BRIGHT(), ui::colors::BG_HOVER(),
             ui::colors::TEXT_TERTIARY(), ui::colors::BORDER_DIM());
}
static QString table_ss() {
    return QString("QTableWidget{background:%1;color:%2;border:1px solid %3;"
                   "gridline-color:%3;outline:none;}"
                   "QTableWidget::item{padding:4px 6px;border:none;}"
                   "QTableWidget::item:selected{background:%4;color:%2;}"
                   "QHeaderView::section{background:%5;color:%6;border:none;"
                   "border-bottom:1px solid %3;padding:4px 6px;font-weight:600;}"
                   "QScrollBar:vertical{width:6px;background:transparent;}"
                   "QScrollBar::handle:vertical{background:%3;border-radius:3px;}"
                   "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"
                   "QScrollBar:horizontal{height:6px;background:transparent;}"
                   "QScrollBar::handle:horizontal{background:%3;border-radius:3px;}"
                   "QScrollBar::add-line:horizontal,QScrollBar::sub-line:horizontal{width:0;}")
        .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::BG_HOVER(),
             ui::colors::BG_RAISED(), ui::colors::TEXT_SECONDARY());
}
static QString progress_ss() {
    return QString("QProgressBar{background:%1;border:1px solid %2;border-radius:3px;}"
                   "QProgressBar::chunk{background:%3;border-radius:3px;}")
        .arg(ui::colors::BG_RAISED(), ui::colors::BORDER_DIM(), ui::colors::AMBER());
}

/// The reason uv gives: it stands after its progress lines, under "error:" or a "×".
static QString uv_reason(const QByteArray& output) {
    const QStringList lines = QString::fromUtf8(output).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString line = lines[i].trimmed();
        if (line.startsWith(QLatin1String("error:")) || line.startsWith(QChar(0x00D7)))
            return lines.mid(i).join(QLatin1Char('\n')).trimmed();
    }
    return lines.isEmpty() ? QString() : lines.last().trimmed();
}

/// The library card's one stylesheet goes by object name.
static void set_card_role(QWidget* w, const QString& name) {
    if (w->objectName() == name)
        return;
    w->setObjectName(name);
    w->style()->unpolish(w);
    w->style()->polish(w);
}

// ── Constructor ───────────────────────────────────────────────────────────────

PythonEnvSection::PythonEnvSection(QWidget* parent) : QWidget(parent) {
    list_proc_ = new QProcess(this);
    action_proc_ = new QProcess(this);

#ifdef _WIN32
    auto hide_window = [](QProcess::CreateProcessArguments* cpa) {
        cpa->flags |= 0x08000000; // CREATE_NO_WINDOW
    };
    list_proc_->setCreateProcessArgumentsModifier(hide_window);
    action_proc_->setCreateProcessArgumentsModifier(hide_window);
#endif

    build_ui();
    refresh_theme();
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this,
            [this](const ui::ThemeTokens&) { refresh_theme(); });
}

PythonEnvSection::~PythonEnvSection() {
    // A process that still runs is ended by its own destructor and reports that: to a page
    // whose members are gone already.
    list_proc_->disconnect(this);
    action_proc_->disconnect(this);
}

// ── build_ui ──────────────────────────────────────────────────────────────────

void PythonEnvSection::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(24, 24, 24, 16);
    root->setSpacing(0);

    // Title
    title_lbl_ = new QLabel(tr("PYTHON ENVIRONMENTS"));
    title_lbl_->setStyleSheet(section_title_ss());
    root->addWidget(title_lbl_);
    root->addSpacing(4);

    info_lbl_ = new QLabel(tr("Inspect and manage packages installed in both Python environments. "
                              "Trading (venv-numpy1) contains NumPy 1.x-dependent libraries. "
                              "Analytics (venv-numpy2) contains NumPy 2.x / ML / AI libraries."));
    info_lbl_->setWordWrap(true);
    info_lbl_->setStyleSheet(label_ss());
    root->addWidget(info_lbl_);
    root->addSpacing(10);

    // ── PYTHON LIBRARIES: essentials vs. the optional full set ───────────────
    root->addWidget(build_library_card());
    root->addSpacing(10);

    // ── Warning banner ────────────────────────────────────────────────────────
    auto* warn_frame = new QFrame(this);
    warn_frame->setFrameShape(QFrame::NoFrame);
    warn_frame->setStyleSheet(QString("QFrame{background:%1;border:1px solid %2;padding:2px;}")
                                  .arg(ui::colors::BG_RAISED(), ui::colors::WARNING()));
    auto* warn_layout = new QHBoxLayout(warn_frame);
    warn_layout->setContentsMargins(10, 7, 10, 7);
    warn_layout->setSpacing(8);

    auto* warn_icon = new QLabel("⚠", this);
    warn_icon->setStyleSheet(
        QString("color:%1;font-size:" + fincept::ui::fonts::px(0) + "px;background:transparent;font-weight:bold;").arg(ui::colors::WARNING()));
    warn_layout->addWidget(warn_icon);

    warn_text_ = new QLabel(
        tr("<b>Upgrading packages may break the terminal.</b> "
           "Only proceed if you know what you are doing. "
           "Incompatible version changes can cause analytics scripts to crash or produce incorrect results."),
        this);
    warn_text_->setWordWrap(true);
    warn_text_->setStyleSheet(QString("color:%1;background:transparent;font-size:" + fincept::ui::fonts::px(-3) + "px;").arg(ui::colors::WARNING()));
    warn_layout->addWidget(warn_text_, 1);

    root->addWidget(warn_frame);
    root->addSpacing(14);

    // ── Toolbar row ───────────────────────────────────────────────────────────
    auto* toolbar = new QWidget(this);
    auto* thl = new QHBoxLayout(toolbar);
    thl->setContentsMargins(0, 0, 0, 0);
    thl->setSpacing(8);

    search_input_ = new QLineEdit(this);
    search_input_->setPlaceholderText(tr("Filter packages..."));
    search_input_->setFixedWidth(200);
    search_input_->setStyleSheet(input_ss());
    thl->addWidget(search_input_);

    venv_filter_ = new QComboBox(this);
    venv_filter_->addItems({tr("All"), tr("Trading"), tr("Analytics")});
    venv_filter_->setStyleSheet(combo_ss());
    thl->addWidget(venv_filter_);

    thl->addStretch();

    refresh_btn_ = new QPushButton(tr("Refresh"), this);
    refresh_btn_->setStyleSheet(btn_secondary_ss());
    refresh_btn_->setCursor(Qt::PointingHandCursor);
    thl->addWidget(refresh_btn_);

    install_missing_btn_ = new QPushButton(tr("Install Missing"), this);
    install_missing_btn_->setProperty("fincept_agent_risk", "code"); // agents: installs Python packages on this computer
    install_missing_btn_->setStyleSheet(btn_secondary_ss());
    install_missing_btn_->setCursor(Qt::PointingHandCursor);
    thl->addWidget(install_missing_btn_);

    upgrade_all_btn_ = new QPushButton(tr("Upgrade All"), this);
    upgrade_all_btn_->setProperty("fincept_agent_risk", "code"); // agents: upgrades Python packages on this computer
    upgrade_all_btn_->setStyleSheet(btn_secondary_ss());
    upgrade_all_btn_->setCursor(Qt::PointingHandCursor);
    thl->addWidget(upgrade_all_btn_);

    root->addWidget(toolbar);
    root->addSpacing(10);

    // ── Package table ─────────────────────────────────────────────────────────
    // The table shares its slot with a skeleton (the listing runs on every
    // first show) and a designed state (Python not set up / no package list).
    pkg_stack_ = new QStackedWidget(this);
    pkg_table_ = new QTableWidget(0, 7, pkg_stack_);
    pkg_table_->setHorizontalHeaderLabels(
        {"", tr("Package"), tr("Venv"), tr("Required"), tr("Installed"), tr("Status"), tr("Action")});
    // Per-row cell-widget styling lives here, keyed by objectName, instead of
    // two setStyleSheet() calls per row in merge_and_populate_table(). With
    // ~300 requirement entries that was ~600 CSS reparses on every refresh.
    pkg_table_->setStyleSheet(
        table_ss() +
        QString("QCheckBox#pkgChk{background:transparent;}"
                "QCheckBox#pkgChk::indicator{width:13px;height:13px;}"
                "QCheckBox#pkgChk::indicator:unchecked{border:1px solid %1;background:%2;}"
                "QCheckBox#pkgChk::indicator:checked{border:1px solid %3;background:%3;}"
                "QPushButton#pkgInstall{background:%3;color:%4;border:none;font-size:" + fincept::ui::fonts::px(-4) + "px;font-weight:700;}"
                "QPushButton#pkgInstall:hover{background:%5;}"
                "QPushButton#pkgUpgrade{background:transparent;color:%6;border:1px solid %7;font-size:" + fincept::ui::fonts::px(-4) + "px;}"
                "QPushButton#pkgUpgrade:hover{background:%2;}")
            .arg(ui::colors::BORDER_BRIGHT(), ui::colors::BG_RAISED(), ui::colors::AMBER(), ui::colors::TEXT_ON_ACCENT(),
                 ui::colors::AMBER_DIM(), ui::colors::TEXT_SECONDARY(), ui::colors::BORDER_DIM()));
    pkg_table_->setSelectionMode(QAbstractItemView::NoSelection);
    pkg_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    pkg_table_->setAlternatingRowColors(false);
    pkg_table_->verticalHeader()->setVisible(false);
    pkg_table_->horizontalHeader()->setStretchLastSection(false);
    pkg_table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    pkg_table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    pkg_table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    pkg_table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    pkg_table_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    pkg_table_->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Fixed);
    pkg_table_->horizontalHeader()->setSectionResizeMode(6, QHeaderView::Fixed);
    // Fixed column widths are set in refresh_theme() — they follow the font size.
    pkg_table_->setShowGrid(true);
    pkg_stack_->addWidget(pkg_table_);
    pkg_skeleton_ = new ui::LoadingSkeleton(ui::LoadingSkeleton::Shape::Table, pkg_stack_);
    pkg_skeleton_->set_row_count(10);
    pkg_skeleton_->set_message(tr("LISTING THE INSTALLED PACKAGES…"));
    pkg_stack_->addWidget(pkg_skeleton_);
    pkg_state_ = new ui::EmptyState(pkg_stack_);
    pkg_state_->set_compact(true);
    connect(pkg_state_, &ui::EmptyState::primary_clicked, this, [this]() {
        // Not set up → the library card's SET UP PYTHON; otherwise list again.
        if (lib_setup_btn_ && lib_setup_btn_->isVisible() &&
            !QFileInfo::exists(python::PythonSetupManager::instance().uv_path()))
            lib_setup_btn_->click();
        else
            load_packages();
    });
    pkg_stack_->addWidget(pkg_state_);
    root->addWidget(pkg_stack_, 1);
    root->addSpacing(8);

    // ── Bottom bar: batch button + status ─────────────────────────────────────
    auto* bottom = new QWidget(this);
    auto* bhl = new QHBoxLayout(bottom);
    bhl->setContentsMargins(0, 0, 0, 0);
    bhl->setSpacing(10);

    batch_action_btn_ = new QPushButton(tr("Install / Upgrade Selected"), this);
    batch_action_btn_->setProperty("fincept_agent_risk", "code"); // agents: installs / upgrades Python packages on this computer
    batch_action_btn_->setStyleSheet(btn_primary_ss());
    batch_action_btn_->setCursor(Qt::PointingHandCursor);
    bhl->addWidget(batch_action_btn_);

    status_lbl_ = new QLabel(this);
    status_lbl_->setStyleSheet(label_ss());
    status_lbl_->setTextFormat(Qt::PlainText); // quotes error messages
    status_lbl_->setWordWrap(true);
    status_lbl_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    bhl->addWidget(status_lbl_, 1);

    root->addWidget(bottom);
    root->addSpacing(8);

    // ── Progress bar + log line ───────────────────────────────────────────────
    install_bar_ = new QProgressBar(this);
    install_bar_->setRange(0, 100);
    install_bar_->setValue(0);
    install_bar_->setTextVisible(false);
    install_bar_->setFixedHeight(6);
    install_bar_->setStyleSheet(progress_ss());
    install_bar_->setVisible(false);
    root->addWidget(install_bar_);

    install_log_ = new QLabel(this);
    install_log_->setStyleSheet(
        QString("color:%1;background:transparent;font-size:" + fincept::ui::fonts::px(-4) + "px;").arg(ui::colors::TEXT_TERTIARY()));
    install_log_->setVisible(false);
    root->addWidget(install_log_);

    // ── Signal connections ────────────────────────────────────────────────────
    // The banner above warns that upgrades can break the terminal, but the bulk
    // actions used to run on a single click with no confirmation.
    auto confirm_upgrade = [this](int package_count) {
        // The terminal records which versions it installed with the full set only.
        const QString way_back = python::PythonSetupManager::instance().is_full_requested()
                                     ? tr("The way back is REINSTALL ALL above: it installs every library anew, in the "
                                          "versions recorded at the terminal's last own installation or update.")
                                     : tr("This page cannot take an upgrade back.");
        return QMessageBox::warning(this, tr("Upgrade Packages"),
                                    tr("Upgrade %1 package(s) to the newest versions their requirement specs "
                                       "allow?\n\nIncompatible versions can make analytics scripts crash or "
                                       "return wrong results. %2")
                                        .arg(QString::number(package_count), way_back),
                                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes;
    };

    connect(refresh_btn_, &QPushButton::clicked, this, &PythonEnvSection::load_packages);

    connect(search_input_, &QLineEdit::textChanged, this, &PythonEnvSection::apply_filter);
    connect(venv_filter_, qOverload<int>(&QComboBox::currentIndexChanged), this, &PythonEnvSection::apply_filter);

    connect(install_missing_btn_, &QPushButton::clicked, this, [this]() {
        ActionBatch b1, b2;
        b1.venv = "venv-numpy1";
        b1.upgrade = false;
        b2.venv = "venv-numpy2";
        b2.upgrade = false;
        for (const auto& row : std::as_const(all_packages_)) {
            if (row.missing) {
                if (row.venv == "venv-numpy1")
                    b1.packages << row.required_spec;
                else
                    b2.packages << row.required_spec;
            }
        }
        QList<ActionBatch> q;
        if (!b1.packages.isEmpty())
            q << b1;
        if (!b2.packages.isEmpty())
            q << b2;
        if (!q.isEmpty())
            start_action(q);
    });

    connect(upgrade_all_btn_, &QPushButton::clicked, this, [this, confirm_upgrade]() {
        ActionBatch b1, b2;
        b1.venv = "venv-numpy1";
        b1.upgrade = true;
        b2.venv = "venv-numpy2";
        b2.upgrade = true;
        for (const auto& row : std::as_const(all_packages_)) {
            if (!row.missing) {
                if (row.venv == "venv-numpy1")
                    b1.packages << row.required_spec;
                else
                    b2.packages << row.required_spec;
            }
        }
        QList<ActionBatch> q;
        if (!b1.packages.isEmpty())
            q << b1;
        if (!b2.packages.isEmpty())
            q << b2;
        if (!q.isEmpty() && confirm_upgrade(static_cast<int>(b1.packages.size() + b2.packages.size())))
            start_action(q);
    });

    connect(batch_action_btn_, &QPushButton::clicked, this, [this, confirm_upgrade]() {
        auto batches = build_batches_for_selected();
        if (batches.isEmpty())
            return;
        // Only upgrades need the warning; installing missing packages is the
        // normal repair path.
        int upgrade_count = 0;
        for (const auto& b : std::as_const(batches)) {
            if (b.upgrade)
                upgrade_count += static_cast<int>(b.packages.size());
        }
        if (upgrade_count > 0 && !confirm_upgrade(upgrade_count))
            return;
        start_action(batches);
    });
}

// ── PYTHON LIBRARIES card ─────────────────────────────────────────────────────

QWidget* PythonEnvSection::build_library_card() {
    auto* card = new QFrame(this);
    card->setObjectName(QStringLiteral("pyLibCard"));
    // One stylesheet for the whole card, objectName selectors (P7).
    card->setStyleSheet(
        QString("QFrame#pyLibCard{background:%1;border:1px solid %2;}"
                "QLabel#pyLibTitle{color:%3;font-weight:700;letter-spacing:0.5px;background:transparent;border:none;}"
                "QLabel#pyLibKey{color:%11;font-weight:700;letter-spacing:0.5px;background:transparent;border:none;}"
                "QLabel#pyLibVal{color:%5;background:transparent;border:none;}"
                "QLabel#pyLibBad{color:%13;background:transparent;border:none;}"
                "QLabel#pyLibHint{color:%4;font-size:" +
                fincept::ui::fonts::px(-3) +
                "px;background:transparent;border:none;}"
                "QProgressBar#pyLibBar{background:%6;border:1px solid %2;}"
                "QProgressBar#pyLibBar::chunk{background:%3;}"
                "QPushButton#pyLibPrimary{background:%3;color:%12;border:none;font-weight:700;padding:0 14px;"
                "height:30px;}"
                "QPushButton#pyLibPrimary:hover{background:%7;}"
                "QPushButton#pyLibPrimary:disabled{background:%10;color:%4;border:1px solid %2;}"
                "QPushButton#pyLibSecondary{background:%10;color:%5;border:1px solid %8;padding:0 12px;height:30px;}"
                "QPushButton#pyLibSecondary:hover{background:%9;}"
                "QPushButton#pyLibSecondary:disabled{color:%4;border-color:%2;}")
            .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::AMBER(), ui::colors::TEXT_TERTIARY(),
                 ui::colors::TEXT_PRIMARY(), ui::colors::BG_BASE(), ui::colors::AMBER_DIM(),
                 ui::colors::BORDER_BRIGHT(), ui::colors::BG_HOVER())
            .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_SECONDARY(), ui::colors::TEXT_ON_ACCENT(),
                 ui::colors::NEGATIVE()));

    auto* v = new QVBoxLayout(card);
    v->setContentsMargins(12, 10, 12, 10);
    v->setSpacing(6);

    lib_title_lbl_ = new QLabel(card);
    lib_title_lbl_->setObjectName(QStringLiteral("pyLibTitle"));
    v->addWidget(lib_title_lbl_);

    auto* grid = new QGridLayout;
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(4);
    const auto make = [card](const char* object_name) {
        auto* l = new QLabel(card);
        l->setObjectName(QString::fromLatin1(object_name));
        return l;
    };
    lib_core_key_ = make("pyLibKey");
    lib_core_val_ = make("pyLibVal");
    lib_full_key_ = make("pyLibKey");
    lib_full_val_ = make("pyLibVal");
    lib_state_key_ = make("pyLibKey");
    lib_state_val_ = make("pyLibVal");
    lib_core_val_->setWordWrap(true);
    lib_full_val_->setWordWrap(true);
    lib_state_val_->setWordWrap(true);
    lib_state_val_->setTextFormat(Qt::PlainText); // quotes error messages
    grid->addWidget(lib_core_key_, 0, 0, Qt::AlignTop);
    grid->addWidget(lib_core_val_, 0, 1);
    grid->addWidget(lib_full_key_, 1, 0, Qt::AlignTop);
    grid->addWidget(lib_full_val_, 1, 1);
    grid->addWidget(lib_state_key_, 2, 0, Qt::AlignTop);
    grid->addWidget(lib_state_val_, 2, 1);
    grid->setColumnStretch(1, 1);
    v->addLayout(grid);

    lib_bar_ = new QProgressBar(card);
    lib_bar_->setObjectName(QStringLiteral("pyLibBar"));
    lib_bar_->setRange(0, 100);
    lib_bar_->setTextVisible(false);
    lib_bar_->setFixedHeight(4);
    lib_bar_->setVisible(false);
    v->addWidget(lib_bar_);

    auto* actions = new QHBoxLayout;
    actions->setContentsMargins(0, 4, 0, 0);
    actions->setSpacing(8);
    lib_setup_btn_ = new QPushButton(card);
    lib_setup_btn_->setObjectName(QStringLiteral("pyLibSecondary"));
    lib_setup_btn_->setCursor(Qt::PointingHandCursor);
    actions->addWidget(lib_setup_btn_);
    lib_full_btn_ = new QPushButton(card);
    lib_full_btn_->setObjectName(QStringLiteral("pyLibPrimary"));
    lib_full_btn_->setCursor(Qt::PointingHandCursor);
    actions->addWidget(lib_full_btn_);
    lib_hint_lbl_ = make("pyLibHint");
    lib_hint_lbl_->setWordWrap(true);
    actions->addWidget(lib_hint_lbl_, 1);
    v->addLayout(actions);

    auto* care = new QHBoxLayout;
    care->setContentsMargins(0, 0, 0, 0);
    care->setSpacing(8);
    const auto make_care_button = [card, care]() {
        auto* b = new QPushButton(card);
        b->setObjectName(QStringLiteral("pyLibSecondary"));
        b->setProperty("fincept_agent_risk", "code"); // agents: replaces Python packages on this computer
        b->setCursor(Qt::PointingHandCursor);
        care->addWidget(b);
        return b;
    };
    lib_repair_btn_ = make_care_button();
    lib_reinstall_btn_ = make_care_button();
    lib_repair_hint_lbl_ = make("pyLibHint");
    lib_repair_hint_lbl_->setWordWrap(true);
    care->addWidget(lib_repair_hint_lbl_, 1);
    v->addLayout(care);

    // Static texts (retranslateUi() re-applies them); refresh_library_card() owns the rest.
    lib_title_lbl_->setText(tr("PYTHON LIBRARIES"));
    lib_core_key_->setText(tr("ESSENTIALS"));
    lib_full_key_->setText(tr("FULL SET"));
    lib_state_key_->setText(tr("CONDITION"));
    lib_setup_btn_->setText(tr("SET UP PYTHON"));
    lib_repair_btn_->setText(tr("REPAIR"));
    lib_reinstall_btn_->setText(tr("REINSTALL ALL"));

    connect(lib_setup_btn_, &QPushButton::clicked, this, [this]() {
        auto& setup = python::PythonSetupManager::instance();
        LOG_INFO("PythonEnv", "User started the Python setup from Settings");
        setup.set_background_mode();
        setup.run_setup();
        refresh_library_card(true);
    });
    connect(lib_full_btn_, &QPushButton::clicked, this,
            [this]() { offer_full_install(tr("Adds AI agents, machine learning, quant and backtesting libraries.")); });
    connect(lib_repair_btn_, &QPushButton::clicked, this, [this]() { ui::repair_python_environment(this); });
    connect(lib_reinstall_btn_, &QPushButton::clicked, this, &PythonEnvSection::offer_reinstall);

    // Signal-driven only — no timers (P3). Progress ticks are coalesced by the manager.
    auto& setup = python::PythonSetupManager::instance();
    connect(&setup, &python::PythonSetupManager::progress_changed, this,
            [this](const python::SetupProgress&) { refresh_library_card(false); });
    connect(&setup, &python::PythonSetupManager::running_changed, this, [this](bool) { refresh_library_card(true); });
    connect(&setup, &python::PythonSetupManager::setup_complete, this, [this](bool, const QString&) {
        refresh_library_card(true);
        list_again(); // show what the run installed
        check_if_unknown();
    });
    connect(&setup, &python::PythonSetupManager::health_changed, this, [this]() { refresh_library_card(true); });
    connect(&setup, &python::PythonSetupManager::repair_finished, this, [this](bool, const QString&) {
        refresh_library_card(true);
        list_again();
    });
    return card;
}

void PythonEnvSection::refresh_library_card(bool recheck) {
    if (!lib_full_btn_)
        return;
    auto& setup = python::PythonSetupManager::instance();
    if (recheck)
        lib_status_ = setup.check_status();
    const python::SetupSnapshot snap = setup.snapshot();
    const bool running = snap.running;
    const bool full_run = running && snap.scope == python::SetupScope::Full;
    const bool full_failed =
        snap.finished && !snap.succeeded && !snap.cancelled && snap.scope == python::SetupScope::Full;
    const bool core_ready = lib_status_.core_ready || setup.is_core_ready();
    const bool full_ready = lib_status_.full_ready || setup.is_full_installed();

    using Health = python::EnvironmentHealth::State;
    const python::EnvironmentHealth health = setup.health();
    const bool repairing = setup.is_repairing();
    // Known damage stays known while it is looked at again.
    const bool damaged = health.state == Health::Damaged || !health.problem.isEmpty();
    const bool installed = lib_status_.venv_numpy1_created || lib_status_.venv_numpy2_created || damaged || repairing;

    if (core_ready && !damaged && !repairing)
        lib_core_val_->setText(tr("Ready — market data, quotes, charts and technicals"));
    else if (core_ready)
        lib_core_val_->setText(tr("Installed — market data, quotes, charts and technicals"));
    else if (running)
        lib_core_val_->setText(tr("Installing… %1%").arg(snap.overall_percent));
    else if (damaged || repairing)
        lib_core_val_->setText(tr("Not usable now — market data needs it"));
    else
        lib_core_val_->setText(tr("Not installed — market data needs it (about a minute to set up)"));

    if (full_ready)
        lib_full_val_->setText(tr("Installed — AI agents, machine learning, quant and backtesting libraries"));
    else if (full_run)
        lib_full_val_->setText(
            tr("Installing in the background… %1% — keep using the terminal").arg(snap.overall_percent));
    else if (repairing && lib_status_.full_requested)
        lib_full_val_->setText(tr("Comes back with the repair"));
    else if (full_failed)
        lib_full_val_->setText(tr("Install did not finish — retry; packages already downloaded are reused"));
    else
        lib_full_val_->setText(
            tr("Not installed (optional) — AI agents, machine learning, quant and backtesting libraries"));

    QString condition;
    if (repairing)
        condition = running ? tr("Being repaired… %1%").arg(snap.overall_percent)
                            : tr("Being repaired — looking at the installed libraries…");
    else if (health.state == Health::Damaged)
        condition = tr("Damaged: %1").arg(health.problem);
    else if (health.state == Health::Checking)
        condition = tr("Checking the installed libraries… Installing and upgrading can go on afterwards.");
    else if (health.state == Health::Works)
        condition = tr("Works — last checked: %1").arg(ui::formatting::when(health.checked_at));
    else
        condition = running ? tr("Checked when the installation is done") : tr("Not checked yet");
    lib_state_val_->setText(condition);
    set_card_role(lib_state_val_, !repairing && health.state == Health::Damaged ? QStringLiteral("pyLibBad")
                                                                                : QStringLiteral("pyLibVal"));
    lib_state_key_->setVisible(installed);
    lib_state_val_->setVisible(installed);

    lib_bar_->setVisible(running);
    lib_bar_->setValue(snap.overall_percent);

    lib_setup_btn_->setVisible(!core_ready);
    lib_setup_btn_->setEnabled(!running && !repairing);
    lib_full_btn_->setVisible(!full_ready);
    lib_full_btn_->setEnabled(!full_run && !repairing);
    lib_full_btn_->setText(full_run      ? tr("INSTALLING…")
                           : full_failed ? tr("RETRY INSTALL")
                                         : tr("INSTALL ALL LIBRARIES"));
    set_card_role(lib_full_btn_, damaged ? QStringLiteral("pyLibSecondary") : QStringLiteral("pyLibPrimary"));
    if (!full_ready)
        lib_hint_lbl_->setText(tr("Installs in the background (several GB) — keep working; progress shows "
                                  "in the status bar."));
    else
        lib_hint_lbl_->setText(damaged || repairing ? QString() : tr("Every Python feature is available."));

    const bool can_repair = !running && !repairing && !acting_;
    lib_repair_btn_->setVisible(installed);
    lib_repair_btn_->setEnabled(can_repair);
    set_card_role(lib_repair_btn_, damaged ? QStringLiteral("pyLibPrimary") : QStringLiteral("pyLibSecondary"));
    lib_reinstall_btn_->setVisible(installed);
    lib_reinstall_btn_->setEnabled(can_repair);
    lib_repair_hint_lbl_->setVisible(installed);
    lib_repair_hint_lbl_->setText(
        repairing ? tr("Prices, charts and analytics pause until it is done.")
        : damaged ? tr("REPAIR renews what is damaged, in the versions it had, and leaves the rest alone.")
                  : tr("REPAIR looks for damage and renews only that. REINSTALL ALL renews everything."));

    refresh_actions();
}

void PythonEnvSection::offer_full_install(const QString& reason) {
    const auto answer = QMessageBox::question(
        this, tr("Install all Python libraries"),
        tr("%1\n\nThe full library set downloads several GB and installs in the background — you can keep using "
           "the terminal. Progress shows in the status bar (PYTHON ENV). Install it now?")
            .arg(reason),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer != QMessageBox::Yes)
        return;
    LOG_INFO("PythonEnv", "User requested the full Python library set");
    python::PythonSetupManager::instance().request_full_install();
    refresh_library_card(true);
}

void PythonEnvSection::offer_reinstall() {
    using python::RepairStart;
    auto& setup = python::PythonSetupManager::instance();
    const QString title = tr("Reinstall all Python libraries");
    // Cancel is the default: once it has begun it cannot be stopped half-way.
    const auto agreed = [this, title](const QString& text, const QString& info, const QString& yes) {
        QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::NoButton, this);
        box.setInformativeText(info);
        const auto* go = box.addButton(yes, QMessageBox::AcceptRole);
        box.setDefaultButton(box.addButton(QMessageBox::Cancel));
        box.exec();
        return box.clickedButton() == go;
    };
    const QString versions =
        setup.is_full_requested()
            ? tr("Every library is replaced, also those that work. They come back in the versions recorded at the "
                 "terminal's last own installation or update; upgrades made here since then are taken back.")
            : tr("Every library is replaced, also those that work, by the newest versions the terminal's own list "
                 "allows.");
    if (!agreed(tr("Install all Python libraries anew?"),
                versions + QLatin1Char(' ') +
                    tr("Packages the terminal does not use are not installed again.\n\nWith the full library set this "
                       "takes a good while, and what is no longer in the download cache is downloaded again. Prices, "
                       "charts and analytics pause meanwhile. The bottom bar shows the progress."),
                tr("Reinstall All")))
        return;

    RepairStart start = setup.repair({.rebuild_all = true});
    if (start == RepairStart::ProgramsRunning) {
        if (!agreed(
                tr("Stop these programs first?"),
                tr("They run from the environment that is to be replaced:\n%1\nWhat they have not finished is lost.")
                    .arg(setup.running_programs().join(QLatin1Char('\n'))),
                tr("Stop Them and Reinstall")))
            return;
        start = setup.repair({.stop_programs = true, .rebuild_all = true});
    }
    refresh_library_card(true);
    if (start == RepairStart::Started) {
        LOG_INFO("PythonEnv", "User started a reinstallation of the Python environments");
        return; // the manager tells how it ended
    }
    // Something changed while the questions were open.
    QMessageBox::information(this, title,
                             start == RepairStart::NothingInstalled
                                 ? tr("There is nothing to reinstall: Python is not set up.")
                                 : tr("The Python environment is being installed or repaired already."));
}

void PythonEnvSection::check_if_unknown() {
    auto& setup = python::PythonSetupManager::instance();
    if (isVisible() && !acting_ && lib_status_.core_ready &&
        setup.health().state == python::EnvironmentHealth::State::NotChecked)
        setup.check_health();
}

// ── showEvent ─────────────────────────────────────────────────────────────────

void PythonEnvSection::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    refresh_library_card(true);
    if (all_packages_.isEmpty() || list_outdated_)
        list_again();
    check_if_unknown();
}

void PythonEnvSection::reload() {
    load_packages();
}

// ── parse_requirements ────────────────────────────────────────────────────────
// Reads one requirements file, appends PackageRow entries to all_packages_.
// Lookup and parsing are PythonSetupManager's — the same rules the installer uses.

void PythonEnvSection::parse_requirements(const QString& req_file, const QString& venv_name,
                                          const QString& venv_label) {
    using python::PythonSetupManager;
    const QString path = PythonSetupManager::instance().find_requirements_file(req_file);
    if (path.isEmpty()) {
        LOG_ERROR("PythonEnv", "Cannot load requirements: " + req_file);
        return;
    }

    const QStringList specs = PythonSetupManager::read_requirement_lines(path);
    for (const QString& spec : specs) {
        PackageRow row;
        row.required_spec = spec;
        row.venv = venv_name;
        row.venv_label = venv_label;
        row.display_name = PythonSetupManager::requirement_name(spec);
        row.name = PythonSetupManager::canonical_package_name(row.display_name);
        row.missing = true;
        if (!row.name.isEmpty())
            all_packages_ << row;
    }
}

// ── load_packages ─────────────────────────────────────────────────────────────

void PythonEnvSection::load_packages() {
    using python::PythonSetupManager;

    if (!QFileInfo::exists(PythonSetupManager::instance().uv_path())) {
        show_status(tr("Python is not set up yet — use SET UP PYTHON above"), true);
        pkg_state_->set_glyph(QStringLiteral("!"), ui::EmptyState::Tone::Warning);
        pkg_state_->set_title(tr("Python is not set up yet"));
        pkg_state_->set_message(tr("The analytics, data and agent features run on two bundled Python environments. "
                                   "Set them up once; their packages are listed here afterwards."));
        pkg_state_->set_primary_action(tr("SET UP PYTHON"));
        pkg_stack_->setCurrentWidget(pkg_state_);
        return;
    }
    if (PythonSetupManager::instance().is_repairing()) {
        // The listing runs the interpreter: it would hold the folder that is to be moved away.
        list_outdated_ = true;
        show_status(outcome_, !action_error_.isEmpty());
        pkg_state_->set_glyph(QStringLiteral("…"), ui::EmptyState::Tone::Info);
        pkg_state_->set_title(tr("The Python environment is being repaired"));
        pkg_state_->set_message(tr("Its packages are listed here when that is done."));
        pkg_state_->set_primary_action({});
        pkg_stack_->setCurrentWidget(pkg_state_);
        return;
    }

    // A refresh clicked while a listing is still running would clear the data
    // and re-arm list_proc_ underneath it (the old run's `finished` is
    // disconnected), leaving the table stuck on "Loading..." forever.
    if (list_proc_->state() != QProcess::NotRunning)
        return;

    list_outdated_ = false;
    all_packages_.clear();
    installed_v1_.clear();
    installed_v2_.clear();
    pkg_table_->setRowCount(0);
    show_status(tr("Loading..."));
    pkg_stack_->setCurrentWidget(pkg_skeleton_);

    parse_requirements("requirements-numpy1.txt", "venv-numpy1", tr("Trading"));
    parse_requirements("requirements-numpy2.txt", "venv-numpy2", tr("Analytics"));

    LOG_DEBUG("PythonEnv", QString("Parsed %1 packages from requirements files").arg(all_packages_.size()));

    start_list_venv("venv-numpy1");
    refresh_actions();
}

void PythonEnvSection::list_again() {
    if (isVisible() && !acting_) // an install or upgrade lists by itself when it is done
        load_packages();
    else
        list_outdated_ = true;
}

// ── start_list_venv ───────────────────────────────────────────────────────────

void PythonEnvSection::start_list_venv(const QString& venv_name) {
    using python::PythonSetupManager;
    auto& mgr = PythonSetupManager::instance();

    QString python = mgr.python_path(venv_name);
    if (!QFileInfo::exists(python)) {
        LOG_WARN("PythonEnv", "Venv python not found: " + python);
        on_list_finished(venv_name, -1);
        return;
    }

    list_stdout_buf_.clear();

    // Same uv environment as setup: shared cache, managed Python only, no user uv.toml.
    list_proc_->setProcessEnvironment(mgr.uv_environment());

    list_proc_->disconnect();

    connect(list_proc_, &QProcess::readyReadStandardOutput, this,
            [this]() { list_stdout_buf_ += list_proc_->readAllStandardOutput(); });

    connect(list_proc_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this, venv_name](int exit_code, QProcess::ExitStatus) { on_list_finished(venv_name, exit_code); });

    // `finished` is never emitted when the process cannot even start (uv missing
    // or not executable), which left the panel on "Loading..." with no way out.
    connect(list_proc_, &QProcess::errorOccurred, this, [this, venv_name](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart)
            return;
        LOG_WARN("PythonEnv", "uv pip list could not start for " + venv_name);
        QMetaObject::invokeMethod(
            this, [this, venv_name]() { on_list_finished(venv_name, -1); }, Qt::QueuedConnection);
    });

    list_proc_->start(mgr.uv_path(), {"pip", "list", "--python", python});
    LOG_DEBUG("PythonEnv", "Started uv pip list for " + venv_name);
}

// ── on_list_finished ──────────────────────────────────────────────────────────

void PythonEnvSection::on_list_finished(const QString& venv_name, int exit_code) {
    QMap<QString, QString>& target = (venv_name == "venv-numpy1") ? installed_v1_ : installed_v2_;

    if (exit_code == 0) {
        const QString output = QString::fromUtf8(list_stdout_buf_);
        for (const QString& line : output.split('\n', Qt::SkipEmptyParts)) {
            QStringList parts = line.split(' ', Qt::SkipEmptyParts);
            if (parts.size() < 2)
                continue;
            QString pkg_name = python::PythonSetupManager::canonical_package_name(parts.value(0));
            QString version = parts.value(1);
            if (!pkg_name.isEmpty() && !version.isEmpty())
                target.insert(pkg_name, version);
        }
        LOG_INFO("PythonEnv", QString("[%1] parsed %2 installed packages").arg(venv_name).arg(target.size()));
    } else {
        LOG_WARN("PythonEnv",
                 QString("[%1] uv pip list failed (exit=%2) — treating as empty").arg(venv_name).arg(exit_code));
    }

    list_stdout_buf_.clear();

    if (venv_name == "venv-numpy1")
        start_list_venv("venv-numpy2");
    else
        merge_and_populate_table();
}

// ── merge_and_populate_table ──────────────────────────────────────────────────

void PythonEnvSection::merge_and_populate_table() {
    for (auto& row : all_packages_) {
        const QMap<QString, QString>& installed_map = (row.venv == "venv-numpy1") ? installed_v1_ : installed_v2_;

        auto it = installed_map.find(row.name);
        if (it != installed_map.end()) {
            row.installed_ver = it.value();
            row.missing = false;
        } else {
            row.installed_ver.clear();
            row.missing = true;
        }
    }

    int total = all_packages_.size();
    int missing = 0;
    for (const auto& row : std::as_const(all_packages_))
        if (row.missing)
            ++missing;

    pkg_table_->setUpdatesEnabled(false);
    pkg_table_->setRowCount(0);
    const int row_h = package_row_height();
    const int btn_h = qMax(22, QFontMetrics(ui::fonts::font(-4)).height() + 4);

    for (int i = 0; i < all_packages_.size(); ++i) {
        const PackageRow& row = all_packages_[i];

        pkg_table_->insertRow(i);
        pkg_table_->setRowHeight(i, row_h);

        // Col 0: checkbox (styling comes from the table-level stylesheet)
        auto* chk = new QCheckBox(this);
        chk->setObjectName(QStringLiteral("pkgChk"));
        chk->setAccessibleName(tr("Select %1").arg(row.display_name));
        auto* chk_cell = new QWidget(this);
        auto* chk_hl = new QHBoxLayout(chk_cell);
        chk_hl->setContentsMargins(4, 0, 4, 0);
        chk_hl->setAlignment(Qt::AlignCenter);
        chk_hl->addWidget(chk);
        pkg_table_->setCellWidget(i, 0, chk_cell);

        // Col 1: package name
        auto* name_item = new QTableWidgetItem(row.display_name);
        pkg_table_->setItem(i, 1, name_item);

        // Col 2: venv label
        auto* venv_item = new QTableWidgetItem(row.venv_label);
        venv_item->setTextAlignment(Qt::AlignCenter);
        pkg_table_->setItem(i, 2, venv_item);

        // Col 3: required spec
        auto* req_item = new QTableWidgetItem(row.required_spec);
        pkg_table_->setItem(i, 3, req_item);

        // Col 4: installed version
        auto* inst_item = new QTableWidgetItem(row.missing ? QString("—") : row.installed_ver);
        inst_item->setTextAlignment(Qt::AlignCenter);
        pkg_table_->setItem(i, 4, inst_item);

        // Col 5: status badge
        auto* status_item = new QTableWidgetItem(row.missing ? tr("MISSING") : tr("OK"));
        status_item->setTextAlignment(Qt::AlignCenter);
        pkg_table_->setItem(i, 5, status_item);

        color_package_row(i);

        // Col 6: action button (styling comes from the table-level stylesheet)
        auto* btn = new QPushButton(row.missing ? tr("Install") : tr("Upgrade"), this);
        btn->setProperty("fincept_agent_risk", "code"); // agents: installs / upgrades a Python package on this computer
        btn->setObjectName(row.missing ? QStringLiteral("pkgInstall") : QStringLiteral("pkgUpgrade"));
        btn->setFixedHeight(btn_h);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, [this, i]() { on_row_action_clicked(i); });
        pkg_table_->setCellWidget(i, 6, btn);
    }

    pkg_table_->setUpdatesEnabled(true);

    QString summary = tr("%1 packages — %2 missing").arg(total).arg(missing);
    if (!outcome_.isEmpty())
        summary.prepend(outcome_ + QStringLiteral("  ·  "));
    show_status(summary, missing > 0 || !action_error_.isEmpty());
    status_lbl_->setToolTip(action_error_);
    outcome_.clear();
    action_error_.clear();
    if (all_packages_.isEmpty()) {
        // No requirements files in this installation: say so instead of a bare grid.
        pkg_state_->set_glyph(QStringLiteral("∅"), ui::EmptyState::Tone::Info);
        pkg_state_->set_title(tr("No package list found"));
        pkg_state_->set_message(tr("The requirements files that list the bundled packages were not found in this "
                                   "installation, so there is nothing to compare against."));
        pkg_state_->set_primary_action(tr("LIST AGAIN"));
        pkg_stack_->setCurrentWidget(pkg_state_);
    } else {
        pkg_stack_->setCurrentWidget(pkg_table_);
    }

    LOG_INFO("PythonEnv", QString("Table populated: %1 total, %2 missing").arg(total).arg(missing));

    apply_filter();
    refresh_actions(); // the rows have new buttons
}

// ── Theme ─────────────────────────────────────────────────────────────────────

int PythonEnvSection::package_row_height() const {
    return qMax(28, QFontMetrics(ui::fonts::font()).height() + 10);
}

void PythonEnvSection::color_package_row(int i) {
    if (i < 0 || i >= all_packages_.size())
        return;
    const PackageRow& row = all_packages_[i];
    const auto paint = [this, i](int col, const QColor& c) {
        if (auto* item = pkg_table_->item(i, col))
            item->setForeground(c);
    };
    paint(1, QColor(ui::colors::TEXT_PRIMARY()));
    // Venv label — Trading and Analytics in two distinct hues.
    paint(2, QColor(row.venv == "venv-numpy1" ? ui::colors::CYAN() : ui::colors::AMBER()));
    if (auto* venv_item = pkg_table_->item(i, 2)) {
        QFont bold = pkg_table_->font(); // follows the user's font family and size
        bold.setBold(true);
        venv_item->setFont(bold);
    }
    paint(3, QColor(ui::colors::TEXT_SECONDARY()));
    paint(4, QColor(row.missing ? ui::colors::TEXT_TERTIARY() : ui::colors::TEXT_PRIMARY()));
    paint(5, QColor(row.missing ? ui::colors::NEGATIVE() : ui::colors::POSITIVE()));
}

void PythonEnvSection::refresh_theme() {
    if (!pkg_table_)
        return;
    // Fixed columns are sized for the default font and grow with the user's.
    const auto col_w = [](int w) { return qMax(w, w * ui::fonts::font_px(0) / ui::ThemeManager::kDefaultFontPx); };
    pkg_table_->setColumnWidth(0, col_w(30)); // checkbox
    pkg_table_->setColumnWidth(2, col_w(90)); // venv
    pkg_table_->setColumnWidth(5, col_w(76)); // status
    pkg_table_->setColumnWidth(6, col_w(80)); // action button
    // Item colours are brushes on the items, not stylesheet text.
    const int row_h = package_row_height();
    for (int i = 0; i < pkg_table_->rowCount(); ++i) {
        pkg_table_->setRowHeight(i, row_h);
        color_package_row(i);
    }
}

// ── on_row_action_clicked ────────────────────────────────────────────────────

void PythonEnvSection::on_row_action_clicked(int row) {
    if (row < 0 || row >= all_packages_.size())
        return;
    const PackageRow& pkg = all_packages_[row];

    ActionBatch batch;
    batch.venv = pkg.venv;
    batch.packages = {pkg.required_spec};
    batch.upgrade = !pkg.missing;

    start_action({batch});
}

// ── build_batches_for_selected ────────────────────────────────────────────────

QList<PythonEnvSection::ActionBatch> PythonEnvSection::build_batches_for_selected() const {
    // Four buckets, not two: `upgrade` is a property of the uv invocation, so a
    // selection mixing an installed and a missing package inside one venv used
    // to have its --upgrade flag decided by whichever row happened to come
    // last. Missing packages then got force-upgraded (or installed packages
    // silently not upgraded), depending on row order.
    ActionBatch install1, install2, upgrade1, upgrade2;
    install1.venv = upgrade1.venv = QStringLiteral("venv-numpy1");
    install2.venv = upgrade2.venv = QStringLiteral("venv-numpy2");
    install1.upgrade = install2.upgrade = false;
    upgrade1.upgrade = upgrade2.upgrade = true;

    for (int i = 0; i < pkg_table_->rowCount(); ++i) {
        if (pkg_table_->isRowHidden(i))
            continue;
        auto* cell = pkg_table_->cellWidget(i, 0);
        if (!cell)
            continue;
        auto* chk = cell->findChild<QCheckBox*>();
        if (!chk || !chk->isChecked())
            continue;

        if (i >= all_packages_.size())
            continue;
        const PackageRow& row = all_packages_[i];
        const bool v1 = (row.venv == QLatin1String("venv-numpy1"));

        if (row.missing)
            (v1 ? install1 : install2).packages << row.required_spec;
        else
            (v1 ? upgrade1 : upgrade2).packages << row.required_spec;
    }

    QList<ActionBatch> result;
    if (!install1.packages.isEmpty())
        result << install1;
    if (!install2.packages.isEmpty())
        result << install2;
    if (!upgrade1.packages.isEmpty())
        result << upgrade1;
    if (!upgrade2.packages.isEmpty())
        result << upgrade2;
    return result;
}

// ── start_action ──────────────────────────────────────────────────────────────

void PythonEnvSection::start_action(const QList<ActionBatch>& batches) {
    if (batches.isEmpty())
        return;

    // First run installs only the essentials, so venv-numpy1 (and on a skipped
    // setup venv-numpy2) may not exist yet — `uv pip install --python` into a
    // missing interpreter can only fail. Creating environments is the setup
    // pipeline's job: offer the full install instead.
    for (const auto& b : batches) {
        if (!QFileInfo::exists(python::PythonSetupManager::instance().python_path(b.venv))) {
            offer_full_install(b.venv == QLatin1String("venv-numpy1")
                                   ? tr("The Trading environment (venv-numpy1) is not installed yet.")
                                   : tr("The Analytics environment (venv-numpy2) is not installed yet."));
            return;
        }
    }

    action_queue_ = batches;
    acting_ = true;
    action_error_.clear();
    refresh_library_card(false); // no repair meanwhile either
    install_bar_->setValue(0);
    install_bar_->setVisible(true);
    install_log_->setVisible(true);
    install_log_->setText(tr("Starting..."));

    run_next_batch();
}

// ── run_next_batch ────────────────────────────────────────────────────────────

void PythonEnvSection::run_next_batch() {
    using python::PythonSetupManager;
    auto& mgr = PythonSetupManager::instance();

    if (action_queue_.isEmpty()) {
        on_action_finished();
        return;
    }
    if (mgr.is_repairing()) { // started elsewhere meanwhile: it replaces these very folders
        action_queue_.clear();
        if (action_error_.isEmpty())
            action_error_ = tr("A repair of the Python environment has begun.");
        on_action_finished();
        return;
    }

    ActionBatch batch = action_queue_.takeFirst();
    QString venv_python = mgr.python_path(batch.venv);

    QStringList args = {"pip", "install", "--python", venv_python};
    if (batch.upgrade)
        args << "--upgrade";
    args << batch.packages;

    // Same uv environment as setup (shared UV_CACHE_DIR — no second cache — and
    // the peewee build flags).
    action_proc_->setProcessEnvironment(mgr.uv_environment());

    action_stdout_buf_.clear();
    action_proc_->disconnect();

    connect(action_proc_, &QProcess::readyReadStandardOutput, this, [this]() {
        action_stdout_buf_ += action_proc_->readAllStandardOutput();
        const QString out = QString::fromUtf8(action_stdout_buf_);
        const QStringList lines = out.split('\n', Qt::SkipEmptyParts);
        if (!lines.isEmpty())
            install_log_->setText(lines.last().trimmed().left(120));
    });

    connect(action_proc_, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int exit_code, QProcess::ExitStatus ended) {
                action_stdout_buf_.clear();
                if (action_error_.isEmpty() && (ended != QProcess::NormalExit || exit_code != 0)) {
                    action_error_ = uv_reason(action_proc_->readAllStandardError());
                    if (action_error_.isEmpty())
                        action_error_ = tr("uv ended with code %1").arg(exit_code);
                }
                if (!action_queue_.isEmpty()) {
                    run_next_batch();
                } else {
                    on_action_finished();
                }
            });

    // Same as the listing process: a failed launch emits no `finished`, which
    // would leave every button on this panel disabled for the rest of the session.
    connect(action_proc_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart)
            return;
        LOG_ERROR("PythonEnv", logf("uv pip install could not start", {{"error", action_proc_->errorString()}}));
        action_queue_.clear();
        if (action_error_.isEmpty())
            action_error_ = action_proc_->errorString();
        QMetaObject::invokeMethod(this, [this]() { on_action_finished(); }, Qt::QueuedConnection);
    });

    LOG_INFO("PythonEnv", QString("uv pip install: venv=%1  upgrade=%2  packages=%3")
                              .arg(batch.venv)
                              .arg(batch.upgrade)
                              .arg(batch.packages.join(", ").left(200)));

    install_log_->setText(
        tr("Installing into %1...").arg(batch.venv == "venv-numpy1" ? tr("Trading") : tr("Analytics")));
    install_bar_->setValue(10);

    action_proc_->start(mgr.uv_path(), args);
}

// ── on_action_finished ────────────────────────────────────────────────────────

void PythonEnvSection::on_action_finished() {
    install_bar_->setVisible(false);
    install_log_->setVisible(false);
    acting_ = false;

    if (action_error_.isEmpty()) {
        outcome_ = tr("Installation finished");
        LOG_INFO("PythonEnv", "Install/upgrade finished successfully");
    } else {
        QString reason = action_error_.simplified();
        if (reason.size() > 240)
            reason = reason.left(240) + QStringLiteral("…");
        outcome_ = tr("Not everything was installed: %1").arg(reason);
        LOG_WARN("PythonEnv", "Install/upgrade failed: " + privacy::redact_text(action_error_).left(600));
    }

    load_packages();
    // A version that does not fit shows when the libraries are loaded, not here.
    python::PythonSetupManager::instance().check_health();
    refresh_library_card(true);
}

// ── apply_filter ──────────────────────────────────────────────────────────────

void PythonEnvSection::apply_filter() {
    const QString search = search_input_->text().trimmed().toLower();
    const int venv_idx = venv_filter_->currentIndex(); // 0=All, 1=Trading, 2=Analytics

    for (int i = 0; i < pkg_table_->rowCount(); ++i) {
        if (i >= all_packages_.size()) {
            pkg_table_->setRowHidden(i, false);
            continue;
        }
        const PackageRow& row = all_packages_[i];

        bool venv_match = true;
        if (venv_idx == 1)
            venv_match = (row.venv == "venv-numpy1");
        if (venv_idx == 2)
            venv_match = (row.venv == "venv-numpy2");

        bool name_match = search.isEmpty() || row.display_name.toLower().contains(search);

        pkg_table_->setRowHidden(i, !(venv_match && name_match));
    }
}

// ── refresh_actions ───────────────────────────────────────────────────────────

void PythonEnvSection::refresh_actions() {
    const auto& setup = python::PythonSetupManager::instance();
    const bool idle = !acting_ && !setup.is_repairing();
    refresh_btn_->setEnabled(idle);
    // Until they are listed all packages count as missing, and a check that meets a package while
    // it is being replaced would call it damaged.
    const bool enabled = idle && list_proc_->state() == QProcess::NotRunning &&
                         setup.health().state != python::EnvironmentHealth::State::Checking;
    install_missing_btn_->setEnabled(enabled);
    upgrade_all_btn_->setEnabled(enabled);
    batch_action_btn_->setEnabled(enabled);

    for (int i = 0; i < pkg_table_->rowCount(); ++i) {
        auto* w = pkg_table_->cellWidget(i, 6);
        if (w) {
            auto* btn = qobject_cast<QPushButton*>(w);
            if (!btn)
                btn = w->findChild<QPushButton*>();
            if (btn)
                btn->setEnabled(enabled);
        }
    }
}

// ── show_status ───────────────────────────────────────────────────────────────

void PythonEnvSection::show_status(const QString& msg, bool error) {
    status_lbl_->setText(msg);
    status_lbl_->setStyleSheet(
        QString("color:%1;background:transparent;").arg(error ? ui::colors::NEGATIVE() : ui::colors::TEXT_SECONDARY()));
}

// ── changeEvent / retranslateUi ───────────────────────────────────────────────

void PythonEnvSection::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void PythonEnvSection::retranslateUi() {
    if (title_lbl_)
        title_lbl_->setText(tr("PYTHON ENVIRONMENTS"));
    if (info_lbl_)
        info_lbl_->setText(tr("Inspect and manage packages installed in both Python environments. "
                              "Trading (venv-numpy1) contains NumPy 1.x-dependent libraries. "
                              "Analytics (venv-numpy2) contains NumPy 2.x / ML / AI libraries."));
    if (warn_text_)
        warn_text_->setText(
            tr("<b>Upgrading packages may break the terminal.</b> "
               "Only proceed if you know what you are doing. "
               "Incompatible version changes can cause analytics scripts to crash or produce incorrect results."));

    if (lib_title_lbl_) {
        lib_title_lbl_->setText(tr("PYTHON LIBRARIES"));
        lib_core_key_->setText(tr("ESSENTIALS"));
        lib_full_key_->setText(tr("FULL SET"));
        lib_state_key_->setText(tr("CONDITION"));
        lib_setup_btn_->setText(tr("SET UP PYTHON"));
        lib_repair_btn_->setText(tr("REPAIR"));
        lib_reinstall_btn_->setText(tr("REINSTALL ALL"));
        refresh_library_card(false);
    }

    if (search_input_)
        search_input_->setPlaceholderText(tr("Filter packages..."));

    // venv_filter_ logic keys on currentIndex(), so item text is purely display.
    if (venv_filter_) {
        venv_filter_->setItemText(0, tr("All"));
        venv_filter_->setItemText(1, tr("Trading"));
        venv_filter_->setItemText(2, tr("Analytics"));
    }

    if (refresh_btn_)
        refresh_btn_->setText(tr("Refresh"));
    if (install_missing_btn_)
        install_missing_btn_->setText(tr("Install Missing"));
    if (upgrade_all_btn_)
        upgrade_all_btn_->setText(tr("Upgrade All"));
    if (batch_action_btn_)
        batch_action_btn_->setText(tr("Install / Upgrade Selected"));

    // Table header labels (rows are rebuilt by merge_and_populate_table()).
    if (pkg_table_)
        pkg_table_->setHorizontalHeaderLabels(
            {"", tr("Package"), tr("Venv"), tr("Required"), tr("Installed"), tr("Status"), tr("Action")});
}

} // namespace fincept::screens
