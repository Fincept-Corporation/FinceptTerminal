#pragma once
// SeriesInsightView — puts insight pages beside a screen's own result view:
//
//   [ RESULT | IN CONTEXT | TOGETHER | pages of the host ]
//
//   auto* view = new SeriesInsightView(result_widget, parent);  // takes the widget as its first page
//   stack->addWidget(view);
//   view->set_series(series);      // whenever a result arrives; {} for a result without dates
//
//   const int curve = view->add_page(tr("CURVE"), curve_panel);  // a page the host fills itself
//   view->set_page_available(curve, curve_panel->has_data());    // its button shows only then
//
// IN CONTEXT is a SeriesContextPanel, there while there is a dated series. TOGETHER is a SeriesLinksPanel,
// there while two of the series are long enough to be compared. With neither a series nor a page of the
// host the bar is hidden, so a cross-section looks as it did before. Both are built when they are first
// opened and computed only while they are on screen. The page stays chosen from one result to the next,
// so somebody who reads series in context keeps doing so.

#include "services/analytics/SeriesContext.h"

#include <QString>
#include <QVector>
#include <QWidget>

class QButtonGroup;
class QHBoxLayout;
class QPushButton;
class QStackedWidget;

namespace fincept::screens {

class SeriesContextPanel;
class SeriesLinksPanel;

class SeriesInsightView : public QWidget {
    Q_OBJECT
  public:
    /// The fixed pages; add_page() returns the numbers after them.
    static constexpr int kResult = 0;
    static constexpr int kContext = 1;
    static constexpr int kTogether = 2;

    explicit SeriesInsightView(QWidget* result, QWidget* parent = nullptr);

    void set_series(const QVector<services::analytics::ContextSeries>& series, const QString& selected = {});
    int add_page(const QString& name, QWidget* page);
    void set_page_name(int page, const QString& name);
    void set_page_available(int page, bool on);

    /// The page on screen: the chosen one, or the result while the data does not support it.
    int page() const;
    void set_page(int page);
    /// Leaves out the row of tiles on IN CONTEXT, for a host that shows those figures itself.
    void set_context_tiles(bool on);

  signals:
    /// Another page is on screen now, chosen by the user or because the data changed.
    void page_changed(int page);

  protected:
    void changeEvent(QEvent* e) override;
    void showEvent(QShowEvent* e) override;

  private:
    struct Entry {
        QPushButton* button = nullptr;
        QWidget* widget = nullptr; ///< null: not built yet
        bool available = false;
    };
    void add_entry(const QString& name, QWidget* widget, bool available);
    void retranslate();
    void show_page();
    void feed();

    QVector<services::analytics::ContextSeries> series_;
    QString selected_;
    QString offered_; ///< the host's last wish; only a new one replaces the user's pick
    bool context_tiles_ = true;
    bool context_stale_ = false; ///< series_ is newer than what the page shows
    bool links_stale_ = false;

    QVector<Entry> pages_;
    int wanted_ = kResult;
    int on_screen_ = kResult;
    QWidget* bar_ = nullptr;
    QHBoxLayout* bar_row_ = nullptr;
    QButtonGroup* buttons_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    SeriesContextPanel* context_ = nullptr;
    SeriesLinksPanel* links_ = nullptr;
};

} // namespace fincept::screens
