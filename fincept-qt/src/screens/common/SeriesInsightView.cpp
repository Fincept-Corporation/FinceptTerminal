#include "screens/common/SeriesInsightView.h"

#include "screens/common/SeriesContextPanel.h"
#include "screens/common/SeriesLinksPanel.h"
#include "services/analytics/SeriesLinks.h"
#include "ui/theme/Theme.h"

#include <QButtonGroup>
#include <QEvent>
#include <QHBoxLayout>
#include <QPushButton>
#include <QShowEvent>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace fincept::screens {

namespace {

QString siv_bar_sheet() {
    return QStringLiteral("#sivBar{background:%1;border-bottom:1px solid %2;}"
                          "QPushButton#sivPage{background:transparent;color:%3;border:1px solid %2;padding:2px 12px;"
                          "font-family:%4;font-size:%5px;font-weight:600;}"
                          "QPushButton#sivPage:hover{color:%6;border-color:%7;}"
                          "QPushButton#sivPage:checked{color:%8;border-color:%8;background:%9;}")
        .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY(),
             QString(ui::fonts::DATA_FAMILY))
        .arg(ui::fonts::px(-3))
        .arg(ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(), ui::colors::AMBER(), ui::colors::ACCENT_BG());
}

/// Two of them have enough values for a correlation. Whether at the same time, the page itself says.
bool siv_can_compare(const QVector<services::analytics::ContextSeries>& series) {
    return std::count_if(series.cbegin(), series.cend(), [](const services::analytics::ContextSeries& s) {
               return s.points.size() > services::analytics::kLinkMinPairs;
           }) >= 2;
}

} // namespace

SeriesInsightView::SeriesInsightView(QWidget* result, QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    bar_ = new QWidget(this);
    bar_->setObjectName(QStringLiteral("sivBar"));
    bar_->setAttribute(Qt::WA_StyledBackground, true);
    bar_->setStyleSheet(siv_bar_sheet()); // before its buttons exist; the pages keep their own style
    bar_row_ = new QHBoxLayout(bar_);
    bar_row_->setContentsMargins(12, 4, 12, 4);
    bar_row_->setSpacing(6);
    bar_row_->addStretch(1);
    root->addWidget(bar_);
    stack_ = new QStackedWidget(this);
    root->addWidget(stack_, 1);
    buttons_ = new QButtonGroup(this);
    connect(buttons_, &QButtonGroup::idClicked, this, &SeriesInsightView::set_page);

    add_entry(QString(), result, true);   // kResult
    add_entry(QString(), nullptr, false); // kContext
    add_entry(QString(), nullptr, false); // kTogether
    retranslate();
    show_page();
}

void SeriesInsightView::add_entry(const QString& name, QWidget* widget, bool available) {
    Entry e;
    e.button = new QPushButton(name, bar_);
    e.button->setObjectName(QStringLiteral("sivPage"));
    e.button->setCheckable(true);
    e.button->setCursor(Qt::PointingHandCursor);
    e.widget = widget;
    e.available = available;
    buttons_->addButton(e.button, static_cast<int>(pages_.size()));
    bar_row_->insertWidget(static_cast<int>(pages_.size()), e.button);
    if (widget)
        stack_->addWidget(widget);
    pages_.append(e);
}

int SeriesInsightView::add_page(const QString& name, QWidget* page) {
    add_entry(name, page, false);
    show_page();
    return static_cast<int>(pages_.size()) - 1;
}

void SeriesInsightView::set_page_name(int page, const QString& name) {
    if (page > kTogether && page < pages_.size())
        pages_.at(page).button->setText(name);
}

void SeriesInsightView::set_page_available(int page, bool on) {
    if (page <= kTogether || page >= pages_.size() || pages_.at(page).available == on)
        return;
    pages_[page].available = on;
    show_page();
}

void SeriesInsightView::set_series(const QVector<services::analytics::ContextSeries>& series, const QString& selected) {
    series_ = series;
    if (std::exchange(offered_, selected) != selected)
        selected_ = selected; // the same wish again is a refresh: the series picked on the page stays
    context_stale_ = links_stale_ = true;
    pages_[kContext].available = !series_.isEmpty();
    pages_[kTogether].available = siv_can_compare(series_);
    show_page();
}

int SeriesInsightView::page() const {
    return pages_.at(wanted_).available ? wanted_ : kResult;
}

void SeriesInsightView::set_page(int page) {
    if (page < 0 || page >= pages_.size())
        return;
    wanted_ = page;
    show_page();
}

void SeriesInsightView::set_context_tiles(bool on) {
    context_tiles_ = on;
    if (context_)
        context_->set_tiles_visible(on);
}

void SeriesInsightView::show_page() {
    bool choice = false;
    for (int i = 0; i < pages_.size(); ++i) {
        pages_.at(i).button->setVisible(pages_.at(i).available);
        choice = choice || (i != kResult && pages_.at(i).available);
    }
    bar_->setVisible(choice);
    const int now = page();
    pages_.at(now).button->setChecked(true);
    if (now == kContext && !context_) {
        context_ = new SeriesContextPanel(stack_);
        context_->set_tiles_visible(context_tiles_);
        connect(context_, &SeriesContextPanel::series_picked, this, [this](const QString& id) { selected_ = id; });
        stack_->addWidget(context_);
        pages_[kContext].widget = context_;
    }
    if (now == kTogether && !links_) {
        links_ = new SeriesLinksPanel(stack_);
        stack_->addWidget(links_);
        pages_[kTogether].widget = links_;
    }
    stack_->setCurrentWidget(pages_.at(now).widget);
    feed();
    if (std::exchange(on_screen_, now) != now)
        emit page_changed(now);
}

void SeriesInsightView::feed() {
    if (!isVisible())
        return; // showEvent() or the next click on the page brings it up to date
    if (page() == kContext && std::exchange(context_stale_, false))
        context_->set_series(series_, selected_);
    if (page() == kTogether && std::exchange(links_stale_, false))
        links_->set_series(series_);
}

void SeriesInsightView::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    feed();
}

void SeriesInsightView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void SeriesInsightView::retranslate() {
    pages_.at(kResult).button->setText(tr("RESULT"));
    pages_.at(kResult).button->setToolTip(tr("The data as loaded"));
    pages_.at(kContext).button->setText(tr("IN CONTEXT"));
    pages_.at(kContext).button->setToolTip(
        tr("Is the latest value high or low, where is it heading, has it turned, is it the season?"));
    pages_.at(kTogether).button->setText(tr("TOGETHER"));
    pages_.at(kTogether).button->setToolTip(tr("Which of these series move together, and which of them moves first?"));
}

} // namespace fincept::screens
