#include "screens/dashboard/TickerBar.h"

#include "core/market/MarketProfile.h"
#include "screens/dashboard/widgets/DashboardFormat.h"
#include "services/markets/MarketDataService.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPointer>
#include <QResizeEvent>
#include <QTextLayout>
#include <QTextOption>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace fincept::screens {

static constexpr int kItemSpacing = 40;
static constexpr int kSegmentGap = 8;
static constexpr int kEditBarHeight = 24;
static const char* kSettingsKey = "ticker_bar_symbols";
static const char* kSettingsCategory = "dashboard";

// Shapes `text` once, exactly as QPainter::drawText(QPointF, QString) would on
// `device` (plain text, one unwrapped line, `dir` as the base direction), with
// glyph positions re-based on the baseline: drawGlyphRun(QPointF(x, baseline))
// then puts every glyph where drawText(QPointF(x, baseline), text) did.
static QList<QGlyphRun> ticker_bar_layout_runs(const QString& text, const QFont& font, Qt::LayoutDirection dir,
                                               QPaintDevice* device) {
    QTextLayout layout(text, font, device);
    QTextOption opt;
    opt.setWrapMode(QTextOption::NoWrap);
    opt.setTextDirection(dir);
    layout.setTextOption(opt);
    layout.beginLayout();
    QTextLine line = layout.createLine();
    qreal ascent = 0;
    if (line.isValid()) {
        line.setLineWidth(std::numeric_limits<int>::max() / 128.0);
        line.setPosition(QPointF(0, 0));
        ascent = line.ascent();
    }
    layout.endLayout();
    QList<QGlyphRun> runs = layout.glyphRuns();
    for (auto& run : runs) {
        QList<QPointF> positions = run.positions();
        for (auto& pos : positions)
            pos.ry() -= ascent;
        run.setPositions(positions);
    }
    return runs;
}

// ─────────────────────────────────────────────────────────────────────────────
// Constructor
// ─────────────────────────────────────────────────────────────────────────────

TickerBar::TickerBar(QWidget* parent)
    : QWidget(parent), ticker_font_(ui::fonts::font(1)), ticker_fm_(ticker_font_) {
    setFixedHeight(kEditBarHeight); // fit_height() grows it for a large font
    setContextMenuPolicy(Qt::DefaultContextMenu);
    setAccessibleName(tr("Market ticker"));
    setAccessibleDescription(tr("Scrolling price ticker. Right-click to edit the symbol list."));
    setToolTip(tr("Double-click a symbol to open it; right-click to edit ticker symbols"));

    auto apply_bg = [this]() {
        const QString sheet = QString("background-color: %1;").arg(ui::colors::BG_BASE());
        if (styleSheet() != sheet) // only on change: it re-styles the bar
            setStyleSheet(sheet);
    };
    apply_bg();
    // Once the appearance has settled — never inside theme_changed, where the
    // height change (fit_height) activates the layouts mid-restyle.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this, apply_bg]() {
        apply_bg();
        // Font family/size and every colour are theme tokens, so the
        // cached measurements go stale with the theme.
        rebuild_entry_cache();
        fit_height();
        update();
    });

    connect(&scroll_timer_, &QTimer::timeout, this, [this]() {
        offset_ += 1.0;
        if (total_width_ > 0 && offset_ >= total_width_)
            offset_ = 0;
        update();
    });
    scroll_timer_.setInterval(50); // 20fps — started by showEvent (P3)

    // ── Inline edit overlay (hidden by default) ───────────────────────────────
    edit_bar_ = new QWidget(this);
    edit_bar_->setFixedHeight(kEditBarHeight);
    edit_bar_->hide();

    auto* hl = new QHBoxLayout(edit_bar_);
    hl->setContentsMargins(6, 2, 6, 2);
    hl->setSpacing(4);

    edit_label_ = new QLabel(tr("SYMBOLS:"), edit_bar_);
    edit_label_->setStyleSheet(
        QString("color:%1; font-size:" + fincept::ui::fonts::px(-5) + "px; font-weight:bold; background:transparent;").arg(ui::colors::TEXT_SECONDARY()));
    hl->addWidget(edit_label_);

    edit_input_ = new QLineEdit(edit_bar_);
    edit_input_->setAccessibleName(tr("Ticker symbols"));
    edit_input_->setPlaceholderText(core::market::symbol_hint(3));
    edit_input_->setStyleSheet(
        QString("QLineEdit { background:%1; color:%2; border:1px solid %3;"
                " font-size:" + fincept::ui::fonts::px(-4) + "px; padding:1px 6px; }"
                "QLineEdit:focus { border-color:%4; }")
            .arg(ui::colors::BG_BASE(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(), ui::colors::AMBER()));
    connect(edit_input_, &QLineEdit::returnPressed, this, &TickerBar::commit_edit);
    hl->addWidget(edit_input_, 1);

    edit_ok_ = new QPushButton(tr("OK"), edit_bar_);
    edit_ok_->setFixedWidth(32);
    edit_ok_->setStyleSheet(QString("QPushButton { background:%1; color:%2; border:none;"
                                    " font-size:" + fincept::ui::fonts::px(-5) + "px; font-weight:bold; padding:2px; }"
                                    "QPushButton:hover { background:%3; }")
                                .arg(ui::colors::AMBER(), ui::colors::TEXT_ON_ACCENT(), ui::colors::AMBER()));
    connect(edit_ok_, &QPushButton::clicked, this, &TickerBar::commit_edit);
    hl->addWidget(edit_ok_);

    edit_cancel_ = new QPushButton("✕", edit_bar_);
    edit_cancel_->setFixedWidth(24);
    edit_cancel_->setAccessibleName(tr("Cancel"));
    edit_ok_->setAccessibleName(tr("Apply ticker symbols"));
    setTabOrder(edit_input_, edit_ok_);
    setTabOrder(edit_ok_, edit_cancel_);
    edit_cancel_->setStyleSheet(QString("QPushButton { background:transparent; color:%1; border:none;"
                                        " font-size:" + fincept::ui::fonts::px(-3) + "px; padding:2px; }"
                                        "QPushButton:hover { color:%2; }")
                                    .arg(ui::colors::ICON_DIM(), ui::colors::DANGER()));
    connect(edit_cancel_, &QPushButton::clicked, this, &TickerBar::hide_edit_bar);
    hl->addWidget(edit_cancel_);
    fit_height();

    // Load persisted symbols (falls back to defaults if nothing saved yet).
    load_symbols();
    connect(&core::market::MarketProfileStore::instance(), &core::market::MarketProfileStore::profile_changed, this,
            [this](const QString&) {
                edit_input_->setPlaceholderText(core::market::symbol_hint(3));
                if (default_list_)
                    load_symbols();
            });
}

void TickerBar::fit_height() {
    // The strip and its edit overlay are one ticker line tall, kEditBarHeight
    // at the default font size, taller for a large one so neither clips.
    const int h = std::max(kEditBarHeight, ticker_fm_.height() + 6);
    setFixedHeight(h);
    if (edit_bar_) {
        edit_bar_->setFixedHeight(h);
        edit_bar_->setGeometry(0, 0, width(), h);
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Symbol persistence
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::load_symbols() {
    // Build default list: indices + movers
    const QStringList defaults =
        services::MarketDataService::indices_symbols() + services::MarketDataService::mover_symbols();

    // Attempt to load from settings on a background thread; fall back to defaults
    // immediately so the ticker isn't blank while the DB read is in flight.
    symbols_ = defaults;

    QPointer<TickerBar> self = this;
    (void)QtConcurrent::run([self, defaults]() {
        auto result = fincept::SettingsRepository::instance().get(kSettingsKey);
        QStringList loaded;
        if (result.is_ok() && !result.value().isEmpty()) {
            for (const QString& s : result.value().split(',')) {
                const QString t = s.trimmed().toUpper();
                if (!t.isEmpty())
                    loaded << t;
            }
        }
        QMetaObject::invokeMethod(
            self,
            [self, loaded, defaults]() {
                if (!self)
                    return;
                self->default_list_ = loaded.isEmpty();
                self->symbols_ = loaded.isEmpty() ? defaults : loaded;
                emit self->symbols_changed(self->symbols_);
            },
            Qt::QueuedConnection);
    });
}

void TickerBar::set_symbols(const QStringList& symbols, bool persist) {
    QStringList cleaned;
    for (const QString& s : symbols) {
        const QString t = s.trimmed().toUpper();
        if (!t.isEmpty() && !cleaned.contains(t))
            cleaned << t;
    }
    if (cleaned == symbols_)
        return;
    symbols_ = cleaned;
    if (persist) {
        default_list_ = false;
        save_symbols();
    }
    emit symbols_changed(symbols_);
}

void TickerBar::save_symbols() {
    const QString value = symbols_.join(",");
    (void)QtConcurrent::run(
        [value]() { fincept::SettingsRepository::instance().set(kSettingsKey, value, kSettingsCategory); });
}

// ─────────────────────────────────────────────────────────────────────────────
// set_data — called by DashboardScreen after fetch_quotes returns
// ─────────────────────────────────────────────────────────────────────────────

// Derives every string, width and colour paintEvent needs, so the paint path is
// a pure draw. The old code measured each entry here to compute total_width_ and
// then *discarded* the per-entry widths, forcing paintEvent to re-measure all
// three segments per entry per pass at 20 fps — roughly 3,000 text-shaping calls
// a second, forever, on the always-visible dashboard ticker. NewsTickerStrip
// already caches its widths this way; this brings TickerBar in line.
QList<QGlyphRun> TickerBar::runs_for(const QString& text, QHash<QString, QList<QGlyphRun>>& next_cache) {
    if (const auto it = next_cache.constFind(text); it != next_cache.constEnd())
        return it.value();
    const auto old = run_cache_.constFind(text);
    QList<QGlyphRun> runs = old != run_cache_.constEnd()
                                ? old.value()
                                : ticker_bar_layout_runs(text, ticker_font_, run_cache_dir_, this);
    next_cache.insert(text, runs);
    return runs;
}

void TickerBar::rebuild_entry_cache() {
    ticker_font_ = ui::fonts::font(1);
    ticker_fm_ = QFontMetrics(ticker_font_);
    symbol_color_ = QColor(ui::colors::WHITE());
    price_color_ = QColor(ui::colors::GRAY());

    // Shaped runs survive this rebuild only for strings still on the strip, and
    // only while the font and layout direction they were shaped for still hold.
    if (ticker_font_ != run_cache_font_ || layoutDirection() != run_cache_dir_) {
        run_cache_font_ = ticker_font_;
        run_cache_dir_ = layoutDirection();
        run_cache_.clear();
    }
    QHash<QString, QList<QGlyphRun>> next_cache;
    next_cache.reserve(entries_.size() * 3);

    total_width_ = 0;
    for (auto& e : entries_) {
        // Shared dashboard price format (pips kept, 4-6 decimals below 1,
        // grouping): EURUSD=X printed "1.08", DOGE-USD "0.12", the Dow "42512.34".
        e.price_text = widgets::dash_fmt::price(e.price, e.symbol);
        e.change_text = QString("%1%2%").arg(e.change >= 0 ? "+" : "").arg(e.change, 0, 'f', 2);
        e.change_col = QColor(e.saved ? ui::colors::TEXT_TERTIARY() : ui::change_color(e.change));

        e.symbol_width = ticker_fm_.horizontalAdvance(e.symbol);
        e.price_width = ticker_fm_.horizontalAdvance(e.price_text);
        e.change_width = ticker_fm_.horizontalAdvance(e.change_text);
        e.total_width = e.symbol_width + kSegmentGap + e.price_width + kSegmentGap + e.change_width + kItemSpacing;

        e.symbol_runs = runs_for(e.symbol, next_cache);
        e.price_runs = runs_for(e.price_text, next_cache);
        e.change_runs = runs_for(e.change_text, next_cache);

        total_width_ += e.total_width;
    }
    run_cache_ = std::move(next_cache);
}

void TickerBar::set_data(const QVector<Entry>& entries) {
    const bool symbols_changed = entries.size() != entries_.size();
    entries_ = entries;

    rebuild_entry_cache();

    // Preserve the scroll position across price updates. set_data() is called
    // on EVERY per-symbol hub delivery (rebuild_ticker_from_cache), so zeroing
    // the offset made the ticker visibly snap back to the start several times
    // a second. Only reset when the symbol set itself changed.
    if (symbols_changed || total_width_ <= 0)
        offset_ = 0;
    else if (offset_ >= total_width_)
        offset_ = std::fmod(offset_, static_cast<double>(total_width_));

    if (total_width_ > 0 && isVisible() && !edit_bar_->isVisible())
        scroll_timer_.start();
    else if (total_width_ <= 0)
        scroll_timer_.stop();

    update();
}

// ─────────────────────────────────────────────────────────────────────────────
// Show / Hide
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (total_width_ > 0)
        scroll_timer_.start();
}

void TickerBar::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    scroll_timer_.stop();
    hide_edit_bar();
}

void TickerBar::mouseDoubleClickEvent(QMouseEvent* event) {
    // Hit-test the scrolled strip exactly as paintEvent() lays it out: entries
    // repeat in passes, starting at -offset_.
    if (!entries_.isEmpty() && total_width_ > 0 && !edit_bar_->isVisible() && event->button() == Qt::LeftButton) {
        const double click_x = event->position().x();
        double x = -offset_;
        const int passes = (width() / total_width_) + 2;
        for (int pass = 0; pass < passes; ++pass) {
            for (const auto& e : entries_) {
                // total_width includes the trailing gap, so a click between two
                // symbols still resolves to the nearer (left) one.
                if (click_x >= x && click_x < x + e.total_width) {
                    emit symbol_activated(e.symbol);
                    return;
                }
                x += e.total_width;
            }
        }
    }
    QWidget::mouseDoubleClickEvent(event);
}

void TickerBar::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (edit_bar_)
        edit_bar_->setGeometry(0, 0, width(), height());
}

// ─────────────────────────────────────────────────────────────────────────────
// Context menu — right-click to edit symbols
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    menu.setStyleSheet(QString("QMenu { background:%1; color:%2; border:1px solid %3; font-size:" + fincept::ui::fonts::px(-3) + "px; }"
                               "QMenu::item:selected { background:%4; color:%5; }")
                           .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_DIM(),
                                ui::colors::AMBER(), ui::colors::TEXT_ON_ACCENT()));

    auto* edit_action = menu.addAction(tr("Edit Symbols..."));
    connect(edit_action, &QAction::triggered, this, &TickerBar::show_edit_bar);

    menu.exec(event->globalPos());
}

void TickerBar::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void TickerBar::retranslateUi() {
    if (edit_label_)
        edit_label_->setText(tr("SYMBOLS:"));
    if (edit_input_)
        edit_input_->setPlaceholderText(core::market::symbol_hint(3));
    if (edit_ok_)
        edit_ok_->setText(tr("OK"));
}

// ─────────────────────────────────────────────────────────────────────────────
// Inline edit bar
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::show_edit_bar() {
    scroll_timer_.stop();
    edit_input_->setText(symbols_.join(", "));
    edit_bar_->setGeometry(0, 0, width(), height());
    edit_bar_->raise();
    edit_bar_->show();
    edit_input_->setFocus();
    edit_input_->selectAll();
}

void TickerBar::hide_edit_bar() {
    edit_bar_->hide();
    if (total_width_ > 0 && isVisible())
        scroll_timer_.start();
}

void TickerBar::commit_edit() {
    QStringList updated;
    for (const QString& s : edit_input_->text().split(',')) {
        const QString t = s.trimmed().toUpper();
        if (!t.isEmpty())
            updated << t;
    }

    hide_edit_bar();

    if (updated.isEmpty() || updated == symbols_)
        return;

    symbols_ = updated;
    save_symbols();
    emit symbols_changed(symbols_);
}

// ─────────────────────────────────────────────────────────────────────────────
// Paint
// ─────────────────────────────────────────────────────────────────────────────

void TickerBar::paintEvent(QPaintEvent*) {
    if (entries_.isEmpty() || total_width_ <= 0)
        return;

    QPainter p(this);
    p.setRenderHint(QPainter::TextAntialiasing);

    // Font, metrics, strings, widths, colours and the laid-out text all come from
    // the cache built in rebuild_entry_cache(). Nothing here formats, measures or
    // shapes text — see P9.
    p.setFont(ticker_font_);

    const int text_y = (height() + ticker_fm_.ascent() - ticker_fm_.descent()) / 2;
    const int viewport_w = width();
    double x = -offset_;
    const int passes = (viewport_w / total_width_) + 2;
    // Pixel-identical to drawText(QPointF(x, text_y), text) — the runs carry
    // drawText's own shaping with positions relative to the baseline.
    auto draw_runs = [&p, text_y](double at_x, const QList<QGlyphRun>& runs) {
        for (const auto& run : runs)
            p.drawGlyphRun(QPointF(at_x, text_y), run);
    };

    for (int pass = 0; pass < passes; ++pass) {
        for (const auto& e : entries_) {
            // Skip entries scrolled off either edge. The old loop drew every
            // entry of every pass regardless of visibility.
            if (x + e.total_width < 0 || x > viewport_w) {
                x += e.total_width;
                continue;
            }

            p.setPen(symbol_color_);
            draw_runs(x, e.symbol_runs);
            x += e.symbol_width + kSegmentGap;

            p.setPen(e.saved ? e.change_col : price_color_);
            draw_runs(x, e.price_runs);
            x += e.price_width + kSegmentGap;

            p.setPen(e.change_col);
            draw_runs(x, e.change_runs);
            x += e.change_width + kItemSpacing;
        }
    }
}

} // namespace fincept::screens
