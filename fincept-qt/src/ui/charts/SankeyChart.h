#pragma once
// SankeyChart.h — how an amount splits and flows from column to column: an
// income statement from revenue to net income, sources and uses of a deal,
// trade between countries. Band thickness is the amount, on one scale for the
// whole picture.
//
// Nodes keep the order they are given in within their column (top to bottom);
// their heights and the bends of the bands follow from the amounts. Hovering a
// node or a band brings its flows forward and fades the rest.

#include "ui/charts/ChartKit.h"
#include "ui/theme/ChartStyle.h"

#include <QPainterPath>
#include <QString>
#include <QVector>

namespace fincept::ui {

struct SankeyNode {
    QString id{}; ///< returned by node_clicked
    QString label{};
    int column = 0; ///< 0 = leftmost
    /// Positive / Negative for profit and cost (price direction colours), Accent for the subject,
    /// Palette for plain categories. Bands take the colour of the node they run into.
    ChartColorRole role = ChartColorRole::Muted;
    int palette_index = 0; ///< with ChartColorRole::Palette
    QString note{};        ///< muted, after the amount ("46.2 % of revenue")
};

/// An amount from one node to another; indexes into the node list. Amounts <= 0 are left out.
struct SankeyLink {
    int from = 0;
    int to = 0;
    double value = 0;
};

class SankeyChart : public PaintedChart {
    Q_OBJECT
  public:
    explicit SankeyChart(QWidget* parent = nullptr);

    void set_flow(const QVector<SankeyNode>& nodes, const QVector<SankeyLink>& links);
    void clear();
    const QVector<SankeyNode>& nodes() const { return nodes_; }

    /// What a node stands for: the larger of what comes in and what goes out.
    double node_value(int node) const;

    QSize sizeHint() const override { return {640, 340}; }
    QSize minimumSizeHint() const override { return {260, 160}; }

  signals:
    void node_clicked(const QString& id);

  protected:
    void paint_chart(QPainter& p, const QRectF& r) override;
    void paint_overlay(QPainter& p, const QRectF& r) override;
    bool has_data() const override { return !links_.isEmpty(); }
    void on_theme_changed() override { laid_out_ = false; }
    void on_hover_left() override;
    void resizeEvent(QResizeEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;

  private:
    struct Band {
        QPainterPath path;
        qreal thick = 0;
    };

    void ensure_layout(const QRectF& r);
    QColor node_color(int node) const;
    void draw_node(QPainter& p, int node) const;
    void draw_text(QPainter& p, int node) const;
    bool hit(const QPointF& pos, int* node, int* link) const;

    QVector<SankeyNode> nodes_;
    QVector<SankeyLink> links_;

    QVector<QRectF> boxes_; // per node; empty = no flow
    QVector<Band> bands_;   // per link
    QVector<QRectF> text_;  // per node: where its two lines go
    QVector<bool> beside_;  // per node: text to the right of the box (no flow leaves it)
    QRectF laid_for_;
    bool laid_out_ = false;
    int hover_node_ = -1;
    int hover_link_ = -1;
};

} // namespace fincept::ui
