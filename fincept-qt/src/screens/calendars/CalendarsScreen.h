// src/screens/calendars/CalendarsScreen.h
#pragma once
#include "screens/common/ISectionLinked.h"
#include "screens/common/IStatefulScreen.h"

#include <QVector>
#include <QWidget>

class QLabel;
class QTabWidget;

namespace fincept::screens {

class CalendarPanel;
class EconWeekPanel;
class NamesCalendarPanel;

/// CALENDARS — the days of the user's own companies (NamesCalendarPanel) and this week's
/// economic events (EconWeekPanel), both free, and between them earnings, IPOs, stock splits
/// and economic events of any dates from the Fincept /data API, one sub-tab each
/// (CalendarPanel, billed: nothing is requested until the user asks).
class CalendarsScreen : public QWidget, public IStatefulScreen, public ISectionLinked {
    Q_OBJECT
  public:
    explicit CalendarsScreen(QWidget* parent = nullptr);

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return QStringLiteral("calendars"); }

    /// ISectionLinked — "names" | "earnings" | "ipos" | "splits" | "economic" | "week" (the sub-tab
    /// keys; also as "tab:<key>"). Selecting a billed tab only shows it: LOAD stays the user's.
    bool open_section(const QString& section, const QString& focus) override;

  public slots:
    /// F5 / View ▸ Refresh (WindowFrame::refresh_focused_panel): the sub-tab on screen.
    void refresh();

  protected:
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

  private:
    void build_ui();
    void retranslate();
    /// Load the visible sub-tab if it has not loaded yet.
    void activate_current();
    QString key_of(const QWidget* tab) const;
    /// False when there is no such tab.
    bool show_tab(const QString& key);

    QLabel* title_label_ = nullptr;
    QLabel* hint_label_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    NamesCalendarPanel* names_ = nullptr;
    QVector<CalendarPanel*> panels_;
    EconWeekPanel* week_ = nullptr;
};

} // namespace fincept::screens
