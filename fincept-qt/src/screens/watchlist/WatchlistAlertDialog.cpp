#include "screens/watchlist/WatchlistAlertDialog.h"

#include "datahub/DataHub.h"
#include "screens/watchlist/WatchlistAlertLogic.h"
#include "services/markets/MarketDataService.h"
#include "services/markets/WatchlistAlertService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace colors = fincept::ui::colors;
namespace fonts = fincept::ui::fonts;
using services::WatchlistAlertService;

namespace {
constexpr int kWlaIdRole = Qt::UserRole + 1;

enum WladColumn { kWladOn, kWladSymbol, kWladCondition, kWladRepeat, kWladFired, kWladState, kWladColumnCount };

/// Sets a stylesheet only when its text changed (each set re-polishes the subtree).
void wlad_set_css(QWidget* w, const QString& css) {
    if (w->styleSheet() != css)
        w->setStyleSheet(css);
}
} // namespace

WatchlistAlertDialog::WatchlistAlertDialog(const QString& symbol, const QString& watchlist_id,
                                           const services::QuoteData* quote, QWidget* parent)
    : QDialog(parent), symbol_(symbol), watchlist_id_(watchlist_id) {
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(all_symbols() ? tr("All alerts") : tr("Alerts — %1").arg(symbol));
    use_quote(symbol, quote);
    build_ui();
    reload();
    refresh_theme();
    connect(&WatchlistAlertService::instance(), &WatchlistAlertService::alerts_changed, this,
            &WatchlistAlertDialog::reload);
    connect(&WatchlistAlertService::instance(), &WatchlistAlertService::checks_changed, this,
            &WatchlistAlertDialog::refresh_states);
    // Restyled once an appearance change has settled (never inside theme_changed).
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { refresh_theme(); });
    resize(760, 420);
}

void WatchlistAlertDialog::use_quote(const QString& symbol, const services::QuoteData* quote) {
    last_price_ = 0;
    price_digits_ = 2;
    if (!quote || !(quote->price > 0))
        return;
    last_price_ = quote->price;
    fmt::InstrumentFmt inst = fmt::instrument_for_symbol(symbol, quote->currency);
    if (quote->price_digits >= 0)
        inst.decimals = quote->price_digits;
    price_digits_ = fmt::price_decimals(quote->price, inst);
}

QVector<WatchlistAlert> WatchlistAlertDialog::shown_alerts() const {
    auto& svc = WatchlistAlertService::instance();
    return all_symbols() ? svc.alerts() : svc.alerts_for(symbol_);
}

QString WatchlistAlertDialog::state_text(const WatchlistAlert& alert) {
    if (!alert.enabled)
        return tr("Off");
    const auto check = WatchlistAlertService::instance().check_of(alert);
    if (check.problem.isEmpty())
        return tr("Watching");
    return tr("Not checked since %1: %2").arg(fmt::date_time(check.checked_at, fmt::DateStyle::Short), check.problem);
}

void WatchlistAlertDialog::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(12, 12, 12, 12);
    root->setSpacing(8);

    title_ = new QLabel(this);
    title_->setText(all_symbols()     ? tr("Alerts of all symbols, on a watchlist or not")
                    : last_price_ > 0 ? tr("%1 — last %2").arg(symbol_, fmt::number(last_price_, price_digits_))
                                      : symbol_);
    root->addWidget(title_);

    status_ = new QLabel(this);
    status_->setWordWrap(true);
    root->addWidget(status_);

    table_ = new QTableWidget(0, kWladColumnCount, this);
    table_->setAccessibleName(tr("Alerts"));
    table_->setHorizontalHeaderLabels(
        {tr("ON"), tr("SYMBOL"), tr("CONDITION"), tr("REPEAT"), tr("LAST FIRED"), tr("STATUS")});
    table_->setColumnHidden(kWladSymbol, !all_symbols());
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(kWladState, QHeaderView::Stretch);
    table_->verticalHeader()->setVisible(false);
    // Rows as tall as their text: the reason an alert is not checked is a whole sentence.
    table_->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int, int) { edit_selected(); });
    connect(table_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (!item || item->column() != kWladOn)
            return;
        const qint64 id = item->data(kWlaIdRole).toLongLong();
        const bool on = item->checkState() == Qt::Checked;
        // Queued: the change rebuilds the table, and with it the item that is telling us.
        QMetaObject::invokeMethod(
            this,
            [this, id, on]() {
                const auto r = WatchlistAlertService::instance().set_enabled(id, on);
                error_ =
                    r.is_ok() ? QString() : tr("Could not update the alert: %1").arg(QString::fromStdString(r.error()));
                reload(); // after a failure the box shows what is stored
            },
            Qt::QueuedConnection);
    });
    root->addWidget(table_, 1);

    auto* buttons = new QHBoxLayout;
    add_btn_ = new QPushButton(tr("New alert"), this);
    edit_btn_ = new QPushButton(tr("Edit"), this);
    delete_btn_ = new QPushButton(tr("Delete"), this);
    delete_btn_->setProperty("fincept_agent_risk", "delete");
    buttons->addWidget(add_btn_);
    buttons->addWidget(edit_btn_);
    buttons->addWidget(delete_btn_);
    buttons->addStretch();
    root->addLayout(buttons);
    add_btn_->setVisible(!all_symbols()); // an alert is made from its symbol's row
    connect(add_btn_, &QPushButton::clicked, this, [this]() {
        WatchlistAlert a;
        a.symbol = symbol_;
        a.watchlist_id = watchlist_id_;
        a.ma_period = 50;
        start_edit(a);
    });
    connect(edit_btn_, &QPushButton::clicked, this, &WatchlistAlertDialog::edit_selected);
    connect(delete_btn_, &QPushButton::clicked, this, &WatchlistAlertDialog::delete_selected);

    editor_ = new QWidget(this);
    auto* form = new QFormLayout(editor_);
    form->setContentsMargins(0, 6, 0, 0);
    editor_symbol_ = new QLabel(editor_);
    form->addRow(tr("Symbol"), editor_symbol_);
    form->setRowVisible(editor_symbol_, all_symbols()); // else it is in the title
    kind_ = new QComboBox(editor_);
    for (const QString& k : WatchlistAlertService::kinds())
        kind_->addItem(WatchlistAlertService::kind_label(k), k);
    form->addRow(tr("When"), kind_);
    threshold_label_ = new QLabel(editor_);
    threshold_ = new QDoubleSpinBox(editor_);
    threshold_->setRange(0, 1e12);
    threshold_->setGroupSeparatorShown(true);
    form->addRow(threshold_label_, threshold_);
    ma_label_ = new QLabel(tr("Average"), editor_);
    ma_period_ = new QComboBox(editor_);
    ma_period_->addItem(tr("50-day"), 50);
    ma_period_->addItem(tr("200-day"), 200);
    form->addRow(ma_label_, ma_period_);
    repeat_ = new QCheckBox(tr("Repeat (re-arm after the condition clears)"), editor_);
    form->addRow(QString(), repeat_);
    enabled_ = new QCheckBox(tr("Enabled"), editor_);
    form->addRow(QString(), enabled_);
    note_ = new QLineEdit(editor_);
    note_->setPlaceholderText(tr("Optional note shown with the notification"));
    form->addRow(tr("Note"), note_);
    auto* eb = new QHBoxLayout;
    save_btn_ = new QPushButton(tr("Save alert"), editor_);
    cancel_btn_ = new QPushButton(tr("Cancel"), editor_);
    eb->addStretch();
    eb->addWidget(cancel_btn_);
    eb->addWidget(save_btn_);
    form->addRow(eb);
    root->addWidget(editor_);
    editor_->setVisible(false);
    connect(kind_, &QComboBox::currentIndexChanged, this, &WatchlistAlertDialog::on_kind_changed);
    connect(save_btn_, &QPushButton::clicked, this, &WatchlistAlertDialog::save_editor);
    connect(cancel_btn_, &QPushButton::clicked, this, [this]() { editor_->setVisible(false); });
}

void WatchlistAlertDialog::refresh_theme() {
    wlad_set_css(this, QStringLiteral("QDialog { background:%1; } QLabel { color:%2; } QCheckBox { color:%2; }")
                          .arg(colors::BG_BASE(), colors::TEXT_SECONDARY()));
    wlad_set_css(title_, QStringLiteral("color:%1; font-size:%2px; font-weight:700;")
                            .arg(colors::AMBER())
                            .arg(fonts::px(1)));
    wlad_set_css(status_,
                QStringLiteral("color:%1; font-size:%2px;").arg(colors::TEXT_TERTIARY()).arg(fonts::px(-2)));
}

void WatchlistAlertDialog::reload() {
    if (!WatchlistAlertService::instance().available()) {
        status_->setText(tr("Alerts need the database upgrade that comes with this version (migration v054); it "
                            "runs at the next start of the application."));
        add_btn_->setEnabled(false);
        return;
    }
    const auto alerts = shown_alerts();
    const qint64 keep = selected_id();
    QSignalBlocker block(table_);
    table_->setRowCount(0);
    for (const auto& a : alerts) {
        const int r = table_->rowCount();
        table_->insertRow(r);
        auto* on = new QTableWidgetItem;
        on->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        on->setCheckState(a.enabled ? Qt::Checked : Qt::Unchecked);
        on->setData(kWlaIdRole, a.id);
        table_->setItem(r, kWladOn, on);
        table_->setItem(r, kWladSymbol, new QTableWidgetItem(a.symbol));
        auto* cond = new QTableWidgetItem(WatchlistAlertService::describe(a));
        cond->setToolTip(a.note);
        table_->setItem(r, kWladCondition, cond);
        table_->setItem(r, kWladRepeat, new QTableWidgetItem(a.repeat ? tr("Yes") : tr("Once")));
        QString fired = fmt::placeholder();
        if (!a.last_triggered_at.isEmpty()) {
            const QDateTime dt = QDateTime::fromString(a.last_triggered_at, Qt::ISODate);
            fired = dt.isValid() ? fmt::date_time(dt, fmt::DateStyle::Short) : a.last_triggered_at;
            if (a.trigger_count > 1)
                fired += QStringLiteral(" (%1×)").arg(a.trigger_count);
        }
        table_->setItem(r, kWladFired, new QTableWidgetItem(fired));
        table_->setItem(r, kWladState, new QTableWidgetItem);
        if (a.id == keep)
            table_->selectRow(r);
    }
    refresh_states();
}

void WatchlistAlertDialog::refresh_states() {
    const auto alerts = shown_alerts();
    int not_checked = 0;
    QSignalBlocker block(table_);
    for (int r = 0; r < table_->rowCount(); ++r) {
        const qint64 id = table_->item(r, kWladOn)->data(kWlaIdRole).toLongLong();
        const auto a = std::find_if(alerts.cbegin(), alerts.cend(), [id](const auto& x) { return x.id == id; });
        if (a == alerts.cend())
            continue;
        const bool problem = a->enabled && !WatchlistAlertService::instance().check_of(*a).problem.isEmpty();
        not_checked += problem ? 1 : 0;
        QTableWidgetItem* cell = table_->item(r, kWladState);
        cell->setText(state_text(*a));
        cell->setForeground(problem ? QBrush(QColor(colors::WARNING())) : QBrush());
    }
    QString line = error_;
    if (line.isEmpty() && not_checked > 0)
        line = tr("%n alert(s) cannot be checked now. STATUS says why.", "", not_checked);
    if (line.isEmpty() && alerts.isEmpty())
        line = all_symbols() ? tr("No alerts yet. Right-click a symbol in a watchlist and choose Alerts… to make one.")
                             : tr("No alerts yet. Alerts are checked on every quote, also while this screen is "
                                  "closed.");
    status_->setText(line);
}

qint64 WatchlistAlertDialog::selected_id() const {
    const int r = table_->currentRow();
    if (r < 0 || !table_->item(r, kWladOn))
        return 0;
    return table_->item(r, kWladOn)->data(kWlaIdRole).toLongLong();
}

void WatchlistAlertDialog::edit_selected() {
    const qint64 id = selected_id();
    for (const auto& a : shown_alerts()) {
        if (a.id == id)
            start_edit(a);
    }
}

void WatchlistAlertDialog::delete_selected() {
    const qint64 id = selected_id();
    if (id <= 0)
        return;
    const auto r = WatchlistAlertService::instance().remove(id);
    error_ = r.is_ok() ? QString() : tr("Could not delete the alert: %1").arg(QString::fromStdString(r.error()));
    if (r.is_ok() && editing_.id == id)
        editor_->setVisible(false); // saving it would change nothing any more
    refresh_states();
}

void WatchlistAlertDialog::start_edit(const WatchlistAlert& a) {
    if (all_symbols()) {
        const QVariant v = datahub::DataHub::instance().peek(services::MarketDataService::quote_topic(a.symbol));
        const auto quote = v.value<services::QuoteData>();
        use_quote(a.symbol, &quote);
        editor_symbol_->setText(
            last_price_ > 0 ? tr("%1 — last %2").arg(a.symbol, fmt::number(last_price_, price_digits_)) : a.symbol);
    }
    editing_ = a;
    QSignalBlocker block(kind_);
    const int ki = kind_->findData(a.kind);
    kind_->setCurrentIndex(ki >= 0 ? ki : 0);
    on_kind_changed();
    const int mi = ma_period_->findData(a.ma_period == 200 ? 200 : 50);
    ma_period_->setCurrentIndex(mi >= 0 ? mi : 0);
    repeat_->setChecked(a.repeat);
    enabled_->setChecked(a.enabled);
    note_->setText(a.note);
    save_btn_->setText(a.id == 0 ? tr("Create alert") : tr("Save alert"));
    editor_->setVisible(true);
    threshold_->setFocus();
}

void WatchlistAlertDialog::on_kind_changed() {
    const QString kind = kind_->currentData().toString();
    const bool has_threshold = WatchlistAlertService::kind_has_threshold(kind);
    threshold_label_->setVisible(has_threshold);
    threshold_->setVisible(has_threshold);
    threshold_label_->setText(WatchlistAlertService::threshold_label(kind));
    const bool ma = WatchlistAlertService::kind_is_ma_cross(kind);
    ma_label_->setVisible(ma);
    ma_period_->setVisible(ma);
    if (has_threshold) {
        int decimals = 2;
        double step = 0.5;
        double usual = 3.0; // what a new alert of this kind starts from
        QString suffix = QStringLiteral(" %");
        if (kind == QLatin1String("price_above") || kind == QLatin1String("price_below")) {
            decimals = price_digits_;
            usual = last_price_ * (kind == QLatin1String("price_above") ? 1.05 : 0.95); // 0 without a quote
            suffix.clear();
        } else if (kind == QLatin1String("volume_spike")) {
            decimals = 1;
            usual = 2.0;
            suffix = QStringLiteral(" ×");
        }
        // The kind the alert already has keeps its level to the last digit.
        const bool own = editing_.kind == kind;
        const double level = own ? std::abs(editing_.threshold) : usual;
        if (own)
            decimals = wl_alerts::level_decimals(level, decimals);
        if (suffix.isEmpty())
            step = std::pow(10.0, 1 - decimals);
        threshold_->setDecimals(decimals);
        threshold_->setSingleStep(step);
        threshold_->setSuffix(suffix);
        threshold_->setValue(level);
    }
}

void WatchlistAlertDialog::save_editor() {
    WatchlistAlert a = editing_;
    if (a.watchlist_id.isEmpty())
        a.watchlist_id = watchlist_id_;
    a.kind = kind_->currentData().toString();
    a.threshold = WatchlistAlertService::kind_has_threshold(a.kind) ? threshold_->value() : 0.0;
    a.ma_period = WatchlistAlertService::kind_is_ma_cross(a.kind) ? ma_period_->currentData().toInt() : 0;
    a.repeat = repeat_->isChecked();
    a.enabled = enabled_->isChecked();
    a.note = note_->text().trimmed();
    if (WatchlistAlertService::kind_has_threshold(a.kind) && !(a.threshold > 0)) {
        error_ = tr("Enter a threshold above zero.");
        refresh_states();
        return;
    }
    const auto r = WatchlistAlertService::instance().save(a);
    error_ = r.is_ok() ? QString() : tr("Could not save the alert: %1").arg(QString::fromStdString(r.error()));
    refresh_states();
    if (r.is_ok())
        editor_->setVisible(false);
}

} // namespace fincept::screens
