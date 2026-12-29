#include "ui/widgets/DataHealthChip.h"

#include "core/HealthMonitor.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"
#include "ui/widgets/HealthFix.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::ui {

namespace {

/// Everything there is to say, above the chip. Closes with a click anywhere else.
QFrame* dhc_details(QWidget* chip) {
    auto* panel = new QFrame(chip, Qt::Popup | Qt::FramelessWindowHint);
    panel->setAttribute(Qt::WA_DeleteOnClose);
    panel->setObjectName(QStringLiteral("dataHealthPanel"));
    panel->setAccessibleName(DataHealthChip::tr("State of the data"));
    panel->setStyleSheet(QString("QFrame#dataHealthPanel{background:%1;border:1px solid %2;}"
                                 "QLabel{background:transparent;color:%3;}"
                                 "QLabel#dhTitle{color:%4;font-weight:700;}"
                                 "QLabel#dhNote{color:%5;font-weight:700;}"
                                 "QPushButton{background:%6;color:%5;border:1px solid %2;padding:3px 10px;}"
                                 "QPushButton:hover{border-color:%4;}")
                             .arg(colors::BG_SURFACE(), colors::BORDER_MED(), colors::TEXT_SECONDARY(),
                                  colors::WARNING(), colors::TEXT_PRIMARY(), colors::BG_RAISED()));
    auto* vl = new QVBoxLayout(panel);
    vl->setContentsMargins(14, 10, 14, 12);
    vl->setSpacing(4);
    const auto issues = HealthMonitor::instance().issues();
    for (const HealthIssue& issue : issues) {
        if (vl->count() > 0)
            vl->addSpacing(8);
        auto* title = new QLabel(issue.title);
        title->setTextFormat(Qt::PlainText);
        title->setObjectName(issue.level == HealthIssue::Level::Problem ? QStringLiteral("dhTitle")
                                                                        : QStringLiteral("dhNote"));
        vl->addWidget(title);
        auto* detail = new QLabel(issue.detail);
        detail->setTextFormat(Qt::PlainText); // a server's own words are among them
        detail->setWordWrap(true);
        detail->setFixedWidth(metrics::width(380));
        vl->addWidget(detail);
        if (issue.fix == HealthIssue::Fix::None)
            continue;
        auto* fix = new QPushButton(issue.fix_label);
        fix->setAccessibleName(QStringLiteral("%1: %2").arg(issue.title, issue.fix_label));
        QObject::connect(fix, &QPushButton::clicked, panel, [panel, issue, chip = QPointer<QWidget>(chip)]() {
            panel->close();
            if (chip) // not from inside a pop-up: it may open a dialog
                QTimer::singleShot(0, chip, [issue, chip]() { fix_health_issue(issue, chip); });
        });
        vl->addWidget(fix, 0, Qt::AlignLeft);
    }
    return panel;
}

} // namespace

DataHealthChip::DataHealthChip(QWidget* parent) : QWidget(parent) {
    auto* hl = new QHBoxLayout(this);
    hl->setContentsMargins(10, 0, 10, 0);
    button_ = new QPushButton(this);
    button_->setObjectName(QStringLiteral("dataHealthChip"));
    button_->setFlat(true);
    button_->setCursor(Qt::PointingHandCursor);
    button_->setFocusPolicy(Qt::NoFocus);
    hl->addWidget(button_);

    connect(button_, &QPushButton::clicked, this, &DataHealthChip::open_details);
    connect(&HealthMonitor::instance(), &HealthMonitor::changed, this, &DataHealthChip::refresh);
    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { refresh_theme(); });
    refresh_theme();
    refresh();
}

void DataHealthChip::refresh_theme() {
    setStyleSheet(QString("#dataHealthChip { color:%1; background:transparent; border:none; font-weight:700; "
                          "letter-spacing:1px; } #dataHealthChip:hover { text-decoration:underline; }")
                      .arg(colors::WARNING()));
}

void DataHealthChip::refresh() {
    const auto& issues = HealthMonitor::instance().issues();
    const auto problems = std::count_if(issues.cbegin(), issues.cend(),
                                        [](const HealthIssue& i) { return i.level == HealthIssue::Level::Problem; });
    setVisible(problems > 0);
    if (problems == 0)
        return;
    const HealthIssue& first = issues.first();
    button_->setText(problems == 1
                         ? first.title.toUpper()
                         : tr("%1 (+%2)", "first problem, how many more").arg(first.title.toUpper()).arg(problems - 1));
    button_->setToolTip(first.detail);
    button_->setAccessibleName(tr("State of the data: %1").arg(first.title));
}

void DataHealthChip::open_details() {
    QFrame* panel = dhc_details(this);
    panel->adjustSize();
    const QRect room = screen()->availableGeometry();
    const QPoint corner = mapToGlobal(QPoint(0, 0)) - QPoint(0, panel->height());
    panel->move(std::clamp(corner.x(), room.left(), std::max(room.left(), room.right() + 1 - panel->width())),
                std::clamp(corner.y(), room.top(), std::max(room.top(), room.bottom() + 1 - panel->height())));
    panel->show();
}

void DataHealthChip::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        refresh();
    QWidget::changeEvent(e);
}

} // namespace fincept::ui
