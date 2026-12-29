#pragma once
// TableProfileView — what a table holds, before anybody relies on it: is it complete, what is each
// column, which cells look wrong, what identifies a row, which columns belong together.
//
// A plain widget: it is handed a table once and fetches nothing. The figures, and the rules behind
// them, come from services/analytics/TableProfile.

#include "services/analytics/TableProfile.h"

#include <QWidget>

class QFrame;
class QGridLayout;
class QStackedWidget;
class QTableWidget;

namespace fincept::ui {
class BarChart;
class DistributionChart;
class InsightList;
class KpiStrip;
class PanelHeader;
} // namespace fincept::ui

namespace fincept::screens {

class TableProfileView : public QWidget {
    Q_OBJECT
  public:
    explicit TableProfileView(QWidget* parent = nullptr);

    /// `cell` is only asked during the call. Rows are named by their number, the first one 1.
    void set_table(const QStringList& columns, int rows, const services::analytics::CellSource& cell);

  signals:
    /// A cell worth a look was clicked; both count from 0.
    void cell_clicked(int row, int column);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    void retranslate();
    void render();
    void render_tiles();
    void render_columns();
    void render_column();
    void render_readings();
    QString name(int column) const;
    QString names(const QVector<int>& columns) const;
    QString reason(const services::analytics::DoubtfulCell& d) const;

    services::analytics::TableProfile profile_;
    int selected_ = 0;
    bool filling_ = false;

    ui::KpiStrip* tiles_ = nullptr;
    QGridLayout* grid_ = nullptr;
    QFrame* columns_card_ = nullptr;
    QFrame* detail_card_ = nullptr;
    QFrame* readings_card_ = nullptr;
    ui::PanelHeader* columns_header_ = nullptr;
    ui::PanelHeader* detail_header_ = nullptr;
    ui::PanelHeader* readings_header_ = nullptr;
    QTableWidget* columns_ = nullptr;
    QStackedWidget* charts_ = nullptr;
    ui::DistributionChart* spread_ = nullptr;
    ui::BarChart* bars_ = nullptr;
    QTableWidget* doubts_ = nullptr;
    ui::InsightList* readings_ = nullptr;
};

} // namespace fincept::screens
