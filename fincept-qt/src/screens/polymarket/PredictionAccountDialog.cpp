#include "screens/polymarket/PredictionAccountDialog.h"

#include "core/logging/Logger.h"
#include "services/prediction/PredictionCredentialStore.h"
#include "services/prediction/kalshi/KalshiCredentials.h"
#include "ui/theme/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTextEdit>
#include <QVBoxLayout>

namespace fincept::screens::polymarket {

namespace pr = fincept::services::prediction;
namespace ks = fincept::services::prediction::kalshi_ns;

namespace {

enum class StatusKind { Neutral, Ok, Error };

/// Shows a status line in the state colour of the active theme. Some messages
/// are translations whose source text wraps them in <span style='color:…'>;
/// that inline colour is dropped so the label's own (theme-following)
/// stylesheet colour applies.
void show_status(QLabel* label, const QString& message, StatusKind kind) {
    if (!label)
        return;
    static const QRegularExpression kSpanTag(QStringLiteral("</?span[^>]*>"));
    QString text = message;
    text.remove(kSpanTag);
    label->setTextFormat(Qt::PlainText);
    label->setText(text);
    switch (kind) {
        case StatusKind::Ok:
            label->setStyleSheet(QString("color: %1;").arg(ui::colors::SUCCESS()));
            break;
        case StatusKind::Error:
            label->setStyleSheet(QString("color: %1;").arg(ui::colors::DANGER()));
            break;
        case StatusKind::Neutral:
            label->setStyleSheet(QString());
            break;
    }
}

} // namespace

// ── Construction ────────────────────────────────────────────────────────────

PredictionAccountDialog::PredictionAccountDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Prediction Markets — Connect Account"));
    setModal(true);
    resize(640, 520);
    build_ui();
    load_existing();
}

void PredictionAccountDialog::set_active_exchange(const QString& exchange_id) {
    if (!tabs_)
        return;
    if (exchange_id == QStringLiteral("kalshi"))
        tabs_->setCurrentIndex(1);
    else
        tabs_->setCurrentIndex(0);
}

void PredictionAccountDialog::set_test_result(const QString& exchange_id, bool ok, const QString& message) {
    QLabel* target = (exchange_id == QStringLiteral("kalshi")) ? ks_status_ : pm_status_;
    if (!target)
        return;
    const QString head = ok ? tr("Connection OK") : tr("Connection failed");
    show_status(target, head + (message.isEmpty() ? QString() : QStringLiteral(" — ") + message),
                ok ? StatusKind::Ok : StatusKind::Error);
    // Re-enable the button so the user can retry.
    if (exchange_id == QStringLiteral("kalshi")) {
        if (ks_test_btn_)
            ks_test_btn_->setEnabled(true);
    } else if (pm_test_btn_) {
        pm_test_btn_->setEnabled(true);
    }
}

// ── UI ──────────────────────────────────────────────────────────────────────

void PredictionAccountDialog::build_ui() {
    auto* root = new QVBoxLayout(this);
    tabs_ = new QTabWidget(this);
    root->addWidget(tabs_);
    build_polymarket_tab();
    build_kalshi_tab();

    auto* bottom = new QHBoxLayout;
    bottom->addStretch(1);
    close_btn_ = new QPushButton(tr("Close"), this);
    connect(close_btn_, &QPushButton::clicked, this, &QDialog::accept);
    bottom->addWidget(close_btn_);
    root->addLayout(bottom);
}

void PredictionAccountDialog::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QDialog::changeEvent(event);
}

void PredictionAccountDialog::retranslateUi() {
    setWindowTitle(tr("Prediction Markets — Connect Account"));
    if (close_btn_)
        close_btn_->setText(tr("Close"));
    if (tabs_) {
        if (tabs_->count() > 0)
            tabs_->setTabText(0, tr("Polymarket"));
        if (tabs_->count() > 1)
            tabs_->setTabText(1, tr("Kalshi"));
    }

    auto set_label = [](QFormLayout* form, QWidget* field, const QString& text) {
        if (!form || !field)
            return;
        if (auto* lbl = qobject_cast<QLabel*>(form->labelForField(field)))
            lbl->setText(text);
    };

    // ── Polymarket tab ──
    if (pm_intro_)
        pm_intro_->setText(tr("<b>Polymarket (Polygon)</b><br>"
                              "Trading requires a Polygon-compatible private key. The key is signed locally "
                              "via <code>py_clob_client_v2</code> and never leaves your machine in plaintext — "
                              "it is stored encrypted in your OS credential manager.<br><br>"
                              "<b>⚠ Security:</b> use a dedicated funding wallet, not your primary wallet."));
    if (pm_private_key_)
        pm_private_key_->setPlaceholderText(tr("0x… (64 hex chars)"));
    if (pm_funder_)
        pm_funder_->setPlaceholderText(tr("0x… Polymarket wallet address (profile menu) — required unless EOA"));
    if (pm_signature_type_ && pm_signature_type_->count() >= 4) {
        pm_signature_type_->setItemText(0, tr("Polymarket Deposit Wallet (accounts since May 2026)"));
        pm_signature_type_->setItemText(1, tr("Polymarket Proxy Wallet (older email / Google accounts)"));
        pm_signature_type_->setItemText(2, tr("Polymarket Safe Wallet (older MetaMask / Rabby accounts)"));
        pm_signature_type_->setItemText(3, tr("Externally Owned Account (EOA)"));
    }
    set_label(pm_form_, pm_private_key_, tr("Private Key:"));
    set_label(pm_form_, pm_funder_, tr("Funder Address:"));
    set_label(pm_form_, pm_signature_type_, tr("Signature Type:"));
    if (pm_save_btn_)
        pm_save_btn_->setText(tr("Save"));
    if (pm_test_btn_)
        pm_test_btn_->setText(tr("Test Connection"));
    if (pm_clear_btn_)
        pm_clear_btn_->setText(tr("Clear"));

    // ── Kalshi tab ──
    if (ks_intro_)
        ks_intro_->setText(tr("<b>Kalshi (CFTC-regulated)</b><br>"
                              "Create an API key on <code>kalshi.com</code> (Account > API keys) and add its ID and "
                              "private key here; Ed25519 and RSA keys both work. Requests are signed on this computer "
                              "(the key stays here, encrypted in your OS credential manager).<br><br>"
                              "Use <b>Demo mode</b> to target <code>demo-api.kalshi.co</code> for testing."));
    if (ks_api_key_id_)
        ks_api_key_id_->setPlaceholderText(tr("00000000-0000-0000-0000-000000000000"));
    if (ks_private_key_pem_)
        ks_private_key_pem_->setPlaceholderText(
            tr("-----BEGIN PRIVATE KEY-----\n…paste PEM contents here…\n-----END PRIVATE KEY-----"));
    set_label(ks_form_, ks_api_key_id_, tr("API Key ID:"));
    set_label(ks_form_, ks_private_key_pem_, tr("Private Key (PEM):"));
    if (ks_load_pem_btn_)
        ks_load_pem_btn_->setText(tr("Load from file…"));
    if (ks_use_demo_)
        ks_use_demo_->setText(tr("Use demo (paper trading) environment"));
    if (ks_save_btn_)
        ks_save_btn_->setText(tr("Save"));
    if (ks_test_btn_)
        ks_test_btn_->setText(tr("Test Connection"));
    if (ks_clear_btn_)
        ks_clear_btn_->setText(tr("Clear"));
    // Status labels + derived-credential label reflect runtime state and are
    // refreshed by load_existing()/save handlers — not forced here.
}

void PredictionAccountDialog::build_polymarket_tab() {
    auto* page = new QWidget(this);
    auto* vl = new QVBoxLayout(page);

    pm_intro_ = new QLabel(tr("<b>Polymarket (Polygon)</b><br>"
                              "Trading requires a Polygon-compatible private key. The key is signed locally "
                              "via <code>py_clob_client_v2</code> and never leaves your machine in plaintext — "
                              "it is stored encrypted in your OS credential manager.<br><br>"
                              "<b>⚠ Security:</b> use a dedicated funding wallet, not your primary wallet."),
                           page);
    pm_intro_->setWordWrap(true);
    vl->addWidget(pm_intro_);

    pm_form_ = new QFormLayout;
    QFormLayout* form = pm_form_;

    pm_private_key_ = new QLineEdit(page);
    pm_private_key_->setEchoMode(QLineEdit::Password);
    pm_private_key_->setPlaceholderText(tr("0x… (64 hex chars)"));
    form->addRow(tr("Private Key:"), pm_private_key_);

    pm_funder_ = new QLineEdit(page);
    pm_funder_->setPlaceholderText(tr("0x… Polymarket wallet address (profile menu) — required unless EOA"));
    form->addRow(tr("Funder Address:"), pm_funder_);

    // Every Polymarket account wallet deployed on or after 2026-05-04 is a Deposit
    // Wallet (signature type 3, EIP-1271), so it is the default. Proxy (Magic / Google
    // login) and Safe (MetaMask / Rabby) are the legacy smart-wallet types.
    pm_signature_type_ = new QComboBox(page);
    pm_signature_type_->addItem(tr("Polymarket Deposit Wallet (accounts since May 2026)"), 3);
    pm_signature_type_->addItem(tr("Polymarket Proxy Wallet (older email / Google accounts)"), 1);
    pm_signature_type_->addItem(tr("Polymarket Safe Wallet (older MetaMask / Rabby accounts)"), 2);
    pm_signature_type_->addItem(tr("Externally Owned Account (EOA)"), 0);
    form->addRow(tr("Signature Type:"), pm_signature_type_);

    pm_derived_status_ = new QLabel(tr("L2 API credentials: not derived"), page);
    pm_derived_status_->setStyleSheet(QString("color: %1;").arg(ui::colors::TEXT_TERTIARY()));
    form->addRow(QString(), pm_derived_status_);

    vl->addLayout(form);

    pm_status_ = new QLabel(page);
    pm_status_->setWordWrap(true);
    vl->addWidget(pm_status_);

    auto* btns = new QHBoxLayout;
    pm_save_btn_ = new QPushButton(tr("Save"), page);
    pm_test_btn_ = new QPushButton(tr("Test Connection"), page);
    pm_clear_btn_ = new QPushButton(tr("Clear"), page);
    pm_save_btn_->setProperty("fincept_agent_risk", "account");  // stores the wallet credentials
    pm_clear_btn_->setProperty("fincept_agent_risk", "account"); // removes them
    btns->addWidget(pm_save_btn_);
    btns->addWidget(pm_test_btn_);
    btns->addStretch(1);
    btns->addWidget(pm_clear_btn_);
    vl->addLayout(btns);

    connect(pm_save_btn_, &QPushButton::clicked, this, &PredictionAccountDialog::on_save_polymarket);
    connect(pm_clear_btn_, &QPushButton::clicked, this, &PredictionAccountDialog::on_clear_polymarket);
    connect(pm_test_btn_, &QPushButton::clicked, this, [this]() { emit test_requested(QStringLiteral("polymarket")); });

    vl->addStretch(1);
    tabs_->addTab(page, tr("Polymarket"));
}

void PredictionAccountDialog::build_kalshi_tab() {
    auto* page = new QWidget(this);
    auto* vl = new QVBoxLayout(page);

    ks_intro_ = new QLabel(tr("<b>Kalshi (CFTC-regulated)</b><br>"
                              "Create an API key on <code>kalshi.com</code> (Account > API keys) and add its ID and "
                              "private key here; Ed25519 and RSA keys both work. Requests are signed on this computer "
                              "(the key stays here, encrypted in your OS credential manager).<br><br>"
                              "Use <b>Demo mode</b> to target <code>demo-api.kalshi.co</code> for testing."),
                           page);
    ks_intro_->setWordWrap(true);
    vl->addWidget(ks_intro_);

    ks_form_ = new QFormLayout;
    QFormLayout* form = ks_form_;

    ks_api_key_id_ = new QLineEdit(page);
    ks_api_key_id_->setPlaceholderText(tr("00000000-0000-0000-0000-000000000000"));
    form->addRow(tr("API Key ID:"), ks_api_key_id_);

    ks_private_key_pem_ = new QTextEdit(page);
    ks_private_key_pem_->setPlaceholderText(
        tr("-----BEGIN PRIVATE KEY-----\n…paste PEM contents here…\n-----END PRIVATE KEY-----"));
    ks_private_key_pem_->setFont(ui::fonts::font(-2));
    ks_private_key_pem_->setFixedHeight(160);
    form->addRow(tr("Private Key (PEM):"), ks_private_key_pem_);

    ks_load_pem_btn_ = new QPushButton(tr("Load from file…"), page);
    form->addRow(QString(), ks_load_pem_btn_);

    ks_use_demo_ = new QCheckBox(tr("Use demo (paper trading) environment"), page);
    ks_use_demo_->setProperty("fincept_agent_risk", "account"); // paper <-> live switch
    form->addRow(QString(), ks_use_demo_);

    vl->addLayout(form);

    ks_status_ = new QLabel(page);
    ks_status_->setWordWrap(true);
    vl->addWidget(ks_status_);

    auto* btns = new QHBoxLayout;
    ks_save_btn_ = new QPushButton(tr("Save"), page);
    ks_test_btn_ = new QPushButton(tr("Test Connection"), page);
    ks_clear_btn_ = new QPushButton(tr("Clear"), page);
    ks_save_btn_->setProperty("fincept_agent_risk", "account");
    ks_clear_btn_->setProperty("fincept_agent_risk", "account");
    btns->addWidget(ks_save_btn_);
    btns->addWidget(ks_test_btn_);
    btns->addStretch(1);
    btns->addWidget(ks_clear_btn_);
    vl->addLayout(btns);

    connect(ks_save_btn_, &QPushButton::clicked, this, &PredictionAccountDialog::on_save_kalshi);
    connect(ks_clear_btn_, &QPushButton::clicked, this, &PredictionAccountDialog::on_clear_kalshi);
    connect(ks_load_pem_btn_, &QPushButton::clicked, this, &PredictionAccountDialog::on_load_kalshi_pem);
    connect(ks_test_btn_, &QPushButton::clicked, this, [this]() { emit test_requested(QStringLiteral("kalshi")); });

    vl->addStretch(1);
    tabs_->addTab(page, tr("Kalshi"));
}

void PredictionAccountDialog::load_existing() {
    if (auto pm = pr::PredictionCredentialStore::load_polymarket()) {
        pm_private_key_->setText(pm->private_key);
        pm_funder_->setText(pm->funder_address);
        const int idx = pm_signature_type_->findData(pm->signature_type);
        if (idx >= 0)
            pm_signature_type_->setCurrentIndex(idx);
        if (!pm->api_key.isEmpty()) {
            pm_derived_status_->setText(tr("L2 API credentials: derived (%1…)").arg(pm->api_key.left(8)));
            pm_derived_status_->setStyleSheet(QString("color: %1;").arg(ui::colors::SUCCESS()));
        }
        show_status(pm_status_, tr("Polymarket credentials loaded from secure store."), StatusKind::Neutral);
    }
    if (auto ks_creds = pr::PredictionCredentialStore::load_kalshi()) {
        ks_api_key_id_->setText(ks_creds->api_key_id);
        ks_private_key_pem_->setPlainText(ks_creds->private_key_pem);
        ks_use_demo_->setChecked(ks_creds->use_demo);
        show_status(ks_status_, tr("Kalshi credentials loaded from secure store."), StatusKind::Neutral);
    }
}

// ── Polymarket save/clear ───────────────────────────────────────────────────

void PredictionAccountDialog::on_save_polymarket() {
    pr::PolymarketCredentials c;
    c.private_key = pm_private_key_->text().trimmed();
    c.funder_address = pm_funder_->text().trimmed();
    c.signature_type = pm_signature_type_->currentData().toInt();

    if (c.private_key.isEmpty()) {
        show_status(pm_status_, tr("<span style='color:#dc2626'>Private key is required.</span>"), StatusKind::Error);
        return;
    }
    if (!c.private_key.startsWith(QStringLiteral("0x"))) {
        c.private_key.prepend(QStringLiteral("0x"));
    }
    // Length alone accepted any 64 characters (a typo'd non-hex digit only surfaced later as an
    // opaque signing error from the Python bridge) — check the characters too.
    static const QRegularExpression kPrivKeyRe(QStringLiteral("^0x[0-9a-fA-F]{64}$"));
    if (!kPrivKeyRe.match(c.private_key).hasMatch()) {
        show_status(pm_status_, tr("<span style='color:#dc2626'>Private key should be 0x + 64 hex chars.</span>"), StatusKind::Error);
        return;
    }

    static const QRegularExpression kAddrRe(QStringLiteral("^0x[0-9a-fA-F]{40}$"));
    // Smart wallets hold the funds and positions at the account wallet, not at the
    // signing key: without it orders are signed for the wrong maker and rejected, and
    // positions are read from an empty address.
    if (c.signature_type != 0 && c.funder_address.isEmpty()) {
        show_status(pm_status_, tr("<span style='color:#dc2626'>Funder address is required for this wallet type — "
                               "copy your wallet address from the polymarket.com profile menu.</span>"), StatusKind::Error);
        return;
    }
    if (!c.funder_address.isEmpty() && !kAddrRe.match(c.funder_address).hasMatch()) {
        show_status(pm_status_, tr("<span style='color:#dc2626'>Funder address should be 0x + 40 hex chars.</span>"), StatusKind::Error);
        return;
    }

    // Preserve already-derived L2 creds if present.
    if (auto existing = pr::PredictionCredentialStore::load_polymarket()) {
        if (existing->private_key == c.private_key) {
            c.api_key = existing->api_key;
            c.api_secret = existing->api_secret;
            c.api_passphrase = existing->api_passphrase;
        }
    }

    if (pr::PredictionCredentialStore::save_polymarket(c)) {
        show_status(pm_status_, tr("<span style='color:#16a34a'>Polymarket credentials saved.</span>"), StatusKind::Ok);
        emit credentials_saved(QStringLiteral("polymarket"));
    } else {
        show_status(pm_status_, tr("<span style='color:#dc2626'>Save failed — see logs.</span>"), StatusKind::Error);
    }
}

void PredictionAccountDialog::on_clear_polymarket() {
    if (QMessageBox::question(this, tr("Clear Polymarket credentials?"),
                              tr("This removes your stored Polymarket private key and API "
                                 "credentials from this machine. You will need to re-enter "
                                 "them to resume trading.")) != QMessageBox::Yes) {
        return;
    }
    pr::PredictionCredentialStore::clear_polymarket();
    pm_private_key_->clear();
    pm_funder_->clear();
    pm_derived_status_->setText(tr("L2 API credentials: not derived"));
    pm_derived_status_->setStyleSheet(QString("color: %1;").arg(ui::colors::TEXT_TERTIARY()));
    show_status(pm_status_, tr("Polymarket credentials cleared."), StatusKind::Neutral);
    emit credentials_saved(QStringLiteral("polymarket"));
}

// ── Kalshi save/clear/load PEM ──────────────────────────────────────────────

void PredictionAccountDialog::on_save_kalshi() {
    ks::KalshiCredentials c;
    c.api_key_id = ks_api_key_id_->text().trimmed();
    c.private_key_pem = ks_private_key_pem_->toPlainText().trimmed();
    c.use_demo = ks_use_demo_->isChecked();

    if (c.api_key_id.isEmpty() || c.private_key_pem.isEmpty()) {
        show_status(ks_status_, tr("<span style='color:#dc2626'>Both API Key ID and PEM private key are required.</span>"), StatusKind::Error);
        return;
    }
    if (!c.private_key_pem.contains(QStringLiteral("BEGIN"))) {
        show_status(ks_status_,
                    tr("<span style='color:#dc2626'>Private key must be in PEM format (-----BEGIN …).</span>"),
                    StatusKind::Error);
        return;
    }

    if (pr::PredictionCredentialStore::save_kalshi(c)) {
        show_status(ks_status_, tr("<span style='color:#16a34a'>Kalshi credentials saved.</span>"), StatusKind::Ok);
        emit credentials_saved(QStringLiteral("kalshi"));
    } else {
        show_status(ks_status_, tr("<span style='color:#dc2626'>Save failed — see logs.</span>"), StatusKind::Error);
    }
}

void PredictionAccountDialog::on_clear_kalshi() {
    if (QMessageBox::question(this, tr("Clear Kalshi credentials?"),
                              tr("This removes your stored Kalshi API key and private key "
                                 "from this machine.")) != QMessageBox::Yes) {
        return;
    }
    pr::PredictionCredentialStore::clear_kalshi();
    ks_api_key_id_->clear();
    ks_private_key_pem_->clear();
    ks_use_demo_->setChecked(false);
    show_status(ks_status_, tr("Kalshi credentials cleared."), StatusKind::Neutral);
    emit credentials_saved(QStringLiteral("kalshi"));
}

void PredictionAccountDialog::on_load_kalshi_pem() {
    const QString path = QFileDialog::getOpenFileName(this, tr("Select Kalshi private key (PEM)"), QString(),
                                                      tr("PEM files (*.pem *.key);;All files (*)"));
    if (path.isEmpty())
        return;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        show_status(ks_status_, tr("<span style='color:#dc2626'>Could not read %1.</span>").arg(path), StatusKind::Error);
        return;
    }
    const QString content = QString::fromUtf8(f.readAll());
    if (!content.contains(QStringLiteral("BEGIN"))) {
        show_status(ks_status_, tr("<span style='color:#dc2626'>%1 does not look like a PEM file.</span>").arg(path), StatusKind::Error);
        return;
    }
    ks_private_key_pem_->setPlainText(content.trimmed());
    show_status(ks_status_, tr("Loaded PEM from %1.").arg(QFileInfo(path).fileName()), StatusKind::Neutral);
}

} // namespace fincept::screens::polymarket
