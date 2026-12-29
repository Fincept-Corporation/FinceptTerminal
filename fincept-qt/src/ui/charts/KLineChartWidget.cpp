#include "ui/charts/KLineChartWidget.h"

#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#ifdef HAS_QT_WEBENGINE
#    include <QWebEnginePage>
#    include <QWebEngineProfile>
#    include <QWebEngineSettings>
#    include <QWebEngineView>
#endif

#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLibraryInfo>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPointer>
#include <QShowEvent>
#include <QTimeZone>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace fincept::ui {

#ifdef HAS_QT_WEBENGINE
namespace {
// QWebEngineView delivers context-menu events to the view subclass in Qt 6, so
// we override contextMenuEvent to replace the default web menu with our native
// trading menu. The price under the cursor is resolved asynchronously via JS.
class ChartWebView : public QWebEngineView {
  public:
    explicit ChartWebView(KLineChartWidget* host) : QWebEngineView(host), host_(host) {}

  protected:
    void contextMenuEvent(QContextMenuEvent* e) override {
        if (host_ && host_->trading_menu_enabled()) {
            host_->show_chart_context_menu(e->pos().y(), e->globalPos());
            e->accept();
            return; // suppress the default WebEngine context menu
        }
        QWebEngineView::contextMenuEvent(e);
    }

  private:
    KLineChartWidget* host_;
};

// The page's own questions: the numbers of an indicator, the text of an annotation, "remove all
// drawings". Qt would head them "Javascript Prompt - file:///C:/…".
class ChartWebPage : public QWebEnginePage {
  public:
    explicit ChartWebPage(QWebEngineView* view) : QWebEnginePage(view), view_(view) {}

  protected:
    void javaScriptAlert(const QUrl&, const QString& message) override {
        QMessageBox::information(view_, KLineChartWidget::tr("Chart"), message);
    }
    bool javaScriptConfirm(const QUrl&, const QString& message) override {
        return QMessageBox::question(view_, KLineChartWidget::tr("Chart"), message, QMessageBox::Yes | QMessageBox::No,
                                     QMessageBox::No) == QMessageBox::Yes;
    }
    bool javaScriptPrompt(const QUrl&, const QString& message, const QString& initial, QString* result) override {
        bool ok = false;
        const QString text =
            QInputDialog::getText(view_, KLineChartWidget::tr("Chart"), message, QLineEdit::Normal, initial, &ok);
        if (ok && result)
            *result = text;
        return ok;
    }

  private:
    QWebEngineView* view_;
};

// HAS_QT_WEBENGINE is a COMPILE-time flag (Qt WebEngine was present on the build
// machine). It says nothing about whether the *runtime* the app actually ships
// with is complete. Qt WebEngine spawns a helper process — QtWebEngineProcess
// (.exe on Windows) — and loads ICU/resource .pak files alongside it. If the
// deployment is missing the helper (e.g. the installer didn't bundle it), the
// Chromium bootstrap calls abort() the instant a QWebEngineView is constructed,
// taking the whole app down — and it cannot be caught in C++. So we must detect
// a broken/absent runtime BEFORE creating any view and degrade to the Qt-Charts
// fallback. Probe the locations Qt searches for the helper: the
// QTWEBENGINEPROCESS_PATH override, the Qt libexec dir, the app dir, an app/bin
// subdir and, on macOS, the Helpers/ app inside QtWebEngineCore.framework.
// Presence is necessary but not sufficient — see g_kline_renderer_broken.
bool webengine_runtime_available() {
#    ifdef Q_OS_WIN
    const QString proc = QStringLiteral("QtWebEngineProcess.exe");
#    else
    const QString proc = QStringLiteral("QtWebEngineProcess");
#    endif
    // When this override is set Qt searches ONLY it (and aborts if it's wrong),
    // so the probe must not fall through to the default locations.
    const QString override_path = qEnvironmentVariable("QTWEBENGINEPROCESS_PATH");
    if (!override_path.isEmpty())
        return QFileInfo::exists(override_path);

    const QString app = QCoreApplication::applicationDirPath();
    QStringList candidates = {
        QLibraryInfo::path(QLibraryInfo::LibraryExecutablesPath) + QStringLiteral("/") + proc,
        app + QStringLiteral("/") + proc,
        app + QStringLiteral("/bin/") + proc,
    };
#    ifdef Q_OS_MACOS
    // A framework build never puts the helper in libexec/, so without these the
    // probe failed on every Mac and KLineChart was silently never used there.
    for (const QString& helpers : {QStringLiteral("/QtWebEngineCore.framework/Helpers/"),
                                   QStringLiteral("/QtWebEngineCore.framework/Versions/A/Helpers/")}) {
        const QString rel = helpers + proc + QStringLiteral(".app/Contents/MacOS/") + proc;
        candidates << app + QStringLiteral("/../Frameworks") + rel           // deployed .app
                   << QLibraryInfo::path(QLibraryInfo::LibrariesPath) + rel; // dev build vs. Qt install
    }
#    endif
    for (const QString& c : candidates) {
        if (QFileInfo::exists(c))
            return true;
    }
    return false;
}

// The helper being present does not mean it can run (#411): with
// resources/v8_context_snapshot.bin missing from the deployment, every renderer
// hits a Chromium FATAL (exit 0x80000003) during startup — the view stays blank
// and loadFinished(true) never arrives. Once any chart sees its renderer die
// before the page came up, later charts skip WebEngine for the rest of the
// session instead of each spawning (and losing) another renderer. GUI-thread only.
bool g_kline_renderer_broken = false;

QString kline_termination_status_name(QWebEnginePage::RenderProcessTerminationStatus status) {
    switch (status) {
        case QWebEnginePage::NormalTerminationStatus:
            return QStringLiteral("normal");
        case QWebEnginePage::AbnormalTerminationStatus:
            return QStringLiteral("abnormal");
        case QWebEnginePage::CrashedTerminationStatus:
            return QStringLiteral("crashed");
        case QWebEnginePage::KilledTerminationStatus:
            return QStringLiteral("killed");
    }
    return QStringLiteral("unknown");
}
} // namespace
#endif

KLineChartWidget::KLineChartWidget(QWidget* parent) : QWidget(parent) {
    setObjectName("klineChartWidget");

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // The time axis defaults to the user's own zone; hosts showing a market in
    // another zone call set_timezone() with the exchange's IANA id.
    timezone_ = QString::fromUtf8(QTimeZone::systemTimeZoneId());

    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this, [this]() { apply_theme(); });

#ifndef HAS_QT_WEBENGINE
    auto* fallback = new QLabel(this);
    fallback->setObjectName("klineFallback");
    fallback->setText(tr("Advanced charting unavailable.\nInstall Qt WebEngine to enable KLineChart."));
    fallback->setAlignment(Qt::AlignCenter);
    layout->addWidget(fallback, 1);
#endif
}

bool KLineChartWidget::is_available() const {
#ifdef HAS_QT_WEBENGINE
    // Computed once: the runtime layout can't change while the app is running.
    static const bool present = []() {
        const bool found = webengine_runtime_available();
        if (!found)
            LOG_WARN("KLineChart", "Qt WebEngine runtime not found (QtWebEngineProcess missing from "
                                   "deployment) — falling back to the Qt-Charts chart");
        return found;
    }();
    return present && !g_kline_renderer_broken;
#else
    return false;
#endif
}

void KLineChartWidget::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    ensure_web_view();
    install_chart_event_filter();
}

void KLineChartWidget::ensure_web_view() {
#ifdef HAS_QT_WEBENGINE
    if (initialized_)
        return;
    // Defense-in-depth: never create a QWebEngineView when the runtime helper is
    // absent — doing so aborts the process — or once a renderer has already
    // failed to start this session. Callers normally gate on is_available(), but
    // guard here too so any direct user is crash-safe.
    if (!is_available())
        return;
    initialized_ = true;

    web_view_ = new ChartWebView(this);
    web_view_->setObjectName("klineWebView");
    web_view_->setPage(new ChartWebPage(web_view_)); // before anything is set on the page

    // The bundled chart html/js is local and changes across releases — never
    // serve a stale cached copy, or edits silently fail to take effect.
    web_view_->page()->profile()->setHttpCacheType(QWebEngineProfile::NoCache);

    auto* settings = web_view_->page()->settings();
    settings->setAttribute(QWebEngineSettings::JavascriptEnabled, true);
    settings->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, true);
    settings->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);

    connect(web_view_, &QWebEngineView::loadFinished, this, &KLineChartWidget::on_load_finished);
    connect(web_view_, &QWebEngineView::titleChanged, this, &KLineChartWidget::on_title_changed);
    // A dead renderer never reports loadFinished(true); without this the page
    // stays blank forever and every set_candles() sits in pending_js_ (#411).
    connect(web_view_->page(), &QWebEnginePage::renderProcessTerminated, this,
            [this](QWebEnginePage::RenderProcessTerminationStatus status, int exit_code) {
                if (status == QWebEnginePage::NormalTerminationStatus)
                    return;
                fail_runtime(QStringLiteral("renderer process %1 (exit code 0x%2)")
                                 .arg(kline_termination_status_name(status))
                                 .arg(static_cast<quint32>(exit_code), 8, 16, QLatin1Char('0')));
            });

    // Resolved across every shipped layout — on the macOS bundle the page lives
    // in Contents/Resources/, not beside the binary, and a missing page meant a
    // permanently blank chart there.
    const QString html_path = AppPaths::bundled_resource(QStringLiteral("charts/klinechart.html"));
    QUrl url = QUrl::fromLocalFile(html_path);
    url.setQuery(QStringLiteral("v=%1").arg(QDateTime::currentMSecsSinceEpoch())); // cache-bust
    web_view_->load(url);

    layout()->addWidget(web_view_);
    arm_load_watchdog();
#endif
}

void KLineChartWidget::arm_load_watchdog() {
#ifdef HAS_QT_WEBENGINE
    // `this` as context: the shot is dropped if the widget is destroyed first. It cannot be
    // cancelled, so the handler re-checks state instead.
    QTimer::singleShot(kLoadWatchdogMs, this, [this]() {
        if (failed_ || page_ready_ || !web_view_)
            return; // loaded, or already on the failure path
        if (!isVisible()) {
            // Hidden (tab switched away while loading): a throttled background page is not
            // evidence of a broken runtime — judge it once it is on screen again.
            arm_load_watchdog();
            return;
        }
        fail_runtime(QStringLiteral("chart page did not finish loading within %1 s").arg(kLoadWatchdogMs / 1000));
    });
#endif
}

void KLineChartWidget::on_load_finished(bool ok) {
    if (failed_)
        return;
    if (!ok) {
        // We load exactly one local page, so a failed load means the chart can
        // never come up (missing klinechart.html or a renderer that died while
        // loading). A late failure on an already-working page is left alone.
        if (!page_ready_)
            fail_runtime(QStringLiteral("chart page failed to load"));
        return;
    }
    page_ready_ = true;
    push_page_state(); // theme, time zone, precision, settings — before any queued candles
    flush_pending();
    install_chart_event_filter(); // render widget exists by now
    emit chart_ready();
}

void KLineChartWidget::fail_runtime(const QString& reason) {
    if (failed_)
        return;
    failed_ = true;
    const bool was_ready = page_ready_;
    page_ready_ = false;
    pending_js_.clear();

#ifdef HAS_QT_WEBENGINE
    // A renderer that dies before the page ever loaded is a broken runtime, not
    // a one-off crash — stop later charts from trying WebEngine at all.
    if (!was_ready)
        g_kline_renderer_broken = true;
    if (web_view_) {
        // We may be inside one of the view's own signals — never delete it here.
        web_view_->hide();
        web_view_->deleteLater();
        web_view_ = nullptr;
    }
#endif

    LOG_ERROR("KLineChart", QStringLiteral("Qt WebEngine chart failed: %1 (%2) — falling back to the native chart")
                                .arg(reason, was_ready ? QStringLiteral("after the page loaded")
                                                       : QStringLiteral("before the page loaded")));

    // Queued: hosts typically deleteLater() this widget in response, and we may
    // still be on the Chromium callback stack.
    QPointer<KLineChartWidget> self = this;
    QTimer::singleShot(0, this, [self] {
        if (self)
            emit self->runtime_failed();
    });
}

void KLineChartWidget::run_js(const QString& js) {
#ifdef HAS_QT_WEBENGINE
    if (failed_)
        return; // the view is gone; the host is switching to its native chart
    if (!page_ready_) {
        // The page may never become ready (load failed / runtime missing) while
        // callers keep pushing candles; bound the backlog instead of growing
        // forever. Dropping the oldest keeps the most recent chart state.
        constexpr qsizetype kKlinePendingJsCap = 512;
        while (pending_js_.size() >= kKlinePendingJsCap)
            pending_js_.dequeue();
        pending_js_.enqueue(js);
        return;
    }
    if (!web_view_)
        return;
    web_view_->page()->runJavaScript(js);
#else
    Q_UNUSED(js);
#endif
}

void KLineChartWidget::flush_pending() {
#ifdef HAS_QT_WEBENGINE
    if (!web_view_)
        return;
    while (!pending_js_.isEmpty()) {
        web_view_->page()->runJavaScript(pending_js_.dequeue());
    }
#endif
}

namespace {
// Build `fn.apply(null,[...])` with every argument JSON-encoded. Interpolating
// values straight into '%1' quotes lets any value containing a quote terminate
// the literal and append arbitrary script — and this page runs with
// JavascriptEnabled + LocalContentCanAccessFileUrls, so injected script reads
// local files. Callers currently pass trusted values (theme colours, formatted
// numbers, fixed indicator names), but the chart takes indicator/pane names
// from callers that may one day be symbol- or config-derived; encoding here
// makes that safe by construction rather than by convention.
QString kline_js_call(const QString& fn, const QJsonArray& args) {
    const QString json = QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact));
    return QStringLiteral("%1.apply(null,%2)").arg(fn, json);
}

/// A candle as the page takes it: the time in milliseconds.
QJsonObject kline_page_candle(const QJsonObject& src) {
    QJsonObject dst;
    dst[QStringLiteral("timestamp")] =
        static_cast<double>(src[QStringLiteral("timestamp")].toVariant().toLongLong()) * 1000.0;
    dst[QStringLiteral("open")] = src[QStringLiteral("open")].toDouble();
    dst[QStringLiteral("high")] = src[QStringLiteral("high")].toDouble();
    dst[QStringLiteral("low")] = src[QStringLiteral("low")].toDouble();
    dst[QStringLiteral("close")] = src[QStringLiteral("close")].toDouble();
    dst[QStringLiteral("volume")] = src[QStringLiteral("volume")].toDouble();
    if (const QJsonValue session = src[QStringLiteral("session")]; session.isDouble())
        dst[QStringLiteral("session")] = session;
    return dst;
}
} // namespace

void KLineChartWidget::set_candles(const QJsonArray& candles, int bar_secs, bool refresh) {
    if (candles.isEmpty())
        return;

    QJsonArray converted;
    for (const auto& v : candles)
        converted.append(kline_page_candle(v.toObject()));
    const QJsonObject info{{QStringLiteral("bar"), bar_secs}, {QStringLiteral("refresh"), refresh}};
    run_js(kline_js_call(QStringLiteral("window.setCandles"), {converted, info}));
}

void KLineChartWidget::update_candle(const QJsonObject& candle) {
    run_js(kline_js_call(QStringLiteral("window.updateCandle"), {kline_page_candle(candle)}));
}

void KLineChartWidget::set_drawings(int series, const QJsonArray& drawings, const QString& note,
                                    bool other_instrument) {
    const QString js = kline_js_call(QStringLiteral("window.setDrawings"), {series, drawings, note, other_instrument});
#ifdef HAS_QT_WEBENGINE
    if (page_ready_ && !failed_ && web_view_) {
        // The answer holds a change the page has not reported yet, if there is one.
        QPointer<KLineChartWidget> self = this;
        web_view_->page()->runJavaScript(js, [self](const QVariant& before) {
            if (self)
                self->on_page_state(before.toString());
        });
        return;
    }
#endif
    run_js(js); // nobody has drawn on a page that is not there yet
}

void KLineChartWidget::on_title_changed(const QString& title) {
#ifdef HAS_QT_WEBENGINE
    if (!page_ready_ || failed_ || !web_view_)
        return;
    QPointer<KLineChartWidget> self = this;
    if (title.startsWith(QLatin1String("KLineOrder #"))) {
        web_view_->page()->runJavaScript(QStringLiteral("window.takeMovedLine()"), [self](const QVariant& moved) {
            const QJsonObject line = QJsonDocument::fromJson(moved.toString().toUtf8()).object();
            if (self && line.value(QStringLiteral("price")).toDouble() > 0)
                emit self->order_line_moved(line.value(QStringLiteral("id")).toString(),
                                            line.value(QStringLiteral("price")).toDouble());
        });
        return;
    }
    if (!title.startsWith(QLatin1String("KLineChart #")))
        return;
    web_view_->page()->runJavaScript(QStringLiteral("window.chartState()"), [self](const QVariant& state) {
        if (self)
            self->on_page_state(state.toString());
    });
#else
    Q_UNUSED(title);
#endif
}

void KLineChartWidget::on_page_state(const QString& json) {
    const QJsonObject state = QJsonDocument::fromJson(json.toUtf8()).object();
    if (state.isEmpty())
        return;
    QJsonObject settings;
    for (const auto& key : {QStringLiteral("type"), QStringLiteral("scale"), QStringLiteral("indicators")})
        settings.insert(key, state.value(key));
    if (settings != chart_settings_) {
        chart_settings_ = settings;
        emit chart_settings_changed();
    }
    emit drawings_changed(state.value(QStringLiteral("seq")).toInt(),
                          state.value(QStringLiteral("drawings")).toArray());
}

void KLineChartWidget::set_chart_settings(const QJsonObject& settings) {
    if (settings == chart_settings_)
        return;
    chart_settings_ = settings;
    if (page_ready_)
        run_js(kline_js_call(QStringLiteral("window.applySettings"), {chart_settings_}));
}

void KLineChartWidget::add_indicator(const QString& name, const QString& pane_id) {
    if (pane_id.isEmpty())
        run_js(kline_js_call(QStringLiteral("window.addIndicator"), {name}));
    else
        run_js(kline_js_call(QStringLiteral("window.addIndicator"), {name, pane_id}));
}

void KLineChartWidget::remove_indicator(const QString& name, const QString& pane_id) {
    if (pane_id.isEmpty())
        run_js(kline_js_call(QStringLiteral("window.removeIndicator"), {name}));
    else
        run_js(kline_js_call(QStringLiteral("window.removeIndicator"), {name, pane_id}));
}

void KLineChartWidget::set_position_line(double price, const QString& label, const QString& color_hex) {
    run_js(kline_js_call(QStringLiteral("window.setPositionLine"), {price, label, color_hex}));
}

void KLineChartWidget::clear_position_line() {
    run_js(QStringLiteral("window.clearPositionLine()"));
}

QString KLineChartWidget::order_lines_js() const {
    QJsonArray lines;
    for (const ChartOrderLine& line : order_lines_) {
        const QColor color = order_line_color(line.kind);
        lines.append(QJsonObject{{"id", line.id},
                                 {"price", line.price},
                                 {"text", line.text},
                                 {"color", color.name()},
                                 {"ink", colors::contrast_text_on(color).name()},
                                 {"movable", line.movable},
                                 {"entry", line.entry},
                                 {"worth", line.worth},
                                 {"unit", line.unit}});
    }
    // 1,23,45,678.9 or 12,345,678.9, as the user has numbers written everywhere else.
    const QString sample = formatting::number(12345678.9, 1);
    const QString decimal = sample.size() > 2 ? QString(sample.at(sample.size() - 2)) : QStringLiteral(".");
    const bool indian = sample.size() > 1 && !sample.at(1).isDigit();
    const bool western = !indian && sample.size() > 2 && !sample.at(2).isDigit();
    const QString group = indian ? QString(sample.at(1)) : western ? QString(sample.at(2)) : QString();
    return kline_js_call(QStringLiteral("window.setNumberStyle"), {decimal, group, indian}) + QLatin1Char(';') +
           kline_js_call(QStringLiteral("window.setOrderLines"), {lines});
}

void KLineChartWidget::set_order_lines(const QVector<ChartOrderLine>& lines) {
    order_lines_ = lines;
    if (page_ready_)
        run_js(order_lines_js());
}

void KLineChartWidget::clear() {
    run_js(QStringLiteral("window.clearChart()"));
}

QString KLineChartWidget::theme_js() const {
    const auto& tm = ThemeManager::instance();
    const ThemeTokens& t = tm.tokens();
    const auto hex = [](const char* c) { return QColor(c).name(); };

    QJsonArray palette;
    for (int i = 0; i < ThemeManager::kChartColorCount; ++i)
        palette.append(tm.chart_color(i).name());

    QJsonObject o;
    o[QStringLiteral("bg")] = hex(t.bg_base);
    o[QStringLiteral("surface")] = hex(t.bg_surface);
    o[QStringLiteral("raised")] = hex(t.bg_raised);
    o[QStringLiteral("hover")] = hex(t.bg_hover);
    o[QStringLiteral("borderDim")] = hex(t.border_dim);
    o[QStringLiteral("borderMed")] = hex(t.border_med);
    o[QStringLiteral("textPrimary")] = hex(t.text_primary);
    o[QStringLiteral("textSecondary")] = hex(t.text_secondary);
    o[QStringLiteral("textTertiary")] = hex(t.text_tertiary);
    o[QStringLiteral("textDim")] = hex(t.text_dim);
    o[QStringLiteral("accent")] = hex(t.accent);
    o[QStringLiteral("textOnAccent")] = hex(t.text_on_accent);
    o[QStringLiteral("up")] = hex(t.positive);
    o[QStringLiteral("down")] = hex(t.negative);
    o[QStringLiteral("flat")] = hex(t.text_tertiary);
    // Text on the last-price tag, which is filled with the up or down colour.
    o[QStringLiteral("onDirection")] = tm.contrast_text_on(QColor(t.positive)).name();
    o[QStringLiteral("onPalette")] = tm.contrast_text_on(tm.chart_color(0)).name();
    o[QStringLiteral("palette")] = palette;
    o[QStringLiteral("fontFamily")] = QString::fromUtf8(t.font_family);
    o[QStringLiteral("fontPx")] = t.font_size_base;
    return kline_js_call(QStringLiteral("window.applyTheme"), {o});
}

QString KLineChartWidget::texts_js() const {
    const QJsonObject o{
        {QStringLiteral("removeDrawing"), tr("Remove Drawing")},
        {QStringLiteral("removeDrawingTip"), tr("Remove the selected drawing (Delete). Click a drawing to select it.")},
        {QStringLiteral("clearDrawings"), tr("Remove all drawings shown on this chart (%1)?")},
        {QStringLiteral("annotationText"), tr("Text of the annotation:")},
        {QStringLiteral("indicatorNumbers"), tr("Parameters for %1 (comma-separated):")},
        {QStringLiteral("params"), tr("%1 takes numbers above zero, separated by commas.")},
        {QStringLiteral("paramCount"), tr("%1 takes numbers above zero, separated by commas, as many as before: %2.")},
    };
    return kline_js_call(QStringLiteral("window.setTexts"), {o});
}

void KLineChartWidget::push_page_state() {
#ifdef HAS_QT_WEBENGINE
    if (!page_ready_ || failed_ || !web_view_)
        return;
    QWebEnginePage* page = web_view_->page();
    page->runJavaScript(theme_js());
    if (!timezone_.isEmpty())
        page->runJavaScript(kline_js_call(QStringLiteral("window.setTimezone"), {timezone_}));
    if (price_precision_ >= 0)
        page->runJavaScript(kline_js_call(QStringLiteral("window.setPrecision"), {price_precision_, volume_precision_}));
    page->runJavaScript(texts_js());
    if (!chart_settings_.isEmpty())
        page->runJavaScript(kline_js_call(QStringLiteral("window.applySettings"), {chart_settings_}));
    if (!order_lines_.isEmpty())
        page->runJavaScript(order_lines_js());
#endif
}

void KLineChartWidget::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::LanguageChange && page_ready_)
        run_js(texts_js());
}

void KLineChartWidget::apply_theme() {
    // Before the page is ready there is nothing to do: on_load_finished()
    // pushes the theme in effect at that moment.
    if (!page_ready_)
        return;
    run_js(theme_js());
    if (!order_lines_.isEmpty())
        run_js(order_lines_js()); // they carry their colours
}

void KLineChartWidget::set_timezone(const QString& iana) {
    QString zone = iana.trimmed();
    if (zone.isEmpty())
        zone = QString::fromUtf8(QTimeZone::systemTimeZoneId());
    if (zone == timezone_)
        return;
    timezone_ = zone;
    if (page_ready_ && !timezone_.isEmpty())
        run_js(kline_js_call(QStringLiteral("window.setTimezone"), {timezone_}));
}

void KLineChartWidget::set_price_precision(int price, int volume) {
    if (qMax(0, price) == price_precision_ && qMax(0, volume) == volume_precision_)
        return;
    price_precision_ = qMax(0, price);
    volume_precision_ = qMax(0, volume);
    if (page_ready_)
        run_js(kline_js_call(QStringLiteral("window.setPrecision"), {price_precision_, volume_precision_}));
}

void KLineChartWidget::show_chart_context_menu(int local_y, const QPoint& global_pos) {
    if (menu_open_)
        return; // a paired event for the same right-click — ignore
    menu_open_ = true;

    // The menu MUST be shown synchronously, in direct response to the right-click
    // event. On macOS a QMenu popped later (e.g. from an async runJavaScript
    // callback) silently fails to display. So exec() here, then resolve the
    // cursor price asynchronously only once the user has actually chosen Buy/Sell.
    QMenu menu;
    QAction* buy_act = menu.addAction(tr("Buy"));
    menu.addAction(tr("Sell")); // non-buy, non-watchlist choice ⇒ Sell (see below)
    menu.addSeparator();
    QAction* wl_act = menu.addAction(tr("Add to watchlist"));

    QAction* chosen = menu.exec(global_pos);
    // Clear the guard after this event burst so the right-click's paired event
    // (some platforms deliver both a mouse-press and a ContextMenu) can't pop a
    // second menu, but the next genuine right-click can.
    QPointer<KLineChartWidget> self = this;
    QTimer::singleShot(0, this, [self] {
        if (self)
            self->menu_open_ = false;
    });

    if (!chosen)
        return;
    if (chosen == wl_act) {
        emit add_to_watchlist_requested();
        return;
    }
    const bool is_buy = (chosen == buy_act);

#ifdef HAS_QT_WEBENGINE
    if (web_view_ && page_ready_) {
        QPointer<KLineChartWidget> self = this;
        web_view_->page()->runJavaScript(QStringLiteral("window.priceAtY(%1)").arg(local_y),
                                         [self, is_buy](const QVariant& v) {
                                             if (!self)
                                                 return;
                                             bool ok = false;
                                             const double price = v.toDouble(&ok);
                                             self->emit_trade(is_buy, (ok && price > 0) ? price : -1.0);
                                         });
        return;
    }
#endif
    Q_UNUSED(local_y);
    emit_trade(is_buy, -1.0); // no chart price — the ticket falls back to the LTP
}

void KLineChartWidget::emit_trade(bool is_buy, double price) {
    if (is_buy)
        emit buy_requested(price);
    else
        emit sell_requested(price);
}

void KLineChartWidget::install_chart_event_filter() {
#ifdef HAS_QT_WEBENGINE
    if (!web_view_ || !trading_menu_)
        return;
    // The render widget (focusProxy) is created lazily — after the page's render
    // process is up. Retry until it exists, then filter it for right-clicks.
    QWidget* proxy = web_view_->focusProxy();
    if (!proxy) {
        // showEvent() and on_load_finished() both call in here; without this flag
        // every call started ANOTHER self-rescheduling 50 ms chain, and all of
        // them kept spinning if the render widget never appeared.
        if (proxy_retry_pending_)
            return;
        proxy_retry_pending_ = true;
        QPointer<KLineChartWidget> self = this;
        QTimer::singleShot(50, this, [self] {
            if (!self)
                return;
            self->proxy_retry_pending_ = false;
            self->install_chart_event_filter();
        });
        return;
    }
    if (proxy == filtered_proxy_)
        return; // already filtering this one
    if (filtered_proxy_)
        filtered_proxy_->removeEventFilter(this);
    proxy->installEventFilter(this);
    filtered_proxy_ = proxy;
#endif
}

bool KLineChartWidget::eventFilter(QObject* obj, QEvent* ev) {
#ifdef HAS_QT_WEBENGINE
    if (trading_menu_ && obj == filtered_proxy_) {
        if (ev->type() == QEvent::ContextMenu) {
            auto* cme = static_cast<QContextMenuEvent*>(ev);
            show_chart_context_menu(cme->pos().y(), cme->globalPos());
            return true; // consume — no default Chromium menu
        }
        if (ev->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(ev);
            if (me->button() == Qt::RightButton) {
                show_chart_context_menu(static_cast<int>(me->position().y()), me->globalPosition().toPoint());
                return true;
            }
        }
    }
#endif
    return QWidget::eventFilter(obj, ev);
}

} // namespace fincept::ui
