#pragma once
// NewsReactionView — the analytics strip's REACTION page: do headlines move this symbol?
//
//   marks     one per headline: its tone across, what the price did afterwards up and down, over one
//             hour or one trading day; headlines that came while the market was closed in a second
//             colour, because their move starts at the last close
//   evidence  the share that went the way of the tone, for all headlines and by event type, on the
//             range chance alone would give; beside it the size of the moves against ordinary ones.
//             A click on an event type keeps its marks bright
//   names     the names most in the news today: tone against price, those that disagree ringed
//
// A plain widget: it is handed the headlines, prices and quotes the News tab already holds and
// fetches nothing. The figures come from services/news/HeadlineReaction.

#include "services/markets/MarketDataTypes.h"
#include "services/news/HeadlineReaction.h"

#include <QString>
#include <QVector>
#include <QWidget>

#include <limits>

class QFrame;
class QGridLayout;
class QPushButton;

namespace fincept::ui {
class InsightList;
class KpiStrip;
class PanelHeader;
class RangeRows;
class ScatterChart;
} // namespace fincept::ui

namespace fincept::screens {

class NewsReactionView : public QWidget {
    Q_OBJECT
  public:
    struct Headline {
        QString text{};
        services::news_analytics::HeadlineInput input{};
    };
    struct Name {
        QString symbol{};
        double tone = std::numeric_limits<double>::quiet_NaN(); ///< mean of its scored headlines
        int scored = 0;
        double change = std::numeric_limits<double>::quiet_NaN(); ///< today, percent
    };

    explicit NewsReactionView(QWidget* parent = nullptr);

    /// The symbol the feed is filtered by (empty = none) and its headlines in the time range. `undated`:
    /// headlines without a publication time that are not in the list.
    void set_headlines(const QString& symbol, const QVector<Headline>& headlines, int undated = 0);
    /// The price history held for that symbol; another symbol's is ignored. `now`: unix seconds, 0 = the clock.
    void set_prices(const QString& symbol, const QVector<services::HistoryPoint>& points, int bar_seconds,
                    qint64 now = 0);
    /// The most mentioned names with the mean tone of their last `window_secs` of headlines.
    void set_names(const QVector<Name>& names, qint64 window_secs);

  signals:
    /// A mark was clicked: when its headline came, unix seconds.
    void moment_clicked(qint64 ts);
    void symbol_clicked(const QString& symbol);

  protected:
    void changeEvent(QEvent* e) override;
    void resizeEvent(QResizeEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    enum class Horizon { Hour, Day };
    void retranslate();
    void arrange();
    /// New data: worked out at once on screen, otherwise when it is next shown.
    void refresh();
    void recompute();
    void render();
    void render_tiles();
    void render_marks();
    void render_evidence();
    void render_readings();
    /// "about 1 time in 20": how often luck alone does as well.
    static QString odds(double by_luck);
    void render_names();
    void sync_horizon();
    const services::news_analytics::HorizonReading& reading() const;
    /// Why there is nothing to show for the symbol; empty when there is something.
    QString missing() const;
    QString left_out() const;
    static QString event_name(const QString& type);

    QString symbol_;
    QVector<Headline> headlines_;
    int undated_ = 0;
    QString prices_of_;
    QVector<services::HistoryPoint> points_;
    int bar_seconds_ = 0;
    qint64 now_ = 0;
    services::news_analytics::HeadlineReaction reaction_;
    QVector<Name> names_;
    qint64 names_window_ = 0;
    bool stale_ = false; ///< data came in while hidden

    Horizon horizon_ = Horizon::Hour;
    bool horizon_picked_ = false; ///< by the user; until then the one with more headlines is shown
    bool focused_ = false;
    QString focus_;   ///< event type kept bright while focused_
    int layout_ = -1; ///< arrangement on screen
    bool tall_ = false;

    QGridLayout* grid_ = nullptr;
    ui::KpiStrip* tiles_ = nullptr;
    QFrame* marks_card_ = nullptr;
    QFrame* evidence_card_ = nullptr;
    QFrame* names_card_ = nullptr;
    ui::PanelHeader* marks_header_ = nullptr;
    ui::PanelHeader* evidence_header_ = nullptr;
    ui::PanelHeader* names_header_ = nullptr;
    QPushButton* hour_button_ = nullptr;
    QPushButton* day_button_ = nullptr;
    ui::ScatterChart* marks_ = nullptr;
    ui::RangeRows* evidence_ = nullptr;
    ui::InsightList* readings_ = nullptr;
    ui::ScatterChart* name_marks_ = nullptr;
};

} // namespace fincept::screens
