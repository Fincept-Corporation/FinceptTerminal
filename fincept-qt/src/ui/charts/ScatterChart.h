#pragma once
// ScatterChart.h — marks placed by two values: risk against return, value
// against quality, a rotation map. Optional bubble sizes, group colours with a
// legend, a diverging colour value, trails of earlier positions, quadrants
// around a centre with a name in each corner, a fitted line and a y = x guide.
//
// Labels are placed where they touch neither each other nor a mark; one that
// finds no room is left to the tooltip. Hovering brings a mark (and its trail)
// forward, fades the rest and reads its values off both axes.

#include "ui/theme/ChartStyle.h"

#include <QPair>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <limits>

namespace fincept::ui {

struct ScatterPoint {
    QString id{};    ///< returned by the click signals
    QString label{}; ///< beside the mark where there is room; always in the tooltip
    double x = 0;    ///< a point whose x or y is not finite is skipped
    double y = 0;
    double size = std::numeric_limits<double>::quiet_NaN();  ///< bubble AREA; NaN = the standard mark
    double value = std::numeric_limits<double>::quiet_NaN(); ///< colour on the diverging scale; NaN = the group's
    int group = 0;                                           ///< categorical colour slot, an index into set_groups()
    bool emphasis = false;                                   ///< drawn last, ringed, labelled first
    bool muted = false;                                      ///< context only: small, grey, without a label
    QVector<QPointF> trail{};                   ///< earlier positions, oldest first, without the current one
    QVector<QPair<QString, QString>> details{}; ///< extra tooltip rows
};

class ScatterChart : public PaintedChart {
    Q_OBJECT
  public:
    explicit ScatterChart(QWidget* parent = nullptr);

    void set_points(const QVector<ScatterPoint>& points);
    const QVector<ScatterPoint>& points() const { return points_; }
    void clear();

    /// Names of the groups. The legend appears for two or more groups in use.
    void set_groups(const QStringList& names);
    void set_axis_titles(const QString& x_title, const QString& y_title);
    /// Tick, axis-tag and tooltip text of each axis. Empty = the value formatter.
    void set_axis_formatters(Formatter x, Formatter y);

    /// Splits the plot at (x, y); NaN leaves that line out. Default: none.
    void set_center(double x, double y);
    /// A name in the corner of each quadrant (empty = none). Needs both centre lines.
    void set_quadrants(const QString& top_left, const QString& top_right, const QString& bottom_left,
                       const QString& bottom_right);
    /// The centre sits in the middle of both axes, so the quadrants are equally large.
    void set_symmetric(bool on);

    /// Least-squares line through the points with its R² at the end (from 3 points on).
    void set_fit_line(bool on);
    /// The line y = x, e.g. "risk = weight". Both axes must share a unit.
    void set_identity_line(bool on, const QString& label = {});

    /// |value| >= clamp gets the full diverging colour. Default 1.
    void set_color_clamp(double clamp);
    /// Tooltip names of ScatterPoint::size and ::value (empty = not listed) and their texts. With a
    /// name for the value, its colour scale is shown above the plot.
    void set_size_info(const QString& title, Formatter formatter);
    void set_value_info(const QString& title, Formatter formatter);
    /// Most labels tried (default 60); emphasised points come first, then the largest and outermost.
    void set_max_labels(int n);

    /// Slope, intercept and R² of the fitted line; false with fewer than 3 points or no spread in x.
    bool fit(double* slope, double* intercept, double* r2) const;

    QSize sizeHint() const override { return {460, 320}; }
    QSize minimumSizeHint() const override { return {180, 140}; }

  signals:
    void point_clicked(const QString& id);
    void point_double_clicked(const QString& id);
    /// Empty when the mouse is on no mark.
    void point_hovered(const QString& id);

  protected:
    void paint_chart(QPainter& p, const QRectF& r) override;
    void paint_overlay(QPainter& p, const QRectF& r) override;
    bool has_data() const override { return shown_ > 0; }
    void on_theme_changed() override { frame_valid_ = false; }
    void on_hover_left() override;
    void resizeEvent(QResizeEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;

  private:
    struct Frame {
        QRectF plot;
        QRectF legend; // group names; empty when hidden
        QRectF scale;  // colour scale of ScatterPoint::value; empty when hidden
        double x_lo = 0;
        double x_hi = 1;
        double y_lo = 0;
        double y_hi = 1;
        QVector<double> x_ticks;
        QVector<double> y_ticks;
        QVector<QPointF> at;      // per point: widget position (only meaningful when usable)
        QVector<qreal> radius;    // per point: 0 = not drawn
        QVector<QRectF> label_at; // per point: empty = no room
        QRectF guide_label;       // name of the y = x line; empty = none
    };

    void drop_frame();
    const Frame& ensure_frame(const QRectF& r);
    void place_labels(Frame& f) const;
    /// The part of y = x inside the plot; false when there is none.
    bool identity_ends(const Frame& f, QPointF* a, QPointF* b) const;
    QPointF to_widget(const Frame& f, double x, double y) const;
    QColor point_color(const ScatterPoint& pt) const;
    QString value_text(double v) const;
    QString x_text(double v) const;
    QString y_text(double v) const;
    int point_at(const QPointF& pos);
    void draw_trail(QPainter& p, const Frame& f, int i, double strength) const;
    void draw_mark(QPainter& p, const Frame& f, int i, bool hot) const;
    void draw_label(QPainter& p, const QRectF& at, const ScatterPoint& pt, bool strong) const;

    QVector<ScatterPoint> points_;
    int shown_ = 0;
    QStringList groups_;
    QString x_title_;
    QString y_title_;
    Formatter x_formatter_;
    Formatter y_formatter_;
    double center_x_ = std::numeric_limits<double>::quiet_NaN();
    double center_y_ = std::numeric_limits<double>::quiet_NaN();
    QString quadrant_[4]; // top left, top right, bottom left, bottom right
    bool symmetric_ = false;
    bool fit_line_ = false;
    bool identity_ = false;
    QString identity_label_;
    double clamp_ = 1.0;
    QString size_title_;
    Formatter size_formatter_;
    QString value_title_;
    Formatter value_formatter_;
    int max_labels_ = 60;

    Frame frame_;
    QRectF frame_for_;
    bool frame_valid_ = false;
    int hover_ = -1;
    int press_ = -1;
};

} // namespace fincept::ui
