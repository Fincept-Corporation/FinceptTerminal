// src/screens/dashboard/widgets/RecentFilesWidget.cpp
#include "screens/dashboard/widgets/RecentFilesWidget.h"

#include "core/events/EventBus.h"
#include "services/file_manager/FileManagerService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/theme/Theme.h"

#include <QDateTime>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QScrollArea>
#include <QShowEvent>

#include <algorithm>

namespace fincept::screens::widgets {

using namespace fincept::ui;
using fincept::services::FileManagerService;

RecentFilesWidget::RecentFilesWidget(QWidget* parent)
    : BaseWidget(tr("Recent Files"), parent, ui::colors::AMBER.get()) {

    scroll_ = new QScrollArea;
    scroll_->setWidgetResizable(true);

    auto* container = new QWidget(this);
    container->setStyleSheet("background:transparent;");
    list_layout_ = new QVBoxLayout(container);
    list_layout_->setContentsMargins(4, 4, 4, 4);
    list_layout_->setSpacing(3);
    list_layout_->addStretch();
    scroll_->setWidget(container);

    content_layout()->addWidget(scroll_);

    // Refresh when service changes. A hidden tile only invalidates itself —
    // showEvent() reloads — instead of rebuilding rows nobody can see on every
    // export/import.
    connect(&FileManagerService::instance(), &FileManagerService::files_changed, this, [this]() {
        if (isVisible())
            refresh_data();
        else
            loaded_ = false;
    });
    connect(this, &BaseWidget::refresh_requested, this, &RecentFilesWidget::refresh_data);
    formatting::on_format_changed(this, [this]() {
        if (loaded_)
            refresh_data();
    });

    apply_styles();
}

void RecentFilesWidget::showEvent(QShowEvent* e) {
    BaseWidget::showEvent(e);
    if (!loaded_) {
        loaded_ = true;
        refresh_data();
    }
}

void RecentFilesWidget::hideEvent(QHideEvent* e) {
    BaseWidget::hideEvent(e);
}

void RecentFilesWidget::refresh_data() {
    while (QLayoutItem* item = list_layout_->takeAt(0)) {
        if (item->widget())
            item->widget()->deleteLater();
        delete item;
    }

    QJsonArray all = FileManagerService::instance().all_files();

    // Sort by uploadedAt descending, take top 8
    QVector<QJsonObject> files;
    for (const auto& v : all)
        if (v.isObject())
            files.append(v.toObject());

    std::sort(files.begin(), files.end(), [](const QJsonObject& a, const QJsonObject& b) {
        return a["uploadedAt"].toString() > b["uploadedAt"].toString();
    });
    if (files.size() > 8)
        files.resize(8);

    if (files.isEmpty()) {
        auto* empty = new QLabel(tr("No files yet"));
        empty->setAlignment(Qt::AlignCenter);
        empty->setStyleSheet(
            QString("color:%1;font-size:" + fincept::ui::fonts::px(-3) + "px;background:transparent;padding:16px;").arg(colors::TEXT_DIM()));
        list_layout_->addWidget(empty);
        list_layout_->addStretch();
        return;
    }

    for (const QJsonObject& f : files) {
        auto* row = new QWidget(this);
        row->setStyleSheet(QString("background:%1;border:1px solid %2;border-radius:2px;")
                               .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM()));
        row->setCursor(Qt::PointingHandCursor);
        row->setToolTip(tr("Click to open the File Manager"));
        row->setProperty("recent_file_row", true);
        row->installEventFilter(this);
        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(8, 5, 8, 5);
        rl->setSpacing(6);

        // MIME badge
        QString mime = f["type"].toString();
        QString badge_text = mime.section('/', 1, 1).left(3).toUpper();
        auto* badge = new QLabel(badge_text);
        // Three bold characters, 28 px at the default font.
        badge->setFixedWidth(
            std::max(28, QFontMetrics(ui::fonts::font(-5, QFont::Bold)).horizontalAdvance(QStringLiteral("MMM")) + 4));
        badge->setAlignment(Qt::AlignCenter);
        badge->setStyleSheet(
            QString("color:%1;font-size:" + fincept::ui::fonts::px(-5) + "px;font-weight:700;background:transparent;").arg(ui::colors::AMBER()));
        rl->addWidget(badge);

        // Name
        auto* name_lbl = new QLabel(f["originalName"].toString());
        name_lbl->setStyleSheet(
            QString("color:%1;font-size:" + fincept::ui::fonts::px(-3) + "px;background:transparent;").arg(ui::colors::TEXT_PRIMARY()));
        name_lbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        rl->addWidget(name_lbl, 1);

        // Date
        const QString date_str = formatting::when(QDateTime::fromString(f["uploadedAt"].toString(), Qt::ISODate));
        auto* date_lbl = new QLabel(date_str);
        date_lbl->setStyleSheet(
            QString("color:%1;font-size:" + fincept::ui::fonts::px(-4) + "px;background:transparent;").arg(colors::TEXT_DIM()));
        rl->addWidget(date_lbl);

        // Children are transparent to the mouse so the click lands on the row.
        for (auto* lbl : row->findChildren<QLabel*>())
            lbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);

        list_layout_->addWidget(row);
    }

    list_layout_->addStretch();
}

bool RecentFilesWidget::eventFilter(QObject* obj, QEvent* event) {
    if (event->type() == QEvent::MouseButtonRelease && static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton &&
        obj->property("recent_file_row").toBool()) {
        EventBus::instance().publish("nav.switch_screen", QVariantMap{{"screen_id", "file_manager"}, {"exclusive", true}});
        return true;
    }
    return BaseWidget::eventFilter(obj, event);
}

void RecentFilesWidget::apply_styles() {
    set_css_cached(scroll_, "QScrollArea{border:none;background:transparent;}"
                           "QScrollBar:vertical{background:transparent;width:4px;}" +
                           QString("QScrollBar::handle:vertical{background:%1;}").arg(ui::colors::BORDER_MED()));

    // Rows are built dynamically in refresh_data() using current tokens,
    // so re-running refresh_data() picks up the new theme.
    if (loaded_)
        refresh_data();
}

void RecentFilesWidget::on_theme_changed() {
    apply_styles();
}

void RecentFilesWidget::retranslateUi() {
    BaseWidget::retranslateUi();
    set_title(tr("Recent Files"));
    refresh_data(); // re-renders any "no files" / row labels in the new language
}

} // namespace fincept::screens::widgets
