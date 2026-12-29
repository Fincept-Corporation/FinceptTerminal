#pragma once
// RelationshipFlowView — the linked views' BUYING & SELLING page: who moves the share.
//
//   holders    shares each holder on the list bought or sold since its previous report, buyers above
//              sellers; institutions and funds are two lists that are never added up (a fund's
//              shares are also in its manager's report)
//   insiders   what each insider bought and sold in the open market, without grants, gifts and
//              option exercises
//   the year   the company's total return split into the market's part, its sector's and its own
//
// A plain widget: it is handed the data of the map and fetches nothing. The figures come from
// services/relationship_map/HolderFlows.

#include "services/relationship_map/HolderFlows.h"
#include "ui/charts/RangeRows.h"

#include <QWidget>

#include <functional>

class QFrame;
class QLabel;
class QPushButton;

namespace fincept::ui {
class BarChart;
class PanelHeader;
} // namespace fincept::ui

namespace fincept::relmap {

class RelationshipFlowView : public QWidget {
    Q_OBJECT
  public:
    explicit RelationshipFlowView(QWidget* parent = nullptr);

    void set_data(const RelationshipData& data);
    /// Whether there is anything to show for this instrument.
    bool has_content() const;
    /// The list on screen as CSV rows, header first; empty without rows. Shares bought (sold: negative).
    QVector<QStringList> export_rows() const;

  signals:
    /// `funds`: the name is one of the fund list, otherwise of the institutions.
    void holder_clicked(const QString& name, bool funds);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;

  private:
    /// What the first card shows. Insiders only where they have no card of their own.
    enum class List { Institutions, Funds, Insiders };
    /// Buyers and sellers, ready to be drawn.
    struct Page {
        ui::RangeRow net;           ///< all of them together, the first line
        QVector<ui::RangeRow> rows; ///< the largest buyer first
        QString about;
        QString missing; ///< why there are no rows
        bool loading = false;
        QString first; ///< column titles
        QString value;
        QString note;
        std::function<QString(double)> axis;
    };
    Page holder_page(bool funds) const;
    Page insider_page() const;
    void show_page(const Page& page, const QFrame* card, QLabel* caption, ui::RangeRows* chart);

    void retranslate();
    void render();
    void render_year();
    void pick(List list);

    RelationshipData data_;
    HolderFlows institutions_;
    HolderFlows funds_;
    InsiderFlows insiders_;
    MoveSplit year_;
    List list_ = List::Institutions;
    bool picked_ = false; ///< by the user: stays while sections stream in
    /// Why a section without data has none; empty when the source answered.
    QString not_here(const char* section, bool* loading = nullptr) const;

    QFrame* first_card_ = nullptr;
    QFrame* insiders_card_ = nullptr;
    QFrame* year_card_ = nullptr;
    ui::PanelHeader* first_header_ = nullptr;
    ui::PanelHeader* insiders_header_ = nullptr;
    ui::PanelHeader* year_header_ = nullptr;
    QLabel* first_caption_ = nullptr;
    QLabel* insiders_caption_ = nullptr;
    QLabel* year_caption_ = nullptr;
    QPushButton* institutions_btn_ = nullptr;
    QPushButton* funds_btn_ = nullptr;
    QPushButton* insiders_btn_ = nullptr;
    ui::RangeRows* first_rows_ = nullptr;
    ui::RangeRows* insider_rows_ = nullptr;
    ui::BarChart* bridge_ = nullptr;
    ui::BarChart* explains_ = nullptr;
};

} // namespace fincept::relmap
