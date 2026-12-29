// src/screens/equity_research/EquityExchangeFilings.cpp
#include "screens/equity_research/EquityExchangeFilings.h"

#include "core/instrument/VenueSymbols.h"
#include "datahub/DataHub.h"
#include "screens/equity_research/EquityResearchLinks.h"
#include "services/economics/EconomicsService.h"
#include "services/equity/EquityResearchService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/tables/NumericTableWidgetItem.h"
#include "ui/theme/Theme.h"

#include <QAction>
#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::screens {

namespace exchange_filings_detail {

namespace xf_fmt = ui::formatting;

enum XfColumn { kXfDate, kXfType, kXfTitle, kXfOpen, kXfColumns };
constexpr int kXfUrlRole = Qt::UserRole + 1;

QString xf_type_name(const QString& type) {
    static const QHash<QString, const char*> kNames = {
        {QStringLiteral("results"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Results")},
        {QStringLiteral("annual_report"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Annual report")},
        {QStringLiteral("interim_report"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Interim report")},
        {QStringLiteral("dividend"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Dividend")},
        {QStringLiteral("meeting"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Meeting")},
        {QStringLiteral("insider"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Insiders and holders")},
        {QStringLiteral("buyback"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Buyback")},
        {QStringLiteral("capital"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Share capital")},
        {QStringLiteral("merger"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Merger or purchase")},
        {QStringLiteral("halt"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Trading halt")},
        {QStringLiteral("other"), QT_TRANSLATE_NOOP("EquityExchangeFilings", "Other")},
    };
    const char* name = kNames.value(type, nullptr);
    return name ? QCoreApplication::translate("EquityExchangeFilings", name) : type;
}

/// The day alone, or day and time in the zone of the settings ("the exchange's" is the one stated).
QString xf_date(const services::equity::ExchangeFiling& f) {
    return f.has_time ? xf_fmt::date_time(f.at, xf_fmt::DateStyle::Medium, false, f.at.timeZone())
                      : xf_fmt::calendar_date(f.at.date());
}

/// Rich text, so that a long title wraps and one with "<" is not read as markup.
QString xf_tip(const QString& text) {
    return text.isEmpty() ? QString() : QStringLiteral("<qt>%1</qt>").arg(text.toHtmlEscaped());
}

int xf_row_height() {
    return std::max(22, QFontMetrics(ui::fonts::font(-3)).height() + 8);
}

QLabel* xf_label(const QString& name, QWidget* parent, Qt::TextFormat format = Qt::PlainText) {
    auto* label = new QLabel(parent);
    label->setObjectName(name);
    label->setTextFormat(format);
    label->setWordWrap(true);
    return label;
}

} // namespace exchange_filings_detail

using namespace exchange_filings_detail;

EquityExchangeFilings::EquityExchangeFilings(QWidget* parent) : QWidget(parent) {
    build_ui();
    retranslate();
    auto& research = services::equity::EquityResearchService::instance();
    connect(&research, &services::equity::EquityResearchService::info_loaded, this, &EquityExchangeFilings::on_info);
    connect(&research, &services::equity::EquityResearchService::load_failed, this,
            [this](const services::equity::LoadFailure& f) {
                if (by_name_ && topic_.isEmpty() && f.symbol == symbol_ && f.leg == QLatin1String("Info"))
                    on_no_info();
            });
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() {
        table_->verticalHeader()->setDefaultSectionSize(xf_row_height());
        fill_table();
        render();
    });
    xf_fmt::on_format_changed(this, [this]() {
        fill_table();
        render();
    });
}

bool EquityExchangeFilings::covers(const QString& symbol) {
    const auto parts = core::instrument::from_yahoo(symbol);
    return parts.cls == core::instrument::AssetClass::Equity && !parts.country.isEmpty() &&
           parts.country != QLatin1String("US") && parts.country != QLatin1String("IN");
}

void EquityExchangeFilings::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    auto* frame = new QFrame(this);
    frame->setObjectName(QStringLiteral("filingsPanel"));
    root->addWidget(frame);
    auto* vl = new QVBoxLayout(frame);
    vl->setContentsMargins(10, 8, 10, 10);
    vl->setSpacing(6);

    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    title_lbl_ = xf_label(QStringLiteral("filingsPanelTitle"), frame);
    head->addWidget(title_lbl_, 1);
    meta_lbl_ = xf_label(QStringLiteral("filingsMeta"), frame);
    meta_lbl_->setWordWrap(false);
    head->addWidget(meta_lbl_);
    vl->addLayout(head);

    status_lbl_ = xf_label(QStringLiteral("filingsStatus"), frame);
    vl->addWidget(status_lbl_);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(8);
    const auto button = [&]() {
        auto* b = new QPushButton(frame);
        b->setObjectName(QStringLiteral("filingsBtn"));
        b->setCursor(Qt::PointingHandCursor);
        actions->addWidget(b);
        return b;
    };
    site_btn_ = button();
    connect(site_btn_, &QPushButton::clicked, this, [this]() { emit link_requested(filings_.link); });
    retry_btn_ = button();
    connect(retry_btn_, &QPushButton::clicked, this, &EquityExchangeFilings::refresh);
    actions->addStretch();
    vl->addLayout(actions);
    links_lbl_ = xf_label(QStringLiteral("filingsStatus"), frame, Qt::RichText);
    connect(links_lbl_, &QLabel::linkActivated, this, &EquityExchangeFilings::link_requested);
    vl->addWidget(links_lbl_);

    body_ = new QWidget(frame);
    auto* bl = new QVBoxLayout(body_);
    bl->setContentsMargins(0, 0, 0, 0);
    bl->setSpacing(6);
    auto* row = new QHBoxLayout;
    type_combo_ = new QComboBox(body_);
    type_combo_->setObjectName(QStringLiteral("filingsFilter"));
    type_combo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    connect(type_combo_, &QComboBox::currentIndexChanged, this, &EquityExchangeFilings::fill_table);
    row->addWidget(type_combo_);
    row->addStretch();
    count_lbl_ = xf_label(QStringLiteral("filingsNote"), body_);
    count_lbl_->setWordWrap(false);
    row->addWidget(count_lbl_);
    bl->addLayout(row);

    table_ = new QTableWidget(0, kXfColumns, body_);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setAlternatingRowColors(true);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->verticalHeader()->hide();
    table_->verticalHeader()->setDefaultSectionSize(xf_row_height());
    table_->horizontalHeader()->setHighlightSections(false);
    table_->horizontalHeader()->setSectionResizeMode(kXfTitle, QHeaderView::Stretch);
    table_->sortByColumn(kXfDate, Qt::DescendingOrder);
    const auto open = [this](int r) {
        if (const QString url = url_at(r); !url.isEmpty())
            emit link_requested(url);
    };
    connect(table_, &QTableWidget::cellClicked, this, [open](int r, int c) {
        if (c == kXfOpen)
            open(r);
    });
    connect(table_, &QTableWidget::cellDoubleClicked, this, [open](int r, int c) {
        if (c != kXfOpen) // its first click has opened the document
            open(r);
    });
    auto* enter = new QAction(table_);
    enter->setShortcuts({QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Enter)});
    enter->setShortcutContext(Qt::WidgetShortcut);
    connect(enter, &QAction::triggered, this, [this, open]() { open(table_->currentRow()); });
    table_->addAction(enter);
    bl->addWidget(table_, 1);

    source_lbl_ = xf_label(QStringLiteral("filingsNote"), body_, Qt::RichText);
    connect(source_lbl_, &QLabel::linkActivated, this, &EquityExchangeFilings::link_requested);
    bl->addWidget(source_lbl_);
    notes_lbl_ = xf_label(QStringLiteral("filingsNote"), body_);
    bl->addWidget(notes_lbl_);
    vl->addWidget(body_, 1);
    vl->addStretch(0); // takes the spare height while the list is hidden
}

void EquityExchangeFilings::retranslate() {
    site_btn_->setText(tr("OPEN THE FILINGS PAGE ↗"));
    retry_btn_->setText(tr("RETRY"));
    table_->setHorizontalHeaderLabels({tr("DATE"), tr("TYPE"), tr("TITLE"), QString()});
    table_->setAccessibleName(tr("Company announcements"));
    table_->setToolTip(tr("Double-click to open the document in the web browser"));
    type_combo_->setAccessibleName(tr("Type of announcement"));
    fill_types();
    fill_table();
    render();
}

void EquityExchangeFilings::set_symbol(const QString& symbol) {
    if (symbol == symbol_)
        return;
    symbol_ = symbol;
    by_name_ = symbol.endsWith(QLatin1String(".L")) || symbol.endsWith(QLatin1String(".MC")) ||
               symbol.endsWith(QLatin1String(".MI"));
    topic_.clear();
    answered_ = false;
    error_.clear();
    filings_ = {};
    fill_types();
    fill_table();
    render();
    if (by_name_)
        services::equity::EquityResearchService::instance().load_info_only(symbol); // on_info() goes on
    else
        set_topic({});
}

void EquityExchangeFilings::set_topic(const QString& company) {
    QStringList args{symbol_, QStringLiteral("--limit"), QStringLiteral("60")};
    if (!company.isEmpty())
        args << QStringLiteral("--name=") + company;
    topic_ = services::EconomicsService::instance().remember_topic(
        QStringLiteral("exchange_filings"), QStringLiteral("exchange_filings.py"), QStringLiteral("latest"), args,
        QStringLiteral("filings_") + symbol_);
    if (isVisible())
        subscribe();
}

void EquityExchangeFilings::on_info(const services::equity::StockInfo& info) {
    if (!by_name_ || !topic_.isEmpty() || info.symbol != symbol_)
        return;
    if (info.company_name.isEmpty())
        on_no_info();
    else
        set_topic(info.company_name);
}

void EquityExchangeFilings::on_no_info() {
    services::EconomicsResult failed;
    failed.error = tr("The register is searched by the company's name, and the name could not be loaded.");
    take(failed);
}

void EquityExchangeFilings::subscribe() {
    auto& hub = datahub::DataHub::instance();
    hub.unsubscribe(this); // the symbol before this one
    if (topic_.isEmpty())
        return;
    hub.subscribe<services::EconomicsResult>(this, topic_, [this](const services::EconomicsResult& r) { take(r); });
    hub.subscribe_errors(this, topic_, [this](const QString& error) {
        services::EconomicsResult failed;
        failed.error = error;
        take(failed);
    });
}

void EquityExchangeFilings::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    subscribe();
}

void EquityExchangeFilings::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    datahub::DataHub::instance().unsubscribe(this);
}

void EquityExchangeFilings::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void EquityExchangeFilings::refresh() {
    if (symbol_.isEmpty())
        return;
    answered_ = false;
    render();
    if (topic_.isEmpty()) {
        services::equity::EquityResearchService::instance().load_info_only(symbol_, /*force=*/true);
        return;
    }
    datahub::DataHub::instance().request(topic_, /*force=*/true);
}

void EquityExchangeFilings::take(const services::EconomicsResult& answer) {
    answered_ = true;
    error_.clear();
    const auto fresh =
        answer.success ? services::equity::parse_exchange_filings(answer.data) : services::equity::ExchangeFilings{};
    if (fresh.ok || (answer.success && !filings_.ok))
        filings_ = fresh;
    else
        error_ = !fresh.message.isEmpty()  ? fresh.message
                 : !answer.error.isEmpty() ? answer.error
                                           : tr("The exchange's site did not answer.");
    fill_types();
    fill_table();
    render();
}

void EquityExchangeFilings::fill_types() {
    QHash<QString, int> held;
    for (const auto& f : filings_.rows)
        ++held[f.type];
    const QSignalBlocker block(type_combo_);
    const QString chosen = type_combo_->currentData().toString();
    type_combo_->clear();
    type_combo_->addItem(tr("All types"), QString());
    for (const QString& type : services::equity::exchange_filing_types())
        if (held.contains(type) || type == chosen)
            type_combo_->addItem(tr("%1 (%2)").arg(xf_type_name(type)).arg(held.value(type)), type);
    type_combo_->setCurrentIndex(std::max(0, type_combo_->findData(chosen)));
}

void EquityExchangeFilings::fill_table() {
    const QString type = type_combo_->currentData().toString();
    table_->setSortingEnabled(false);
    table_->setRowCount(0);
    for (const auto& f : filings_.rows) {
        if (!type.isEmpty() && f.type != type)
            continue;
        const int r = table_->rowCount();
        table_->insertRow(r);
        auto* date = new ui::NumericTableWidgetItem(
            xf_date(f), f.at.isValid() ? static_cast<double>(f.at.toSecsSinceEpoch()) : 0.0);
        date->setData(kXfUrlRole, f.url);
        table_->setItem(r, kXfDate, date);
        auto* kind = new QTableWidgetItem(xf_type_name(f.type));
        kind->setForeground(QColor(ui::colors::AMBER()));
        kind->setToolTip(xf_tip(f.form));
        table_->setItem(r, kXfType, kind);
        auto* title = new QTableWidgetItem(f.title);
        title->setToolTip(xf_tip(f.title));
        table_->setItem(r, kXfTitle, title);
        auto* open = new QTableWidgetItem(f.url.isEmpty() ? QString() : tr("OPEN ↗"));
        open->setForeground(QColor(ui::colors::AMBER()));
        table_->setItem(r, kXfOpen, open);
    }
    table_->setSortingEnabled(true);
    for (int c : {kXfDate, kXfType, kXfOpen})
        table_->resizeColumnToContents(c);
    count_lbl_->setText(tr("%1 shown").arg(table_->rowCount()));
}

void EquityExchangeFilings::render() {
    const bool list = filings_.ok && !filings_.rows.isEmpty();
    const bool failed = answered_ && !filings_.ok;
    title_lbl_->setText(filings_.company.isEmpty() ? symbol_ : tr("%1 (%2)").arg(filings_.company, symbol_));
    meta_lbl_->setText(filings_.fetched_at.isValid() ? tr("as of %1").arg(xf_fmt::date_time(filings_.fetched_at))
                                                     : QString());
    body_->setVisible(filings_.ok);
    table_->setVisible(list);

    const QString links = failed && filings_.link.isEmpty() ? equity_links::regulator_filings_html(symbol_) : QString();
    QString status;
    if (!answered_)
        status = filings_.ok ? tr("Asking the exchange again…") : tr("Loading from the exchange…");
    else if (failed && error_.isEmpty() && !links.isEmpty())
        status.clear(); // an exchange the script does not know: the links say it all
    else if (failed)
        status = !filings_.message.isEmpty() ? filings_.message
                 : !error_.isEmpty()         ? error_
                                             : tr("The filings of this company cannot be shown here.");
    else if (!error_.isEmpty())
        status = tr("Not refreshed: %1").arg(error_);
    else if (!list)
        status = tr("The exchange lists no announcements of this company for this period.");
    status_lbl_->setText(status);
    status_lbl_->setVisible(!status.isEmpty());
    status_lbl_->setProperty("tone", error_.isEmpty() ? QString() : QStringLiteral("error"));
    status_lbl_->style()->unpolish(status_lbl_);
    status_lbl_->style()->polish(status_lbl_);

    site_btn_->setVisible(failed && !filings_.link.isEmpty());
    site_btn_->setToolTip(filings_.link);
    retry_btn_->setVisible(answered_ && !error_.isEmpty());
    QPalette pal = links_lbl_->palette(); // link colour readable on the dark surface
    pal.setColor(QPalette::Link, QColor(ui::colors::AMBER()));
    links_lbl_->setPalette(pal);
    links_lbl_->setText(links);
    links_lbl_->setVisible(!links.isEmpty());

    const QString source = filings_.source.toHtmlEscaped();
    source_lbl_->setText(source.isEmpty() ? QString()
                                          : tr("Source: %1")
                                                .arg(filings_.source_url.isEmpty()
                                                         ? source
                                                         : QStringLiteral("<a href=\"%1\" style=\"color:%2;\">%3</a>")
                                                               .arg(filings_.source_url.toHtmlEscaped(),
                                                                    QString(ui::colors::AMBER()), source)));
    source_lbl_->setVisible(!source.isEmpty());
    notes_lbl_->setText(filings_.notes.join(QLatin1Char(' ')));
    notes_lbl_->setVisible(!filings_.notes.isEmpty());
}

QString EquityExchangeFilings::url_at(int row) const {
    const auto* it = table_->item(row, kXfDate);
    return it ? it->data(kXfUrlRole).toString() : QString();
}

} // namespace fincept::screens
