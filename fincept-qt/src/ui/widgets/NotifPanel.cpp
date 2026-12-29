#include "ui/widgets/NotifPanel.h"

#include "core/agent/AgentRiskMarkers.h"
#include "services/notifications/NotificationService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/notifications/PopupQueue.h" // popup_excerpt
#include "ui/theme/Theme.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::ui {

using fincept::notifications::DeliveryState;
using fincept::notifications::NotificationDelivery;
using fincept::notifications::NotificationRecord;
using fincept::notifications::NotificationService;
using fincept::notifications::NotifLevel;

namespace {

constexpr int kNotifPanelWidth = 420; ///< at the default font size, like the height
constexpr int kNotifPanelHeight = 440;
/// Shown at once; the rest on request.
constexpr int kNotifPanelFirstRows = 50;
constexpr int kNotifPanelTextLines = 12;
constexpr int kNotifPanelTextChars = 1000;

QString notif_panel_level(NotifLevel level) {
    switch (level) {
        case NotifLevel::Warning:
            return QStringLiteral("warning");
        case NotifLevel::Alert:
            return QStringLiteral("alert");
        case NotifLevel::Critical:
            return QStringLiteral("critical");
        case NotifLevel::Info:
            break;
    }
    return QStringLiteral("info");
}

/// The time, with the date in front when it is not today.
QString notif_panel_time(const QDateTime& at) {
    const bool today =
        formatting::to_display_zone(at).date() == formatting::to_display_zone(QDateTime::currentDateTime()).date();
    return today ? formatting::time(at) : formatting::date_time(at, formatting::DateStyle::Short);
}

/// "Slack: waiting for the next attempt at 14:35. Last answer: timed out"
QString notif_panel_delivery(const NotificationDelivery& d) {
    QString text;
    if (d.state == DeliveryState::Pending) {
        text = d.next_attempt_at.isValid() ? NotifPanel::tr("%1: not delivered yet, next attempt at %2")
                                                 .arg(d.provider_name, notif_panel_time(d.next_attempt_at))
                                           : NotifPanel::tr("%1: being sent").arg(d.provider_name);
    } else if (d.attempts > 1) {
        text =
            NotifPanel::tr("%1: not delivered, given up after %n attempts", nullptr, d.attempts).arg(d.provider_name);
    } else {
        text = NotifPanel::tr("%1: not delivered").arg(d.provider_name);
    }
    return d.reason.isEmpty() ? text : NotifPanel::tr("%1. Reason: %2").arg(text, d.reason);
}

QLabel* notif_panel_label(QWidget* parent, const char* name, const QString& text) {
    auto* label = new QLabel(parent);
    label->setObjectName(QLatin1String(name));
    label->setTextFormat(Qt::PlainText); // titles and texts can come from the web
    label->setWordWrap(true);
    label->setText(text);
    return label;
}

/// One notification. A click marks it as read.
class NotifPanelRow : public QFrame {
  public:
    NotifPanelRow(const NotificationRecord& record, QWidget* parent) : QFrame(parent), id_(record.id) {
        setObjectName(QStringLiteral("notifRow"));
        setProperty("unread", !record.read);
        setProperty("level", notif_panel_level(record.request.level));
        setAccessibleName(record.request.title);

        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(12, 8, 12, 8);
        row->setSpacing(8);
        auto* dot = notif_panel_label(this, "notifRowDot", QStringLiteral("●"));
        dot->setWordWrap(false);
        row->addWidget(dot, 0, Qt::AlignTop);

        auto* texts = new QVBoxLayout;
        texts->setSpacing(2);
        auto* head = new QHBoxLayout;
        head->setSpacing(8);
        head->addWidget(notif_panel_label(this, "notifRowTitle", record.request.title), 1);
        auto* time = notif_panel_label(this, "notifRowTime", notif_panel_time(record.received_at));
        time->setWordWrap(false);
        time->setToolTip(formatting::date_time(record.received_at, formatting::DateStyle::Long, true));
        head->addWidget(time, 0, Qt::AlignTop);
        texts->addLayout(head);

        const QString shown = popup_excerpt(record.request.message, kNotifPanelTextLines, kNotifPanelTextChars);
        if (!shown.isEmpty()) {
            auto* text = notif_panel_label(this, "notifRowText", shown);
            if (shown != record.request.message.trimmed())
                text->setToolTip(record.request.message);
            texts->addWidget(text);
        }

        QStringList delivered;
        for (const NotificationDelivery& d : record.deliveries) {
            if (d.state == DeliveryState::Delivered)
                delivered << d.provider_name;
        }
        if (!delivered.isEmpty())
            texts->addWidget(
                notif_panel_label(this, "notifRowDelivered",
                                  NotifPanel::tr("Delivered to %1").arg(delivered.join(QStringLiteral(", ")))));
        for (const NotificationDelivery& d : record.deliveries) {
            if (d.state != DeliveryState::Delivered)
                texts->addWidget(
                    notif_panel_label(this, d.state == DeliveryState::Failed ? "notifRowFailed" : "notifRowPending",
                                      notif_panel_delivery(d)));
        }
        row->addLayout(texts, 1);
    }

  protected:
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint()))
            NotificationService::instance().mark_read(id_);
        QFrame::mouseReleaseEvent(event);
    }

  private:
    int id_ = 0;
};

} // namespace

NotifPanel::NotifPanel(QWidget* parent) : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint) {
    setObjectName(QStringLiteral("notifPanel"));

    auto* vl = new QVBoxLayout(this);
    vl->setContentsMargins(0, 0, 0, 0);
    vl->setSpacing(0);

    auto* header = new QFrame(this);
    header->setObjectName(QStringLiteral("notifPanelHeader"));
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(12, 8, 8, 8);
    hl->setSpacing(4);
    title_lbl_ = new QLabel(header);
    title_lbl_->setObjectName(QStringLiteral("notifPanelTitle"));
    hl->addWidget(title_lbl_);
    hl->addStretch();
    const auto button = [header, hl]() {
        auto* b = new QPushButton(header);
        b->setObjectName(QStringLiteral("notifPanelButton"));
        b->setFlat(true);
        b->setCursor(Qt::PointingHandCursor);
        hl->addWidget(b);
        return b;
    };
    mark_all_btn_ = button();
    connect(mark_all_btn_, &QPushButton::clicked, this, []() { NotificationService::instance().mark_all_read(); });
    clear_btn_ = button();
    clear_btn_->setProperty(core::agent::kAgentRiskProperty, QStringLiteral("delete"));
    connect(clear_btn_, &QPushButton::clicked, this, &NotifPanel::ask_to_clear);
    vl->addWidget(header);

    scroll_ = new QScrollArea(this);
    scroll_->setObjectName(QStringLiteral("notifPanelScroll"));
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    vl->addWidget(scroll_, 1);

    auto& service = NotificationService::instance();
    connect(&service, &NotificationService::notification_received, this, &NotifPanel::rebuild_soon);
    connect(&service, &NotificationService::unread_count_changed, this, &NotifPanel::rebuild_soon);
    connect(&service, &NotificationService::delivery_changed, this, &NotifPanel::rebuild_soon);
    connect(&service, &NotificationService::history_cleared, this, &NotifPanel::rebuild_soon);
    retranslateUi();
}

void NotifPanel::open_at(QWidget* bell) {
    bell_ = bell;
    show_all_ = false;
    refresh_theme();
    rebuild();
    scroll_->verticalScrollBar()->setValue(0);

    const QRect room = bell->screen()->availableGeometry();
    setFixedSize(QSize(metrics::width(kNotifPanelWidth), metrics::width(kNotifPanelHeight)).boundedTo(room.size()));
    const QPoint corner = bell->mapToGlobal(QPoint(bell->width(), 0)) - QPoint(width(), height());
    setScreen(bell->screen());
    move(std::clamp(corner.x(), room.left(), room.right() + 1 - width()),
         std::clamp(corner.y(), room.top(), room.bottom() + 1 - height()));
    show();
    raise();
}

void NotifPanel::rebuild_soon() {
    if (!isVisible() || rebuild_queued_)
        return;
    rebuild_queued_ = true;
    QMetaObject::invokeMethod(
        this,
        [this]() {
            rebuild_queued_ = false;
            if (isVisible())
                rebuild();
        },
        Qt::QueuedConnection);
}

void NotifPanel::rebuild() {
    const auto& service = NotificationService::instance();
    const QVector<NotificationRecord>& history = service.history();
    mark_all_btn_->setEnabled(service.unread_count() > 0);
    clear_btn_->setEnabled(!history.isEmpty());

    auto* list = new QWidget;
    list->setObjectName(QStringLiteral("notifPanelList"));
    auto* rows = new QVBoxLayout(list);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(0);
    if (history.isEmpty()) {
        auto* empty = notif_panel_label(list, "notifPanelEmpty", tr("No notifications"));
        empty->setAlignment(Qt::AlignCenter);
        rows->addWidget(empty);
    }
    const qsizetype shown = show_all_ ? history.size() : std::min<qsizetype>(history.size(), kNotifPanelFirstRows);
    for (qsizetype i = 0; i < shown; ++i)
        rows->addWidget(new NotifPanelRow(history.at(i), list));
    if (shown < history.size()) {
        auto* more = new QPushButton(tr("Show %n older", nullptr, static_cast<int>(history.size() - shown)), list);
        more->setObjectName(QStringLiteral("notifPanelButton"));
        more->setFlat(true);
        more->setCursor(Qt::PointingHandCursor);
        connect(more, &QPushButton::clicked, this, [this]() {
            show_all_ = true;
            rebuild_soon();
        });
        rows->addWidget(more);
    }
    rows->addStretch();

    const int position = scroll_->verticalScrollBar()->value();
    scroll_->setWidget(list); // the old list goes with it
    list->show();
    scroll_->verticalScrollBar()->setValue(position);
}

void NotifPanel::ask_to_clear() {
    QWidget* owner = parentWidget();
    hide(); // a popup keeps the mouse and the keyboard to itself
    const auto answer = QMessageBox::question(
        owner, tr("Clear notifications"),
        tr("Remove all notifications from the list?\n\nThose that are still being sent stay until they are "
           "delivered or given up."),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer == QMessageBox::Yes)
        NotificationService::instance().clear_history();
}

void NotifPanel::mousePressEvent(QMouseEvent* event) {
    // A press outside closes the popup and is then handed to what is under it. On the bell
    // that would open the list again.
    const bool on_bell =
        bell_ && QRect(bell_->mapToGlobal(QPoint(0, 0)), bell_->size()).contains(event->globalPosition().toPoint());
    setAttribute(Qt::WA_NoMouseReplay, on_bell);
    QFrame::mousePressEvent(event);
}

void NotifPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange) {
        retranslateUi();
        rebuild_soon();
    }
    QFrame::changeEvent(event);
}

void NotifPanel::retranslateUi() {
    title_lbl_->setText(tr("NOTIFICATIONS"));
    mark_all_btn_->setText(tr("Mark all read"));
    clear_btn_->setText(tr("Clear…"));
}

void NotifPanel::refresh_theme() {
    const QString sheet =
        QStringLiteral(
            "#notifPanel { background:%1; border:1px solid %2; }"
            "#notifPanelHeader { background:%3; border:none; border-bottom:1px solid %2; }"
            "#notifPanelTitle { color:%4; font-size:%5px; font-weight:700; background:transparent; }"
            "#notifPanelButton { color:%6; background:transparent; border:none; padding:4px 6px; font-size:%5px; }"
            "#notifPanelButton:hover, #notifPanelButton:focus { color:%4; }"
            "#notifPanelButton:disabled { color:%7; }"
            "#notifPanelScroll, #notifPanelList { background:transparent; border:none; }"
            "#notifPanelEmpty { color:%6; background:transparent; padding:24px; }"
            "#notifRow { background:transparent; border:none; border-bottom:1px solid %8; }"
            "#notifRow[unread=\"true\"] { background:%3; }")
            .arg(colors::BG_SURFACE(), colors::BORDER_MED(), colors::BG_RAISED(), colors::AMBER(), fonts::px(-3),
                 colors::TEXT_SECONDARY(), colors::TEXT_DIM(), colors::BORDER_DIM()) +
        QStringLiteral(
            "#notifRow:hover { background:%1; }"
            "#notifRowDot, #notifRowTime, #notifRowDelivered, #notifRowPending, #notifRowFailed"
            " { font-size:%2px; background:transparent; }"
            "#notifRowDot { color:%3; }"
            "#notifRow[level=\"warning\"] #notifRowDot, #notifRow[level=\"alert\"] #notifRowDot { color:%4; }"
            "#notifRow[level=\"critical\"] #notifRowDot, #notifRowFailed { color:%5; }"
            "#notifRowTitle { color:%6; font-size:%7px; background:transparent; }"
            "#notifRow[unread=\"true\"] #notifRowTitle { font-weight:700; }"
            "#notifRowText { color:%8; font-size:%7px; background:transparent; }"
            "#notifRowTime, #notifRowDelivered, #notifRowPending { color:%8; }")
            .arg(colors::BG_HOVER(), fonts::px(-3), colors::CYAN(), colors::WARNING(), colors::DANGER(),
                 colors::TEXT_PRIMARY(), fonts::px(-2), colors::TEXT_SECONDARY());
    if (styleSheet() != sheet)
        setStyleSheet(sheet);
}

} // namespace fincept::ui
