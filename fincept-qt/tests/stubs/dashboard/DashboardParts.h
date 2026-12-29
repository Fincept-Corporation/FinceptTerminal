#pragma once
// TEST STUB — the parts of the dashboard around its grid, for tst_dashboard_screen: plain widgets
// with the signals and calls DashboardScreen uses. The real ones draw quotes, talk to services and
// build the tiles.

#include "screens/dashboard/canvas/GridLayout.h"

#include <QDialog>
#include <QKeySequence>
#include <QStringList>
#include <QVector>
#include <QWidget>

namespace fincept {

enum class KeyAction { Refresh };

class KeyConfigManager : public QObject {
    Q_OBJECT
  public:
    static KeyConfigManager& instance() {
        static KeyConfigManager m;
        return m;
    }
    QKeySequence key(KeyAction) const { return QKeySequence(Qt::Key_F5); }

  signals:
    void key_changed(KeyAction action, const QKeySequence& key);
};

namespace ui {

class EmptyState : public QWidget {
    Q_OBJECT
  public:
    enum class Tone { Accent };
    struct Spec {
        QString glyph;
        Tone glyph_tone = Tone::Accent;
        QString secondary;
    };
    static Spec no_data_spec(const QString&, const QString&, const QString&) { return {}; }
    static EmptyState* create(const Spec&, QWidget* parent) { return new EmptyState(parent); }

  signals:
    void primary_clicked();
    void secondary_clicked();

  private:
    explicit EmptyState(QWidget* parent) : QWidget(parent) {}
};

} // namespace ui

namespace screens {

class DashboardToolBar : public QWidget {
    Q_OBJECT
  public:
    using QWidget::QWidget;
    void set_widget_count(int) {}
    void set_connected(bool) {}
    void set_compact(bool compact) { compact_shown = compact; }
    bool compact_shown = true;

  signals:
    void add_widget_clicked();
    void save_layout_clicked();
    void reset_layout_clicked();
    void refresh_clicked();
    void toggle_pulse_clicked();
    void toggle_compact_clicked();
    void layouts_menu_requested(QWidget* anchor);
};

class DashboardStatusBar : public QWidget {
    Q_OBJECT
  public:
    using QWidget::QWidget;
    void set_widget_count(int) {}

  signals:
    void connectivity_changed(bool connected);
};

class TickerBar : public QWidget {
    Q_OBJECT
  public:
    struct Entry {
        QString symbol;
        double price = 0;
        double change = 0;
        bool saved = false;
    };
    using QWidget::QWidget;
    void set_data(const QVector<Entry>&) {}
    void pause() {}
    void resume() {}
    QStringList symbols() const { return {}; }

  signals:
    void symbols_changed(const QStringList& symbols);
    void symbol_activated(const QString& symbol);
};

class MarketPulsePanel : public QWidget {
    Q_OBJECT
  public:
    using QWidget::QWidget;
    void refresh_data() {}
};

/// Holds the layout it was given; no tiles.
class DashboardCanvas : public QWidget {
    Q_OBJECT
  public:
    enum class TileBuild { Immediate, Progressive };
    using QWidget::QWidget;

    void load_layout(const GridLayout& layout, TileBuild = TileBuild::Immediate) {
        layout_ = layout;
        ++loads;
        emit widget_count_changed(tile_count());
    }
    GridLayout current_layout() const { return layout_; }
    bool apply_template(const QString& id, TileBuild mode = TileBuild::Immediate) {
        GridItem item;
        item.id = QStringLiteral("template_tile");
        item.instance_id = QStringLiteral("t1");
        GridLayout l;
        l.items = {item};
        l.template_id = id;
        l.pristine = true;
        load_layout(l, mode);
        emit layout_changed(layout_);
        return true;
    }
    QString template_id() const { return layout_.template_id; }
    bool is_pristine() const { return layout_.pristine; }
    void mark_saved() { layout_.pristine = true; }
    int row_height() const { return layout_.row_h; }
    void set_row_height(int px) {
        layout_.row_h = px;
        emit layout_changed(layout_);
    }
    void add_widget(const QString& id) {
        GridItem item;
        item.id = id;
        item.instance_id = QStringLiteral("added%1").arg(layout_.items.size());
        layout_.items.append(item);
        layout_.pristine = false;
        emit layout_changed(layout_);
    }
    int tile_count() const { return static_cast<int>(layout_.items.size()); }
    bool is_empty() const { return layout_.items.isEmpty(); }
    int loads = 0;

  signals:
    void layout_changed(GridLayout layout);
    void widget_count_changed(int count);

  private:
    GridLayout layout_;
};

class AddWidgetDialog : public QDialog {
    Q_OBJECT
  public:
    using QDialog::QDialog;

  signals:
    void widget_selected(const QString& type_id);
};

class TemplatePicker : public QDialog {
    Q_OBJECT
  public:
    TemplatePicker(const QString&, bool, QWidget* parent) : QDialog(parent) {}

  signals:
    void template_selected(const QString& template_id);
};

inline QString template_display_name_for(const QString& id) {
    return id;
}

namespace widgets {
class BaseWidget : public QWidget {
    Q_OBJECT
  public:
    void request_refresh() {}
};
} // namespace widgets

} // namespace screens
} // namespace fincept
