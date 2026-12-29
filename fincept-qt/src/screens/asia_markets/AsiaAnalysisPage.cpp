#include "screens/asia_markets/AsiaAnalysisPage.h"

#include "screens/asia_markets/AsiaDatedSeries.h"
#include "screens/asia_markets/AsiaSnapshotPanel.h"
#include "screens/common/SeriesContextPanel.h"
#include "ui/widgets/EmptyState.h"

#include <QEvent>
#include <QShowEvent>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace fincept::screens {

AsiaAnalysisPage::AsiaAnalysisPage(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    stack_ = new QStackedWidget(this);
    root->addWidget(stack_);
    none_ = new ui::EmptyState(stack_);
    stack_->addWidget(none_);
    retranslate();
}

void AsiaAnalysisPage::set_result(const QJsonArray& rows, const QStringList& columns, const QString& endpoint) {
    rows_ = rows;
    columns_ = columns;
    endpoint_ = endpoint;
    dirty_ = true;
    if (isVisible())
        read();
}

void AsiaAnalysisPage::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    if (dirty_)
        read();
}

void AsiaAnalysisPage::read() {
    dirty_ = false;
    // The cheap question first: a list of moves is told by its headers.
    const services::akshare::SnapshotColumns c = services::akshare::snapshot_columns(columns_);
    if (c.change >= 0 && (c.name >= 0 || c.code >= 0)) {
        if (!snapshot_) {
            snapshot_ = new AsiaSnapshotPanel(stack_);
            stack_->addWidget(snapshot_);
            connect(snapshot_, &AsiaSnapshotPanel::row_clicked, this, &AsiaAnalysisPage::row_clicked);
        }
        if (snapshot_->set_result(rows_, columns_, endpoint_)) {
            stack_->setCurrentWidget(snapshot_);
            return;
        }
    }
    const auto series = asia_links::dated_series(rows_, columns_);
    if (!series.isEmpty()) {
        if (!series_) {
            series_ = new SeriesContextPanel(stack_);
            stack_->addWidget(series_);
        }
        series_->set_series(series);
        stack_->setCurrentWidget(series_);
        return;
    }
    stack_->setCurrentWidget(none_);
}

void AsiaAnalysisPage::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void AsiaAnalysisPage::retranslate() {
    none_->set_title(tr("Nothing to analyse in this table"));
    none_->set_message(tr("The analysis needs a list of names with their change in percent, or one row per date with "
                          "figures. TABLE shows everything that came."));
}

} // namespace fincept::screens
