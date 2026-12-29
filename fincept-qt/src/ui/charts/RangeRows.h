#pragma once
// RangeRows.h — one line per item showing where a value stands inside its own
// history or peer group: a thin line from low to high, a thicker part for the
// middle of the distribution, a tick at the median and a dot at the value.
// For "how unusual is this": moves against a normal day, volatility against its
// year, an indicator against ten years, a multiple against peers.
//
// Every row has its own scale by default (rows may have different units); with
// Scale::Shared they share one axis with ticks and an optional reference line.
// The widget asks its layout for the height of all rows, so inside a
// QScrollArea a long list scrolls.

#include "ui/theme/ChartStyle.h"

#include <QPair>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::ui {

struct RangeRow {
    /// Colour of the dot. Up / Down are the price direction colours.
    enum class Tone { Neutral, Accent, Up, Down, Caution };

    QString id{}; ///< returned by the click signals
    QString label{};
    QString sublabel{};                                    ///< muted, after the label when it fits
    double low = std::numeric_limits<double>::quiet_NaN(); ///< ends of the thin line (e.g. 5th / 95th percentile)
    double high = std::numeric_limits<double>::quiet_NaN();
    double box_low = std::numeric_limits<double>::quiet_NaN(); ///< the thick part (e.g. the middle half); NaN = none
    double box_high = std::numeric_limits<double>::quiet_NaN();
    double mid = std::numeric_limits<double>::quiet_NaN();     ///< tick, e.g. the median; NaN = none
    double current = std::numeric_limits<double>::quiet_NaN(); ///< dot; may lie outside [low, high]; NaN = none
    Tone tone = Tone::Neutral;
    QString value_text{};                       ///< first column right of the track
    QString note{};                             ///< second column, muted ("92nd pct")
    PaintedChart::Formatter format{};           ///< tooltip text of low / high / mid; empty = the widget's formatter
    QVector<QPair<QString, QString>> details{}; ///< extra tooltip rows
};

class RangeRows : public PaintedChart {
    Q_OBJECT
  public:
    enum class Scale { PerRow, Shared };

    explicit RangeRows(QWidget* parent = nullptr);

    void set_rows(const QVector<RangeRow>& rows);
    const QVector<RangeRow>& rows() const { return rows_; }
    void clear();

    void set_scale(Scale scale);
    /// Shared scale: the ends of the axis (e.g. 0 and 100 for a share); NaN for both = from the rows.
    void set_axis_range(double lo, double hi);
    /// Shared scale: a vertical line at `v` (e.g. 0). NaN removes it.
    void set_reference(double v, const QString& label = {});
    /// Column headings; all empty (default) = no heading row.
    void set_headings(const QString& label, const QString& track, const QString& value, const QString& note);
    /// Names of the thin line and the thick part in the tooltip. Default "Range" and "Middle half".
    void set_range_names(const QString& line, const QString& box);
    /// What the tooltip calls value_text. Default "Now".
    void set_value_name(const QString& name) { value_name_ = name; }

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

  signals:
    void row_clicked(const QString& id);
    void row_double_clicked(const QString& id);

  protected:
    void paint_chart(QPainter& p, const QRectF& r) override;
    void paint_overlay(QPainter& p, const QRectF& r) override;
    bool has_data() const override { return !rows_.isEmpty(); }
    void on_hover_left() override;
    void changeEvent(QEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;

  private:
    struct Frame {
        qreal top = 0; // first row
        qreal row_h = 0;
        QRectF label; // columns, full height
        QRectF track;
        QRectF value;
        QRectF note;
        QRectF axis;   // empty for per-row scales
        double lo = 0; // shared scale
        double hi = 1;
    };
    Frame frame(const QRectF& r) const;
    qreal row_height() const;
    qreal heading_height() const;
    qreal axis_height() const;
    void row_scale(const Frame& f, const RangeRow& row, double* lo, double* hi) const;
    QColor tone_color(RangeRow::Tone tone) const;
    int row_at(const QPointF& pos) const;
    void update_description();

    QVector<RangeRow> rows_;
    Scale scale_ = Scale::PerRow;
    double axis_lo_ = std::numeric_limits<double>::quiet_NaN();
    double axis_hi_ = std::numeric_limits<double>::quiet_NaN();
    double reference_ = std::numeric_limits<double>::quiet_NaN();
    QString reference_label_;
    QString heading_[4];
    QString line_name_;
    QString box_name_;
    QString value_name_;
    int hover_ = -1;
};

} // namespace fincept::ui
