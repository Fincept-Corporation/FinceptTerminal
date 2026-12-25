#include "screens/auth/LoginScreen.h"

#include "auth/AuthManager.h"
#include "auth/AuthTypes.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/EnterprisePromo.h"
#include "ui/widgets/LanguageSwitcher.h"
#include "ui/widgets/VersionLabel.h"
#include "ui/widgets/MnemonicText.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace fincept::screens {

// ── Obsidian Design System Styles ────────────────────────────────────────────

static QString card_style() {
    return QString("background: %1; border: 1px solid %2;").arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

static QString input_style() {
    return QString("QLineEdit {"
                   "  background: %1; color: %2;"
                   "  border: 1px solid %3;"
                   "  padding: 6px 10px; font-size: " + fincept::ui::fonts::px(1) + "px;"
                   "  selection-background-color: %4; selection-color: %5;"
                   "}"
                   "QLineEdit:focus { border: 1px solid %6; }"
                   "QLineEdit::placeholder { color: %7; }")
        .arg(ui::colors::BG_SURFACE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::AMBER(),
             ui::colors::TEXT_ON_ACCENT(), ui::colors::BORDER_BRIGHT(), ui::colors::TEXT_DIM());
}

static QString btn_primary() {
    return QString("QPushButton {"
                   "  background: %7; color: %1;"
                   "  border: 1px solid %2;"
                   "  padding: 0 16px; font-size: " + fincept::ui::fonts::px(0) + "px; font-weight: 700;"
                   "}"
                   "QPushButton:hover { background: %1; color: %3; }"
                   "QPushButton:disabled { color: %4; background: %5; border-color: %6; }")
        .arg(ui::colors::AMBER(), ui::colors::AMBER_DIM(), ui::colors::TEXT_ON_ACCENT(), ui::colors::TEXT_TERTIARY(),
             ui::colors::BG_RAISED(), ui::colors::BORDER_DIM(), ui::colors::ACCENT_BG());
}

// White "Continue with Google" button, matching Google's own sign-in button
// (white surface, dark text, hairline border). Google's brand guidelines fix
// these colours, so they stay the same in the dark and the light theme.
static QString btn_google() {
    return QString("QPushButton {"
                   "  background: #ffffff; color: #3c4043;"
                   "  border: 1px solid #dadce0; border-radius: 2px;"
                   "  padding: 0 16px; font-size: " + fincept::ui::fonts::px(0) + "px; font-weight: 700;"
                   "}"
                   "QPushButton:hover { background: #f5f6f7; border-color: #c6c8ca; }"
                   "QPushButton:disabled { background: %1; color: %2; border-color: %3; }")
        .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_TERTIARY(), ui::colors::BORDER_DIM());
}

// Render the multi-colour Google "G" with QPainter (no QtSvg / asset dependency).
// The four colours are Google's brand mark and do not follow the theme.
// Super-sampled 2× for crisp edges on both retina and non-retina displays.
static QPixmap google_g_pixmap(int logical_px) {
    constexpr qreal dpr = 2.0;
    const qreal s = logical_px * dpr;
    QPixmap pm(static_cast<int>(s), static_cast<int>(s));
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor blue(0x42, 0x85, 0xF4), red(0xEA, 0x43, 0x35), yellow(0xFB, 0xBC, 0x05), green(0x34, 0xA8, 0x53);
    const qreal w = s * 0.22; // ring thickness
    const qreal margin = w / 2.0 + s * 0.04;
    const QRectF ring(margin, margin, s - 2 * margin, s - 2 * margin);

    QPen pen;
    pen.setWidthF(w);
    pen.setCapStyle(Qt::FlatCap);
    auto arc = [&](const QColor& c, int start_deg, int span_deg) {
        pen.setColor(c);
        p.setPen(pen);
        p.drawArc(ring, start_deg * 16, span_deg * 16); // Qt angles: 0°=east, CCW positive
    };
    arc(blue, -20, 110);  // right → top
    arc(red, 90, 60);     // top → upper-left
    arc(yellow, 150, 70); // upper-left → lower-left
    arc(green, 220, 90);  // lower-left → bottom (gap 310°–340° = the G's mouth)

    // Blue crossbar (the "tongue") — from centre to the right inner edge at mid-height.
    p.setPen(Qt::NoPen);
    p.setBrush(blue);
    const qreal cy = s / 2.0;
    p.drawRect(QRectF(s / 2.0, cy - w / 2.0, ring.right() - s / 2.0, w));

    p.end();
    pm.setDevicePixelRatio(dpr);
    return pm;
}

static QString btn_standard() {
    return QString("QPushButton {"
                   "  background: %1; color: %2;"
                   "  border: 1px solid %3;"
                   "  padding: 0 12px; font-size: " + fincept::ui::fonts::px(0) + "px; font-weight: 700;"
                   "}"
                   "QPushButton:hover { color: %4; background: %5; }")
        .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_SECONDARY(), ui::colors::BORDER_DIM(),
             ui::colors::TEXT_PRIMARY(), ui::colors::BG_HOVER());
}

static QString btn_danger() {
    return QString("QPushButton {"
                   "  background: %6; color: %1;"
                   "  border: 1px solid %7;"
                   "  padding: 0 16px; font-size: " + fincept::ui::fonts::px(0) + "px; font-weight: 700;"
                   "}"
                   "QPushButton:hover { background: %1; color: %2; }"
                   "QPushButton:disabled { color: %3; background: %4; border-color: %5; }")
        .arg(ui::colors::NEGATIVE(), ui::colors::TEXT_ON_ACCENT(), ui::colors::TEXT_TERTIARY(), ui::colors::BG_RAISED(),
             ui::colors::BORDER_DIM(), ui::colors::NEGATIVE_BG(), ui::colors::NEGATIVE_DIM());
}

static QString link_style() {
    return QString("QPushButton {"
                   "  color: %1; background: transparent; border: none;"
                   "  font-size: " + fincept::ui::fonts::px(-1) + "px; font-weight: 400;"
                   "}"
                   "QPushButton:hover { color: %2; }")
        .arg(ui::colors::TEXT_SECONDARY(), ui::colors::TEXT_PRIMARY());
}

static QString label_style() {
    return QString("color: %1; font-size: " + fincept::ui::fonts::px(-1) + "px; font-weight: 700;"
                   "background: transparent; letter-spacing: 0.5px;")
        .arg(ui::colors::TEXT_SECONDARY());
}

static QString muted_style() {
    return QString("color: %1; font-size: " + fincept::ui::fonts::px(-1) + "px; background: transparent;")
        .arg(ui::colors::TEXT_TERTIARY());
}

static QFrame* make_separator() {
    auto* sep = new QFrame;
    sep->setFixedHeight(1);
    sep->setStyleSheet(QString("background: %1; border: none;").arg(ui::colors::BORDER_DIM()));
    return sep;
}

// ── Constructor ──────────────────────────────────────────────────────────────

LoginScreen::LoginScreen(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);

    // Top-right language picker — available before login so users can change
    // the UI language without authenticating. Posts QEvent::LanguageChange
    // app-wide, which retranslates this screen via changeEvent below.
    auto* top_row = new QHBoxLayout;
    top_row->setContentsMargins(20, 20, 20, 0);
    top_row->addWidget(ui::make_version_label(this));
    top_row->addStretch();
    top_row->addWidget(new ui::LanguageSwitcher(this));
    root->addLayout(top_row);

    auto* overlay = new QVBoxLayout;
    overlay->setAlignment(Qt::AlignCenter);
    root->addLayout(overlay, 1);

    pages_ = new QStackedWidget;
    pages_->setMinimumWidth(480);
    pages_->setMaximumWidth(620);
    pages_->setStyleSheet("background: transparent;");

    build_login_page();
    build_mfa_page();
    build_conflict_page();

    overlay->addWidget(pages_, 0, Qt::AlignCenter);

    retranslateUi();

    auto& auth = auth::AuthManager::instance();
    connect(&auth, &auth::AuthManager::login_succeeded, this, &LoginScreen::on_login_succeeded);
    connect(&auth, &auth::AuthManager::login_failed, this, &LoginScreen::on_login_failed);
    connect(&auth, &auth::AuthManager::login_unverified, this, &LoginScreen::on_login_unverified);
    connect(&auth, &auth::AuthManager::login_mfa_required, this, &LoginScreen::on_mfa_required);
    connect(&auth, &auth::AuthManager::login_active_session, this, &LoginScreen::on_active_session);
    connect(&auth, &auth::AuthManager::mfa_verified, this, &LoginScreen::on_mfa_verified);
    connect(&auth, &auth::AuthManager::mfa_failed, this, &LoginScreen::on_mfa_failed);
    // AuthManager can end a login attempt without emitting login_succeeded /
    // login_failed: when the post-login profile fetch is rejected (401) it
    // clears the session and only announces auth_state_changed. Without this
    // the form would sit on "SIGNING IN..." with every control disabled.
    connect(&auth, &auth::AuthManager::auth_state_changed, this, [this]() {
        if (!login_btn_ || login_btn_->isEnabled())
            return; // no sign-in in flight
        if (auth::AuthManager::instance().is_authenticated())
            return; // success path — on_login_succeeded() resets the form
        set_loading(false);
        for (auto* b : conflict_page_->findChildren<QPushButton*>())
            b->setEnabled(true);
        const QString msg = tr("Sign-in could not be completed. Please try again.");
        if (pages_->currentIndex() == 2)
            conflict_msg_->setText(msg);
        else
            show_error(msg);
    });
    connect(&auth, &auth::AuthManager::logged_out, this, [this]() {
        if (email_input_)
            email_input_->clear();
        if (password_input_) {
            password_input_->clear();
            password_input_->setEchoMode(QLineEdit::Password);
        }
        if (mfa_input_)
            mfa_input_->clear();
        clear_error();
        if (mfa_error_)
            mfa_error_->hide();
        if (pages_)
            pages_->setCurrentIndex(0);
    });
}

// ── Background Paint ─────────────────────────────────────────────────────────

void LoginScreen::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);

    // Spontaneous hides come from the window manager (minimise, workspace
    // switch, lock). The user has not left the form — wiping their half-typed
    // password there would be hostile. Only wipe on a real in-app navigation.
    if (event && event->spontaneous())
        return;

    // The screen lives in a QStackedWidget for the whole session, so without
    // this the email/password/MFA code stay resident in the line edits (and
    // are re-shown verbatim on the next logout → login cycle).
    if (email_input_)
        email_input_->clear();
    if (password_input_) {
        password_input_->clear();
        password_input_->setEchoMode(QLineEdit::Password);
    }
    if (mfa_input_)
        mfa_input_->clear();
    if (show_pw_btn_)
        show_pw_btn_->setText(tr("SHOW"));
    clear_error();
    if (mfa_error_)
        mfa_error_->hide();
    if (pages_)
        pages_->setCurrentIndex(0);
}

void LoginScreen::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange) {
        retranslateUi();
    }
    QWidget::changeEvent(event);
}

void LoginScreen::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.fillRect(rect(), QColor(ui::colors::BG_BASE()));

    p.setPen(QPen(QColor(ui::colors::BG_RAISED()), 1));
    const int step = 24;
    for (int x = 0; x < width(); x += step)
        p.drawLine(x, 0, x, height());
    for (int y = 0; y < height(); y += step)
        p.drawLine(0, y, width(), y);

    int cx = width() / 2;
    int cy = height() / 2;
    p.setPen(QPen(QColor(ui::colors::BORDER_DIM()), 1));
    p.drawLine(cx - 60, cy, cx + 60, cy);
    p.drawLine(cx, cy - 60, cx, cy + 60);
}

// ── Login Page ───────────────────────────────────────────────────────────────

void LoginScreen::build_login_page() {
    auto* page = new QWidget(this);
    page->setStyleSheet(card_style());

    auto* vl = new QVBoxLayout(page);
    vl->setContentsMargins(28, 22, 28, 22);
    vl->setSpacing(10);

    // Header bar
    auto* header = new QWidget(this);
    header->setFixedHeight(38);
    header->setStyleSheet(QString("background: %1; border: none;").arg(ui::colors::BG_RAISED()));
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(14, 0, 14, 0);

    login_title_ = new QLabel;
    login_title_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(0) + "px; font-weight: 700;"
                                        "background: transparent; letter-spacing: 1px;")
                                    .arg(ui::colors::AMBER()));
    hl->addWidget(login_title_);
    hl->addStretch();

    // Brand mark — not translated.
    auto* brand = new QLabel(QStringLiteral("FINCEPT"));
    brand->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-2) + "px; font-weight: 700;"
                                 "background: transparent; letter-spacing: 0.5px;")
                             .arg(ui::colors::TEXT_SECONDARY()));
    hl->addWidget(brand);
    vl->addWidget(header);

    login_subtitle_ = new QLabel;
    login_subtitle_->setStyleSheet(muted_style());
    vl->addWidget(login_subtitle_);

    vl->addWidget(make_separator());

    // Email
    email_lbl_ = new QLabel;
    email_lbl_->setStyleSheet(label_style());
    vl->addWidget(email_lbl_);

    email_input_ = new QLineEdit;
    email_input_->setMinimumHeight(34);
    email_input_->setStyleSheet(input_style());
    vl->addWidget(email_input_);

    // Password
    pw_lbl_ = new QLabel;
    pw_lbl_->setStyleSheet(label_style());
    vl->addWidget(pw_lbl_);

    auto* pw_row = new QWidget(this);
    pw_row->setStyleSheet("background: transparent;");
    auto* prl = new QHBoxLayout(pw_row);
    prl->setContentsMargins(0, 0, 0, 0);
    prl->setSpacing(4);

    password_input_ = new QLineEdit;
    password_input_->setEchoMode(QLineEdit::Password);
    password_input_->setProperty("fincept_secret", true); // stays unreadable to agents after "SHOW"
    password_input_->setMinimumHeight(34);
    password_input_->setStyleSheet(input_style());
    prl->addWidget(password_input_);

    show_pw_btn_ = new QPushButton;
    // At least 58x34; wider for a larger font, and as tall as the password field.
    show_pw_btn_->setMinimumSize(58, 34);
    show_pw_btn_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    show_pw_btn_->setStyleSheet(btn_standard());
    connect(show_pw_btn_, &QPushButton::clicked, this, [this]() {
        bool hidden = password_input_->echoMode() == QLineEdit::Password;
        password_input_->setEchoMode(hidden ? QLineEdit::Normal : QLineEdit::Password);
        show_pw_btn_->setText(hidden ? tr("HIDE") : tr("SHOW"));
    });
    prl->addWidget(show_pw_btn_);
    vl->addWidget(pw_row);

    // Error
    error_label_ = new QLabel;
    error_label_->setWordWrap(true);
    error_label_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-1) + "px;"
                                        "background: %2;"
                                        "border: 1px solid %3; padding: 6px 8px;")
                                    .arg(ui::colors::NEGATIVE(), ui::colors::NEGATIVE_BG(), ui::colors::NEGATIVE_DIM()));
    error_label_->hide();
    vl->addWidget(error_label_);

    // Buttons
    auto* btn_row = new QWidget(this);
    btn_row->setStyleSheet("background: transparent;");
    auto* brl = new QHBoxLayout(btn_row);
    brl->setContentsMargins(0, 0, 0, 0);

    forgot_btn_ = new QPushButton;
    forgot_btn_->setStyleSheet(link_style());
    connect(forgot_btn_, &QPushButton::clicked, this, &LoginScreen::navigate_forgot_password);
    brl->addWidget(forgot_btn_);
    brl->addStretch();

    login_btn_ = new QPushButton;
    login_btn_->setMinimumHeight(32);
    login_btn_->setStyleSheet(btn_primary());
    connect(login_btn_, &QPushButton::clicked, this, &LoginScreen::on_login);
    brl->addWidget(login_btn_);
    vl->addWidget(btn_row);

    // ── "or" divider + Google sign-in ───────────────────────────────────────
    or_lbl_ = new QLabel;
    or_lbl_->setAlignment(Qt::AlignCenter);
    or_lbl_->setStyleSheet(muted_style());
    vl->addWidget(or_lbl_);

    google_btn_ = new QPushButton;
    google_btn_->setMinimumHeight(38);
    google_btn_->setStyleSheet(btn_google());
    google_btn_->setIcon(QIcon(google_g_pixmap(18)));
    google_btn_->setIconSize(QSize(18, 18));
    google_btn_->setCursor(Qt::PointingHandCursor);
    connect(google_btn_, &QPushButton::clicked, this, [this]() {
        if (google_waiting_) {
            // The website never calls the app back when the tab is closed, the
            // user cancels at Google or the sign-in fails there — without this
            // the form sat on "waiting" for the full five-minute timeout.
            if (!auth::AuthManager::instance().cancel_google_login()) {
                // The code has already arrived and is being redeemed.
                google_btn_->setEnabled(false);
                google_btn_->setText(tr("SIGNING IN…"));
            }
            return;
        }
        clear_error();
        set_google_waiting(true);
        auth::AuthManager::instance().login_with_google();
    });
    vl->addWidget(google_btn_);

    vl->addWidget(make_separator());

    // Register link
    auto* reg_row = new QWidget(this);
    reg_row->setStyleSheet("background: transparent;");
    auto* rrl = new QHBoxLayout(reg_row);
    rrl->setContentsMargins(0, 0, 0, 0);
    rrl->setAlignment(Qt::AlignCenter);

    no_account_lbl_ = new QLabel;
    no_account_lbl_->setStyleSheet(muted_style());
    rrl->addWidget(no_account_lbl_);

    signup_btn_ = new QPushButton;
    signup_btn_->setStyleSheet(QString("QPushButton { color: %1; background: transparent; border: none;"
                                       "  font-size: " + fincept::ui::fonts::px(-1) + "px; font-weight: 700;"
                                       "  }"
                                       "QPushButton:hover { color: %2; }")
                                   .arg(ui::colors::AMBER(), ui::colors::TEXT_PRIMARY()));
    connect(signup_btn_, &QPushButton::clicked, this, &LoginScreen::navigate_register);
    rrl->addWidget(signup_btn_);
    vl->addWidget(reg_row);

    // Enterprise customers sometimes try their Enterprise login here. Point
    // them at the right product instead of a failed sign-in. Text is set in
    // retranslateUi().
    auto* ent_hint = ui::enterprise::make_mention_label(page);
    ent_hint->setObjectName("loginEnterpriseHint");
    ent_hint->setAlignment(Qt::AlignCenter);
    vl->addWidget(ent_hint);

    connect(password_input_, &QLineEdit::returnPressed, this, &LoginScreen::on_login);
    connect(email_input_, &QLineEdit::returnPressed, this, [this]() { password_input_->setFocus(); });

    // ── Accessibility + keyboard order ───────────────────────────────────────
    // Screen readers announce the accessible name; without it every field here
    // is read as an anonymous "text edit". Tab order is set explicitly because
    // the show/hide button sits inside a nested row widget, which otherwise
    // puts it before the password field in the focus chain.
    email_input_->setAccessibleName(tr("Email address"));
    email_input_->setAccessibleDescription(tr("The email address of your Fincept account"));
    password_input_->setAccessibleName(tr("Password"));
    show_pw_btn_->setAccessibleName(tr("Show or hide password"));
    login_btn_->setAccessibleName(tr("Sign in"));
    forgot_btn_->setAccessibleName(tr("Forgot password"));
    google_btn_->setAccessibleName(tr("Continue with Google"));
    signup_btn_->setAccessibleName(tr("Create an account"));
    error_label_->setAccessibleName(tr("Sign-in error"));

    setTabOrder(email_input_, password_input_);
    setTabOrder(password_input_, show_pw_btn_);
    setTabOrder(show_pw_btn_, login_btn_);
    setTabOrder(login_btn_, forgot_btn_);
    setTabOrder(forgot_btn_, google_btn_);
    setTabOrder(google_btn_, signup_btn_);

    pages_->addWidget(page);
}

// ── MFA Page ─────────────────────────────────────────────────────────────────

void LoginScreen::build_mfa_page() {
    mfa_page_ = new QWidget(this);
    mfa_page_->setStyleSheet(card_style());

    auto* vl = new QVBoxLayout(mfa_page_);
    vl->setContentsMargins(28, 22, 28, 22);
    vl->setSpacing(10);

    auto* header = new QWidget(this);
    header->setFixedHeight(38);
    header->setStyleSheet(QString("background: %1; border: none;").arg(ui::colors::BG_RAISED()));
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(14, 0, 14, 0);

    mfa_title_ = new QLabel;
    mfa_title_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(0) + "px; font-weight: 700;"
                                      "background: transparent; letter-spacing: 1px;")
                                  .arg(ui::colors::AMBER()));
    hl->addWidget(mfa_title_);
    hl->addStretch();

    mfa_indicator_ = new QLabel;
    mfa_indicator_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-2) + "px; font-weight: 700;"
                                          "background: transparent; letter-spacing: 0.5px;")
                                      .arg(ui::colors::POSITIVE()));
    hl->addWidget(mfa_indicator_);
    vl->addWidget(header);

    mfa_sub_ = new QLabel;
    mfa_sub_->setWordWrap(true);
    mfa_sub_->setStyleSheet(muted_style());
    vl->addWidget(mfa_sub_);

    vl->addWidget(make_separator());

    mfa_code_lbl_ = new QLabel;
    mfa_code_lbl_->setStyleSheet(label_style());
    vl->addWidget(mfa_code_lbl_);

    mfa_input_ = new QLineEdit;
    mfa_input_->setPlaceholderText(QStringLiteral("000000"));
    mfa_input_->setMaxLength(6);
    mfa_input_->setAlignment(Qt::AlignCenter);
    mfa_input_->setMinimumHeight(40);
    mfa_input_->setStyleSheet(QString("QLineEdit {"
                                      "  background: %1; color: %2;"
                                      "  border: 1px solid %3;"
                                      "  font-size: " + fincept::ui::fonts::px(6) + "px; letter-spacing: 10px;"
                                      "  selection-background-color: %4; selection-color: %5;"
                                      "}"
                                      "QLineEdit:focus { border: 1px solid %6; }")
                                  .arg(ui::colors::BG_SURFACE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(),
                                       ui::colors::AMBER(), ui::colors::TEXT_ON_ACCENT(), ui::colors::BORDER_BRIGHT()));
    vl->addWidget(mfa_input_);

    mfa_error_ = new QLabel;
    mfa_error_->setWordWrap(true);
    mfa_error_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-1) + "px;"
                                      "background: %2;"
                                      "border: 1px solid %3; padding: 6px 8px;")
                                  .arg(ui::colors::NEGATIVE(), ui::colors::NEGATIVE_BG(), ui::colors::NEGATIVE_DIM()));
    mfa_error_->hide();
    vl->addWidget(mfa_error_);

    mfa_verify_btn_ = new QPushButton;
    mfa_verify_btn_->setMinimumHeight(32);
    mfa_verify_btn_->setStyleSheet(btn_primary());
    connect(mfa_verify_btn_, &QPushButton::clicked, this, &LoginScreen::on_mfa_verify);
    vl->addWidget(mfa_verify_btn_);

    mfa_back_btn_ = new QPushButton;
    mfa_back_btn_->setStyleSheet(link_style());
    connect(mfa_back_btn_, &QPushButton::clicked, this, [this]() { pages_->setCurrentIndex(0); });
    vl->addWidget(mfa_back_btn_, 0, Qt::AlignCenter);

    vl->addStretch();
    connect(mfa_input_, &QLineEdit::returnPressed, this, &LoginScreen::on_mfa_verify);

    // Deliberately no digits-only validator: some accounts use alphanumeric
    // recovery codes on this same field. The hint helps soft keyboards without
    // rejecting those.
    mfa_input_->setInputMethodHints(Qt::ImhSensitiveData | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    mfa_input_->setAccessibleName(tr("Two-factor verification code"));
    mfa_verify_btn_->setAccessibleName(tr("Verify code"));
    mfa_back_btn_->setAccessibleName(tr("Back to sign in"));
    mfa_error_->setAccessibleName(tr("Verification error"));
    setTabOrder(mfa_input_, mfa_verify_btn_);
    setTabOrder(mfa_verify_btn_, mfa_back_btn_);

    pages_->addWidget(mfa_page_);
}

// ── Conflict Page ────────────────────────────────────────────────────────────

void LoginScreen::build_conflict_page() {
    conflict_page_ = new QWidget(this);
    conflict_page_->setStyleSheet(card_style());

    auto* vl = new QVBoxLayout(conflict_page_);
    vl->setContentsMargins(28, 22, 28, 22);
    vl->setSpacing(10);

    auto* header = new QWidget(this);
    header->setFixedHeight(38);
    header->setStyleSheet(QString("background: %1; border: none;").arg(ui::colors::BG_RAISED()));
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(14, 0, 14, 0);

    conflict_title_ = new QLabel;
    conflict_title_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(0) + "px; font-weight: 700;"
                                           "background: transparent; letter-spacing: 1px;")
                                       .arg(ui::colors::WARNING()));
    hl->addWidget(conflict_title_);
    hl->addStretch();

    conflict_warning_lbl_ = new QLabel;
    conflict_warning_lbl_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-2) + "px; font-weight: 700;"
                                                 "background: transparent; letter-spacing: 0.5px;")
                                             .arg(ui::colors::WARNING()));
    hl->addWidget(conflict_warning_lbl_);
    vl->addWidget(header);

    conflict_msg_ = new QLabel;
    conflict_msg_->setWordWrap(true);
    conflict_msg_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(0) + "px; background: transparent;")
                                     .arg(ui::colors::TEXT_SECONDARY()));
    vl->addWidget(conflict_msg_);

    vl->addWidget(make_separator());

    force_login_btn_ = new QPushButton;
    force_login_btn_->setMinimumHeight(32);
    force_login_btn_->setStyleSheet(btn_danger());
    connect(force_login_btn_, &QPushButton::clicked, this, &LoginScreen::on_force_login);
    vl->addWidget(force_login_btn_);

    cancel_btn_ = new QPushButton;
    cancel_btn_->setMinimumHeight(32);
    cancel_btn_->setStyleSheet(btn_standard());
    connect(cancel_btn_, &QPushButton::clicked, this, [this]() { pages_->setCurrentIndex(0); });
    vl->addWidget(cancel_btn_);

    vl->addStretch();

    force_login_btn_->setAccessibleName(tr("Log out the other session and continue"));
    cancel_btn_->setAccessibleName(tr("Cancel sign in"));
    conflict_msg_->setAccessibleName(tr("Session conflict details"));
    setTabOrder(cancel_btn_, force_login_btn_);

    pages_->addWidget(conflict_page_);
}

// ── Re-translation ───────────────────────────────────────────────────────────

void LoginScreen::retranslateUi() {
    if (login_title_)
        login_title_->setText(tr("SIGN IN"));
    if (login_subtitle_)
        login_subtitle_->setText(tr("Access your terminal account"));
    if (email_lbl_)
        email_lbl_->setText(tr("EMAIL"));
    if (pw_lbl_)
        pw_lbl_->setText(tr("PASSWORD"));
    if (email_input_)
        email_input_->setPlaceholderText(tr("user@domain.com"));
    if (password_input_)
        password_input_->setPlaceholderText(tr("enter password"));
    if (show_pw_btn_) {
        // Preserve current visibility state when re-translating.
        const bool showing = password_input_ && password_input_->echoMode() != QLineEdit::Password;
        show_pw_btn_->setText(showing ? tr("HIDE") : tr("SHOW"));
    }
    if (forgot_btn_)
        forgot_btn_->setText(tr("FORGOT PASSWORD?"));
    if (login_btn_)
        login_btn_->setText(tr("  SIGN IN  "));
    if (or_lbl_)
        or_lbl_->setText(tr("or"));
    if (google_btn_)
        google_btn_->setText(google_waiting_ ? tr("CANCEL GOOGLE SIGN-IN") : tr("CONTINUE WITH GOOGLE"));
    if (no_account_lbl_)
        no_account_lbl_->setText(tr("No account?"));
    if (signup_btn_)
        signup_btn_->setText(tr("SIGN UP"));
    if (auto* ent_hint = findChild<QLabel*>(QStringLiteral("loginEnterpriseHint")))
        ui::enterprise::set_mention_text(
            ent_hint, tr("Enterprise customer? Enterprise has its own sign-in and installer"),
            tr("finceptterminal.ai/enterprise ↗"),
            ui::enterprise::url_with_ref(ui::enterprise::site_url(), QStringLiteral("login")));

    if (mfa_title_)
        mfa_title_->setText(tr("TWO-FACTOR AUTH"));
    if (mfa_indicator_)
        mfa_indicator_->setText(tr("SECURE"));
    if (mfa_sub_)
        mfa_sub_->setText(tr("Enter the 6-digit code from your authenticator"));
    if (mfa_code_lbl_)
        mfa_code_lbl_->setText(tr("VERIFICATION CODE"));
    if (mfa_verify_btn_)
        mfa_verify_btn_->setText(tr("  VERIFY  "));
    if (mfa_back_btn_)
        mfa_back_btn_->setText(tr("BACK TO LOGIN"));

    if (conflict_title_)
        conflict_title_->setText(tr("SESSION CONFLICT"));
    if (conflict_warning_lbl_)
        conflict_warning_lbl_->setText(tr("WARNING"));
    if (force_login_btn_)
        force_login_btn_->setText(fincept::ui::literal_ampersands(tr("  LOG OUT OTHER SESSION & CONTINUE  ")));
    if (cancel_btn_)
        cancel_btn_->setText(tr("  CANCEL  "));
}

// ── Actions ──────────────────────────────────────────────────────────────────

void LoginScreen::on_login() {
    // Enter on the email/password fields and the button all land here; ignore a
    // second submit while the first request is still in flight.
    if (!login_btn_->isEnabled())
        return;

    QString email = email_input_->text().trimmed();
    QString password = password_input_->text();

    // validate_email() returns untranslated English text, so map its two
    // outcomes onto tr() strings here instead of showing v.error verbatim.
    auto v = auth::validate_email(email);
    if (!v.valid) {
        show_error(email.isEmpty() ? tr("Email is required") : tr("Invalid email format"));
        return;
    }
    if (password.isEmpty()) {
        show_error(tr("Please enter your password"));
        return;
    }

    // Falling back to a password while Google sign-in still waits for the
    // browser: drop that wait first, so only one sign-in is in flight. When its
    // code is already being redeemed, that sign-in is finishing — let it.
    if (google_waiting_ && !auth::AuthManager::instance().cancel_google_login())
        return;

    clear_error();
    set_loading(true);
    auth::AuthManager::instance().login(email, password);
}

void LoginScreen::on_mfa_verify() {
    // Enter on the code field fires this even while the button is disabled for
    // an in-flight verification — don't submit the same code twice.
    if (!mfa_verify_btn_->isEnabled())
        return;

    QString code = mfa_input_->text().trimmed();
    if (code.isEmpty()) {
        mfa_error_->setText(tr("Please enter the code"));
        mfa_error_->show();
        return;
    }
    mfa_error_->hide();
    mfa_verify_btn_->setEnabled(false);
    auth::AuthManager::instance().verify_mfa(email_input_->text().trimmed(), code);
}

void LoginScreen::on_force_login() {
    for (auto* b : conflict_page_->findChildren<QPushButton*>())
        b->setEnabled(false);
    // Marks a sign-in as in flight so the auth_state_changed fallback above can
    // release the conflict page if the attempt dies without a login_* signal.
    set_loading(true);
    auth::AuthManager::instance().login(email_input_->text().trimmed(), password_input_->text(), true);
}

// ── Slots ────────────────────────────────────────────────────────────────────

void LoginScreen::on_login_succeeded() {
    set_loading(false);
    set_google_waiting(false);
    if (email_input_)
        email_input_->clear();
    if (password_input_) {
        password_input_->clear();
        password_input_->setEchoMode(QLineEdit::Password);
    }
    if (mfa_input_)
        mfa_input_->clear();
    clear_error();
    if (mfa_error_)
        mfa_error_->hide();
    pages_->setCurrentIndex(0);
    for (auto* b : conflict_page_->findChildren<QPushButton*>())
        b->setEnabled(true);
}

void LoginScreen::on_login_failed(const QString& error) {
    const bool was_google = google_waiting_;
    set_loading(false);
    set_google_waiting(false);
    for (auto* b : conflict_page_->findChildren<QPushButton*>())
        b->setEnabled(true);
    if (pages_->currentIndex() == 2) {
        // Keep the password: the conflict page re-submits it for a retry.
        conflict_msg_->setText(error);
    } else {
        show_error(error);
        // A Google sign-in failed (or was cancelled): a password typed
        // meanwhile was not what got rejected — keep it.
        if (was_google)
            return;
        // Don't leave a rejected password sitting in the field.
        password_input_->clear();
        password_input_->setEchoMode(QLineEdit::Password);
        if (show_pw_btn_)
            show_pw_btn_->setText(tr("SHOW"));
        password_input_->setFocus();
    }
}

void LoginScreen::on_login_unverified(const QString& email, const QString& message) {
    // Every window's login screen hears this; only the one that sent the
    // sign-in (its form is locked while it waits) acts on it.
    const bool mine = login_btn_ && !login_btn_->isEnabled();
    set_loading(false);
    for (auto* b : conflict_page_->findChildren<QPushButton*>())
        b->setEnabled(true);
    if (!mine)
        return;
    // Verification is a 6-digit code, entered on the registration screen's
    // code page — which used to be reachable only by filling in the whole
    // registration form again. Go there; it mails a fresh code.
    if (email.isEmpty()) {
        show_error(message.isEmpty() ? tr("Your account is not verified yet.") : message);
        return;
    }
    clear_error();
    emit navigate_verify_email(email);
}

void LoginScreen::on_mfa_required() {
    set_loading(false);
    mfa_input_->clear();
    mfa_error_->hide();
    pages_->setCurrentIndex(1);
    mfa_input_->setFocus();
}

void LoginScreen::on_active_session(const QString& msg) {
    set_loading(false);
    for (auto* b : conflict_page_->findChildren<QPushButton*>())
        b->setEnabled(true);
    conflict_msg_->setText(msg);
    pages_->setCurrentIndex(2);
}

void LoginScreen::on_mfa_verified() {
    mfa_verify_btn_->setEnabled(true);
}

void LoginScreen::on_mfa_failed(const QString& error) {
    mfa_verify_btn_->setEnabled(true);
    mfa_error_->setText(error);
    mfa_error_->show();
    // A rejected one-time code is useless for a retry — clear it and refocus.
    mfa_input_->clear();
    mfa_input_->setFocus();
}

// ── Helpers ──────────────────────────────────────────────────────────────────

void LoginScreen::show_error(const QString& msg) {
    error_label_->setText(msg);
    error_label_->show();
}

void LoginScreen::clear_error() {
    error_label_->hide();
}

void LoginScreen::set_loading(bool loading) {
    login_btn_->setEnabled(!loading);
    email_input_->setEnabled(!loading);
    password_input_->setEnabled(!loading);
    // Navigating away mid-request hides this screen, which wipes the fields
    // (hideEvent) while the reply is still in flight — lock the exits too
    // (a Google sign-in waiting for the browser keeps them locked as well).
    if (forgot_btn_)
        forgot_btn_->setEnabled(!loading && !google_waiting_);
    if (signup_btn_)
        signup_btn_->setEnabled(!loading && !google_waiting_);
    login_btn_->setText(loading ? tr("  SIGNING IN...  ") : tr("  SIGN IN  "));
    // A password sign-in in flight: no Google sign-in on top of it. (Google
    // sign-in itself does not use this state — see set_google_waiting().)
    if (google_btn_ && !google_waiting_)
        google_btn_->setEnabled(!loading);
}

void LoginScreen::set_google_waiting(bool waiting) {
    google_waiting_ = waiting;
    if (google_btn_) {
        google_btn_->setEnabled(true);
        google_btn_->setText(waiting ? tr("CANCEL GOOGLE SIGN-IN") : tr("CONTINUE WITH GOOGLE"));
    }
    // Email / password stay usable as a fallback while the browser is out.
    // Leaving the screen would wipe the form (hideEvent) with the browser round
    // trip still open, so those exits wait for the cancel button.
    if (forgot_btn_)
        forgot_btn_->setEnabled(!waiting);
    if (signup_btn_)
        signup_btn_->setEnabled(!waiting);
}

} // namespace fincept::screens
