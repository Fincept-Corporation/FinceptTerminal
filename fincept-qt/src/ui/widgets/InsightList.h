#pragma once
// InsightList — what stands out in the data on screen, in plain sentences, the
// most important first. Each line carries the number it is about and, under
// it, what the number rests on (sample, window, method), so a reader can judge
// it instead of having to believe it.
//
//   QVector<ui::Insight> found;
//   found.append({.weight = 3, .tone = ui::Insight::Tone::Caution,
//                 .headline = tr("12 of 40 names moved more than twice their normal day"),
//                 .detail = tr("Normal day = standard deviation of the last 60 daily moves"),
//                 .link = "unusual"});
//   list->set_insights(found);
//
// The rules that produce insights live with each tab's data and are tested
// there; this widget sorts, wraps and paints. It reports height-for-width, so
// it grows in a layout. The sentences are also its accessible description.

#include <QString>
#include <QVector>
#include <QWidget>

namespace fincept::ui {

struct Insight {
    /// Good / Bad / Caution judge a state; Up / Down only say which way a price went.
    enum class Tone { Neutral, Good, Bad, Caution, Up, Down };
    double weight = 0; ///< order, highest first; <= 0 is still shown, after the others
    Tone tone = Tone::Neutral;
    QString headline{}; ///< one plain sentence with the number in it
    QString detail{};   ///< what it rests on; may be empty
    QString link{};     ///< emitted when clicked; empty = not clickable
};

class InsightList : public QWidget {
    Q_OBJECT
  public:
    explicit InsightList(QWidget* parent = nullptr);

    void set_insights(const QVector<Insight>& insights);
    const QVector<Insight>& insights() const { return insights_; }
    void clear() { set_insights({}); }
    /// Most lines shown (default 6).
    void set_max_items(int n);
    /// Shown while there is nothing to say, e.g. why ("Needs 60 days of prices").
    void set_empty_text(const QString& text);

    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

  signals:
    void link_clicked(const QString& link);

  protected:
    void paintEvent(QPaintEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent* e) override;
    void changeEvent(QEvent* e) override;

  private:
    struct Line {
        int item = 0;
        QRectF box;
        QRectF head;
        QRectF detail; // empty = none
    };
    /// Lays the lines out for `width` and returns the height they need.
    qreal lay_out(qreal width, QVector<Line>* lines) const;
    int item_at(const QPointF& pos) const;
    void refresh();

    QVector<Insight> insights_; // sorted
    int max_items_ = 6;
    QString empty_text_;
    int hover_ = -1;
};

} // namespace fincept::ui
