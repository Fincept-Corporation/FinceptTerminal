// src/screens/equity_research/EquityFinancialsCompare.cpp
#include "screens/equity_research/EquityFinancialsCompare.h"

#include "core/i18n/CatalogTexts.h"
#include "screens/equity_research/EquityResearchUi.h"
#include "services/markets/FxRateService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>
#include <optional>

namespace fincept::screens {

namespace {

namespace fc_fmt = fincept::ui::formatting;

constexpr int kFcPeriods = 4;       ///< pairs of columns on show
constexpr int kFcYearGapDays = 186; ///< fiscal years end at most half a year apart
constexpr int kFcQuarterGapDays = 46;

} // namespace

FinComparePage::FinComparePage(QWidget* parent) : QWidget(parent) {
    build_ui();
    retranslate();
    connect(&services::FxRateService::instance(), &services::FxRateService::rates_changed, this, [this]() {
        if (other_ && convert_check_->isChecked())
            render();
    });
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, &FinComparePage::render);
}

void FinComparePage::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);
    auto* bar = new QHBoxLayout;
    bar->setSpacing(8);
    against_lbl_ = new QLabel(this);
    against_lbl_->setObjectName(QStringLiteral("finKey"));
    bar->addWidget(against_lbl_);
    company_ = new QComboBox(this);
    company_->setEditable(true);
    company_->setInsertPolicy(QComboBox::NoInsert);
    company_->setMinimumWidth(ui::metrics::width(200));
    connect(company_->lineEdit(), &QLineEdit::returnPressed, this, &FinComparePage::request);
    connect(company_, &QComboBox::activated, this, &FinComparePage::request);
    bar->addWidget(company_);
    go_btn_ = new QPushButton(this);
    go_btn_->setObjectName(QStringLiteral("finBtn"));
    go_btn_->setCursor(Qt::PointingHandCursor);
    connect(go_btn_, &QPushButton::clicked, this, &FinComparePage::request);
    bar->addWidget(go_btn_);
    what_seg_ = new er_ui::Segmented(this);
    for (const char* key : {"income", "balance", "cashflow", "ratios"})
        what_seg_->add(QLatin1String(key), QString());
    what_seg_->set_current(QStringLiteral("income"));
    connect(what_seg_, &er_ui::Segmented::changed, this, [this](const QString&) { render(); });
    bar->addWidget(what_seg_);
    convert_check_ = new QCheckBox(this);
    connect(convert_check_, &QCheckBox::toggled, this, &FinComparePage::render);
    bar->addWidget(convert_check_);
    bar->addStretch(1);
    root->addLayout(bar);

    panel_ = fin_panel(QString(), this, 0);
    table_ = new QTableWidget(panel_.frame);
    table_->setObjectName(QStringLiteral("finTable"));
    table_->setAlternatingRowColors(true);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setWordWrap(false);
    table_->setShowGrid(false);
    table_->setFrameShape(QFrame::NoFrame);
    table_->verticalHeader()->hide();
    table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->horizontalHeader()->setHighlightSections(false);
    ui::metrics::follow_row_height(table_, 22);
    panel_.body->addWidget(table_, 1);
    root->addWidget(panel_.frame, 1);
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("finCaption"));
    note_->setWordWrap(true);
    root->addWidget(note_);
}

void FinComparePage::retranslate() {
    against_lbl_->setText(tr("NEXT TO"));
    company_->setAccessibleName(tr("Company to compare with"));
    company_->lineEdit()->setPlaceholderText(tr("Ticker or company name"));
    go_btn_->setText(tr("COMPARE"));
    what_seg_->set_text(QStringLiteral("income"), tr("INCOME"), tr("Income statement"));
    what_seg_->set_text(QStringLiteral("balance"), tr("BALANCE"), tr("Balance sheet"));
    what_seg_->set_text(QStringLiteral("cashflow"), tr("CASH FLOW"), tr("Cash-flow statement"));
    what_seg_->set_text(QStringLiteral("ratios"), tr("RATIOS"), tr("Margins, returns, leverage, growth"));
    table_->setAccessibleName(tr("Two companies side by side"));
    render();
}

void FinComparePage::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void FinComparePage::request() {
    // The Return key reaches an editable combo box twice (its line edit hands it on): one request.
    if (asked_)
        return;
    asked_ = true;
    QTimer::singleShot(0, this, [this]() {
        asked_ = false;
        if (const QString text = company_->currentText().trimmed(); !text.isEmpty())
            emit company_requested(text);
    });
}

void FinComparePage::set_suggestions(const QStringList& symbols) {
    const QSignalBlocker block(company_);
    const QString typed = company_->currentText();
    company_->clear();
    company_->addItems(symbols);
    company_->setCurrentText(typed);
}

void FinComparePage::set_data(const FinBundlePtr& bundle, const FinViewState& vs) {
    if (!bundle_ || !bundle || bundle_->symbol != bundle->symbol)
        status_.clear();
    bundle_ = bundle;
    vs_ = vs;
    render();
}

void FinComparePage::set_other(const FinBundlePtr& other) {
    other_ = other;
    status_.clear();
    if (other_) {
        const QSignalBlocker block(company_);
        company_->setCurrentText(other_->symbol);
    }
    render();
}

void FinComparePage::show_status(const QString& text, bool warn) {
    status_ = text;
    status_warn_ = warn;
    render();
}

QString FinComparePage::note() const {
    return note_->text();
}

QString FinComparePage::currency_of(const FinBundlePtr& bundle) {
    return fin_reporting_currency(bundle->data, bundle->info);
}

fin_compare::Comparison FinComparePage::comparison() const {
    const QString what = what_seg_->current();
    const int gap = vs_.basis == kFinQuarterly ? kFcQuarterGapDays : kFcYearGapDays;
    if (what == QLatin1String("ratios"))
        return fin_compare::ratios(bundle_->an[vs_.basis], other_->an[vs_.basis], gap, kFcPeriods);
    const auto statement = what == QLatin1String("balance")    ? fin_model::Statement::Balance
                           : what == QLatin1String("cashflow") ? fin_model::Statement::CashFlow
                                                               : fin_model::Statement::Income;
    const auto view = vs_.units == kFinCommonSize ? fin_model::View::CommonSize
                      : vs_.units == kFinGrowth   ? fin_model::View::Growth
                                                  : fin_model::View::AsReported;
    const auto of = [&](const FinBundlePtr& b) {
        return fin_model::apply_view(b->stmt[vs_.basis][static_cast<int>(statement)], statement, view);
    };
    return fin_compare::statements(of(bundle_), of(other_), view, gap, kFcPeriods);
}

void FinComparePage::export_rows(QStringList& headers, QVector<QStringList>& rows) const {
    headers.clear();
    rows.clear();
    if (!ready())
        return;
    const auto c = comparison();
    headers << tr("Line item") << tr("Unit");
    for (const auto& p : c.periods)
        for (const bool second : {false, true}) {
            const FinBundlePtr& of = second ? other_ : bundle_;
            headers << QStringLiteral("%1 %2 (%3) %4")
                           .arg(of->symbol, second ? p.second_label : p.first_label,
                                (second ? p.second_end : p.first_end).toString(Qt::ISODate), currency_of(of));
        }
    for (const auto& l : c.lines) {
        if (l.heading)
            continue;
        const bool money = l.unit == fin_an::Unit::Money || l.unit == fin_an::Unit::PerShare;
        QStringList row{l.templated ? QCoreApplication::translate("EquityFinancials", l.label.toUtf8().constData())
                                    : i18n::catalog_text(l.label),
                        money                              ? tr("currency of the column")
                        : l.unit == fin_an::Unit::Percent  ? tr("fraction")
                        : l.unit == fin_an::Unit::Shares   ? tr("shares")
                        : l.unit == fin_an::Unit::Days     ? tr("days")
                        : l.unit == fin_an::Unit::Multiple ? tr("times")
                                                           : tr("score")};
        for (int p = 0; p < c.periods.size(); ++p)
            row << er_ui::csv_number(l.first.value(p, fin_model::kNaN))
                << er_ui::csv_number(l.second.value(p, fin_model::kNaN));
        rows << row;
    }
}

QString FinComparePage::note_text(bool converted, double rate) const {
    const QString a = currency_of(bundle_), b = currency_of(other_);
    const QLocale locale;
    const int month_a = bundle_->an[vs_.basis].fy_end_month, month_b = other_->an[vs_.basis].fy_end_month;
    QStringList notes;
    if (a != b)
        notes << (converted
                      ? tr("%1 reports in %2 and %3 in %4: its amounts are converted at today's rate, 1 %4 = %5 %2, "
                           "in every period, so that growth is the company's and not the currency's.")
                            .arg(bundle_->symbol, a, other_->symbol, b, fc_fmt::number(rate, rate < 0.1 ? 5 : 4))
                      : tr("%1 reports in %2 and %3 in %4: each in its own currency.")
                            .arg(bundle_->symbol, a, other_->symbol, b));
    if (month_a != month_b)
        notes << tr("Their fiscal years end in %1 and %2: the periods that end nearest to each other stand together.")
                     .arg(locale.standaloneMonthName(month_a), locale.standaloneMonthName(month_b));
    if (vs_.basis == kFinQuarterly && !other_->has_quarters)
        notes << tr("%1 has no quarterly statements: it reports half-yearly, or the source has none.")
                     .arg(other_->symbol);
    if (bundle_->an[vs_.basis].tmpl != other_->an[vs_.basis].tmpl)
        notes << tr(
            "They are different kinds of company (bank, insurer, other), whose statements share only some lines.");
    if (bundle_->stale || other_->stale)
        notes << tr("Part of this is a saved copy that is being refreshed.");
    QStringList sources{fin_source(bundle_->data), fin_source(other_->data)};
    sources.removeDuplicates();
    notes << sources.join(QStringLiteral(", ")) + QLatin1Char('.');
    return notes.join(QLatin1Char(' '));
}

void FinComparePage::render() {
    panel_.header->set_title(ready() ? tr("%1 AND %2").arg(bundle_->symbol, other_->symbol)
                                     : tr("TWO COMPANIES SIDE BY SIDE"));
    what_seg_->setVisible(ready());
    const QString tone = status_warn_ && !status_.isEmpty() ? QStringLiteral("warn") : QString();
    if (note_->property("tone").toString() != tone) {
        note_->setProperty("tone", tone);
        note_->style()->unpolish(note_);
        note_->style()->polish(note_);
    }
    if (!ready()) {
        convert_check_->hide();
        table_->clear();
        table_->setRowCount(0);
        table_->setColumnCount(0);
        note_->setText(!status_.isEmpty() ? status_
                       : bundle_ ? tr("Type a ticker or a name, or pick a peer, to see its statements next to %1's.")
                                       .arg(bundle_->symbol)
                                 : QString());
        return;
    }

    auto c = comparison();
    const QString a = currency_of(bundle_), b = currency_of(other_);
    const bool amounts = vs_.units == kFinReported || what_seg_->current() == QLatin1String("ratios");
    convert_check_->setVisible(amounts && a != b && !a.isEmpty() && !b.isEmpty());
    convert_check_->setText(tr("%1 in %2").arg(other_->symbol, a));
    convert_check_->setToolTip(tr("Convert its amounts at today's exchange rate"));
    bool converted = false;
    double rate = 1.0;
    QString missing_rate;
    if (convert_check_->isVisibleTo(this) && convert_check_->isChecked()) {
        auto& fx = services::FxRateService::instance();
        fx.ensure({{b, a}});
        if (const auto r = fx.rate(b, a)) {
            converted = true;
            rate = *r;
            fin_compare::convert_second(c, rate);
        } else {
            missing_rate = tr("The %1 to %2 rate is loading.").arg(b, a);
        }
    }

    table_->setUpdatesEnabled(false);
    table_->clear();
    table_->setColumnCount(1 + 2 * static_cast<int>(c.periods.size()));
    table_->setRowCount(static_cast<int>(c.lines.size()));
    QStringList headers{tr("LINE ITEM")};
    for (const auto& p : c.periods) {
        const auto head = [&](const QString& symbol, const QString& label, const QDate& end) {
            return end.isValid() ? QStringLiteral("%1\n%2 · %3").arg(symbol, label, fc_fmt::calendar_date(end))
                                 : QStringLiteral("%1\n%2").arg(symbol, fc_fmt::placeholder());
        };
        headers << head(bundle_->symbol, p.first_label, p.first_end)
                << head(other_->symbol, p.second_label, p.second_end);
    }
    table_->setHorizontalHeaderLabels(headers);
    const QColor accent(ui::colors::AMBER()), dim(ui::colors::TEXT_TERTIARY());
    const QColor band = ui::colors::tint_color(accent, 0.05);
    for (int r = 0; r < c.lines.size(); ++r) {
        const auto& l = c.lines.at(r);
        QFont font = table_->font();
        font.setBold(l.heading || l.total);
        auto* name = new QTableWidgetItem(
            QString(3LL * l.level, QLatin1Char(' ')) +
            (l.templated ? QCoreApplication::translate("EquityFinancials", l.label.toUtf8().constData())
                         : i18n::catalog_text(l.label)));
        name->setFont(font);
        name->setToolTip(l.note);
        if (l.heading)
            name->setForeground(accent);
        table_->setItem(r, 0, name);
        for (int p = 0; p < c.periods.size() && !l.heading; ++p)
            for (const bool second : {false, true}) {
                const double v = second ? l.second.value(p, fin_model::kNaN) : l.first.value(p, fin_model::kNaN);
                const bool known = std::isfinite(v);
                auto* cell = new QTableWidgetItem(known ? fin_value(v, l.unit, second && !converted ? b : a)
                                                        : fc_fmt::placeholder());
                cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                cell->setFont(font);
                if (!known)
                    cell->setForeground(dim);
                cell->setToolTip((second ? l.second_notes : l.first_notes).value(p));
                if (p % 2 == 1) // the pairs apart from each other
                    cell->setBackground(band);
                table_->setItem(r, 1 + 2 * p + (second ? 1 : 0), cell);
            }
    }
    table_->resizeColumnsToContents();
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
    table_->setUpdatesEnabled(true);
    QStringList below;
    if (!status_.isEmpty())
        below << status_;
    if (!missing_rate.isEmpty())
        below << missing_rate;
    if (c.lines.isEmpty())
        below << tr("Neither company has these figures on file for this basis.");
    below << note_text(converted, rate);
    note_->setText(below.join(QLatin1Char(' ')));
}

} // namespace fincept::screens
