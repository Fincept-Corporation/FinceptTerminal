// ProxyPanel.cpp — see ProxyPanel.h.

#include "screens/settings/ProxyPanel.h"

#include "core/agent/AgentRiskMarkers.h"
#include "services/connectivity/ProxyService.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QComboBox>
#include <QEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QVBoxLayout>

namespace fincept::screens {

using net::ProxyConfig;
using net::ProxySettings;
using services::ProxyService;
using Mode = ProxySettings::Mode;

ProxyPanel::ProxyPanel(QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("proxyPanel"));
    auto* vl = new QVBoxLayout(this);
    vl->setContentsMargins(12, 8, 12, 10);
    vl->setSpacing(6);
    title_ = new QLabel;
    title_->setObjectName(QStringLiteral("pxTitle"));
    vl->addWidget(title_);
    info_ = new QLabel;
    info_->setWordWrap(true);
    vl->addWidget(info_);

    auto* row = new QHBoxLayout;
    mode_ = new QComboBox;
    for (const Mode m : {Mode::System, Mode::None, Mode::Manual})
        mode_->addItem(QString(), static_cast<int>(m));
    row->addWidget(mode_);
    state_ = new QLabel;
    state_->setWordWrap(true);
    row->addWidget(state_, 1);
    vl->addLayout(row);

    form_ = new QWidget;
    fields_ = new QFormLayout(form_);
    fields_->setContentsMargins(0, 4, 0, 0);
    fields_->setHorizontalSpacing(12);
    fields_->setVerticalSpacing(6);
    const auto field = [this]() {
        auto* edit = new QLineEdit;
        fields_->addRow(new QLabel, edit);
        connect(edit, &QLineEdit::textEdited, this, [this]() { refresh(); });
        return edit;
    };
    address_ = field();
    address_->setPlaceholderText(QStringLiteral("proxy.example.com:8080"));
    user_ = field();
    password_ = field();
    password_->setEchoMode(QLineEdit::Password);
    password_->setProperty("fincept_secret", true); // agents never see it
    address_->setProperty("fincept_secret", true);  // may hold "user:password@" while it is typed
    direct_ = field();
    direct_->setPlaceholderText(QStringLiteral("intranet.example, *.example.com, 10.0.0.0/8"));
    vl->addWidget(form_);

    result_ = new QLabel;
    result_->setObjectName(QStringLiteral("pxResult"));
    result_->setWordWrap(true);
    result_->hide();
    vl->addWidget(result_);

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(6);
    test_btn_ = new QPushButton;
    connect(test_btn_, &QPushButton::clicked, this, &ProxyPanel::test);
    buttons->addWidget(test_btn_);
    apply_btn_ = new QPushButton;
    // Everything the terminal sends goes this way: an agent asks first.
    apply_btn_->setProperty(core::agent::kAgentRiskProperty, "account");
    connect(apply_btn_, &QPushButton::clicked, this, &ProxyPanel::apply);
    buttons->addWidget(apply_btn_);
    buttons->addStretch();
    vl->addLayout(buttons);

    apply_theme();
    retranslateUi();
    connect(mode_, &QComboBox::currentIndexChanged, this, [this]() {
        result_->hide();
        refresh();
    });
    connect(&ProxyConfig::instance(), &ProxyConfig::known_changed, this, &ProxyPanel::refresh);
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this,
            [this](const ui::ThemeTokens&) { apply_theme(); });
    load();
}

void ProxyPanel::apply_theme() {
    setStyleSheet(QString("QFrame#proxyPanel{background:%1;border:1px solid %2;}"
                          "QLabel{background:transparent;color:%3;}"
                          "QLabel#pxTitle{color:%4;font-weight:700;letter-spacing:0.5px;}"
                          "QLabel#pxResult{color:%6;}"
                          "QLabel#pxResult[good=\"true\"]{color:%9;}"
                          "QLineEdit,QComboBox{background:%10;color:%5;border:1px solid %2;padding:4px 8px;}"
                          "QLineEdit:focus,QComboBox:focus{border-color:%4;}"
                          "QPushButton{background:%7;color:%5;border:1px solid %2;padding:4px 14px;}"
                          "QPushButton:hover{border-color:%4;}"
                          "QPushButton:disabled{color:%8;}")
                      .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY(),
                           ui::colors::AMBER(), ui::colors::TEXT_PRIMARY(), ui::colors::NEGATIVE(),
                           ui::colors::BG_RAISED(), ui::colors::TEXT_DIM(), ui::colors::POSITIVE(),
                           ui::colors::BG_BASE()));
}

void ProxyPanel::retranslateUi() {
    title_->setText(tr("INTERNET CONNECTION"));
    info_->setText(
        tr("Some companies and universities let programs reach the internet only through a proxy. This applies "
           "to everything the terminal does: prices, broker streams, data scripts, AI providers, web pages, "
           "installs and updates. Scripts and servers that are running already follow when they start again."));
    const QSignalBlocker quiet(mode_);
    mode_->setItemText(0, tr("As this computer does"));
    mode_->setItemText(1, tr("Directly, without a proxy"));
    mode_->setItemText(2, tr("Through this proxy"));
    mode_->setAccessibleName(tr("How the terminal reaches the internet"));
    const QStringList labels{tr("Address"), tr("User name"), tr("Password"), tr("Not for")};
    const QStringList hints{tr("Name and port of the proxy"), tr("Only if the proxy asks for one"),
                            tr("Kept encrypted on this computer"),
                            tr("Computers that are reached without the proxy, separated by commas")};
    for (int i = 0; i < labels.size(); ++i) {
        auto* edit = fields_->itemAt(i, QFormLayout::FieldRole)->widget();
        qobject_cast<QLabel*>(fields_->itemAt(i, QFormLayout::LabelRole)->widget())->setText(labels.at(i));
        edit->setAccessibleName(labels.at(i));
        edit->setToolTip(hints.at(i));
    }
    apply_btn_->setText(tr("APPLY"));
    refresh();
}

void ProxyPanel::load() {
    const ProxySettings& s = ProxyConfig::instance().settings();
    const QSignalBlocker quiet(mode_);
    mode_->setCurrentIndex(mode_->findData(static_cast<int>(s.mode)));
    address_->setText(s.address());
    user_->setText(s.user);
    password_->clear();
    direct_->setText(s.direct.join(QStringLiteral(", ")));
    refresh();
}

ProxySettings ProxyPanel::entered(QString* problem) const {
    const ProxySettings& now = ProxyConfig::instance().settings();
    ProxySettings s;
    s.mode = static_cast<Mode>(mode_->currentData().toInt());
    s.user = user_->text().trimmed();
    if (!s.user.isEmpty()) // an empty field keeps the password that is stored for the same name
        s.password = password_->text().isEmpty() && s.user == now.user ? now.password : password_->text();
    // The address last: it may bring a name and a password along.
    const QString wrong = s.set_address(address_->text());
    if (s.mode == Mode::Manual)
        *problem = wrong;
    const QStringList direct = direct_->text().split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& entry : direct) {
        if (!entry.trimmed().isEmpty())
            s.direct << entry.trimmed();
    }
    return s;
}

void ProxyPanel::refresh() {
    const auto mode = static_cast<Mode>(mode_->currentData().toInt());
    const auto& config = ProxyConfig::instance();
    form_->setVisible(mode == Mode::Manual);
    QString state;
    if (mode == Mode::System && config.settings().mode == Mode::System)
        state = !config.known()                   ? tr("Asking the system…")
                : config.system_proxy().isEmpty() ? tr("This computer uses no proxy.")
                                                  : tr("This computer uses the proxy %1.").arg(config.system_proxy());
    else if (mode == Mode::Manual && ProxyService::instance().password_lost())
        state = tr("The stored password cannot be read here. Enter it again.");
    state_->setText(state);
    const bool stored = !config.settings().password.isEmpty() && user_->text().trimmed() == config.settings().user;
    password_->setPlaceholderText(stored ? tr("Stored; type to replace it") : QString());
    QString problem;
    const bool changed = !(entered(&problem) == config.settings());
    apply_btn_->setEnabled(changed && problem.isEmpty());
    test_btn_->setEnabled(problem.isEmpty() && !testing_);
    test_btn_->setText(testing_ ? tr("TESTING…") : tr("TEST"));
    test_btn_->setToolTip(tr("Tries what is entered here without using it for anything else"));
}

void ProxyPanel::test() {
    QString problem;
    const ProxySettings s = entered(&problem);
    if (!problem.isEmpty() || testing_)
        return;
    testing_ = true;
    result_->hide();
    refresh();
    ProxyService::instance().test(s, this, [this](bool works, const QString& text) {
        testing_ = false;
        say(text, works);
        refresh();
    });
}

void ProxyPanel::apply() {
    QString problem;
    const ProxySettings s = entered(&problem);
    if (!problem.isEmpty())
        return;
    const Result<void> r = ProxyService::instance().save(s);
    if (r.is_err()) {
        say(tr("The setting could not be stored: %1").arg(QString::fromStdString(r.error())), false);
        return;
    }
    load();
    say(tr("In use now."), true);
}

void ProxyPanel::say(const QString& text, bool good) {
    result_->setText(text);
    result_->setProperty("good", good);
    result_->style()->unpolish(result_);
    result_->style()->polish(result_);
    result_->show();
}

void ProxyPanel::showEvent(QShowEvent* e) {
    QFrame::showEvent(e);
    refresh();
}

void ProxyPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslateUi();
    QFrame::changeEvent(e);
}

} // namespace fincept::screens
