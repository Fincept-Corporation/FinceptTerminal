#include "screens/economics/panels/CountryPanel.h"

#include "core/i18n/MessageTexts.h"
#include "core/market/Countries.h"
#include "services/economics/CountryMacro.h"
#include "services/economics/CountryMacroTopics.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>

namespace fincept::screens {

namespace cm = services::country_macro;

namespace {
constexpr const char* kCountryPanelId = "country";
constexpr const char* kCountryPanelOverview = "overview";
constexpr const char* kCountryPanelCurve = "curve";
// Those country_macro.py knows.
constexpr const char* kCountryPanelCountries = "CN US ID IN GB HK CA BR DE TR FR KR VN TW IT AU ES SG RU MY JP";

QString country_panel_name(const QString& iso2) { // the market regions have the translations
    return QCoreApplication::translate("MarketProfile", core::market::english_country_name(iso2).toUtf8().constData());
}
} // namespace

CountryPanel::CountryPanel(QWidget* parent)
    : EconPanelBase(QLatin1String(kCountryPanelId), QStringLiteral("#0F766E"), parent) {
    build_base_ui(this);
    connect(&services::EconomicsService::instance(), &services::EconomicsService::result_ready, this,
            &CountryPanel::on_result);
}

void CountryPanel::build_controls(QHBoxLayout* thl) {
    country_lbl_ = new QLabel(tr("COUNTRY"));
    country_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));
    country_combo_ = new QComboBox;
    country_combo_->setAccessibleName(tr("Country"));
    QVector<QPair<QString, QString>> countries;
    for (const QString& code : QString::fromLatin1(kCountryPanelCountries).split(QLatin1Char(' ')))
        countries.append({country_panel_name(code), code});
    std::sort(countries.begin(), countries.end(),
              [](const auto& a, const auto& b) { return QString::localeAwareCompare(a.first, b.first) < 0; });
    for (const auto& [name, code] : std::as_const(countries))
        country_combo_->addItem(name, code);
    country_combo_->setCurrentIndex(std::max(0, country_combo_->findData(core::market::data_country())));

    view_lbl_ = new QLabel(tr("SHOW"));
    view_lbl_->setObjectName(QStringLiteral("econCtrlLabel"));
    view_combo_ = new QComboBox;
    view_combo_->setAccessibleName(tr("What to show"));
    fill_views();

    thl->addWidget(country_lbl_);
    thl->addWidget(country_combo_);
    thl->addWidget(view_lbl_);
    thl->addWidget(view_combo_);
}

void CountryPanel::fill_views() {
    const QSignalBlocker quiet(view_combo_);
    const int at = std::max(0, view_combo_->currentIndex());
    view_combo_->clear();
    view_combo_->addItem(tr("Overview"), QLatin1String(kCountryPanelOverview));
    for (const QString& id : cm::indicator_ids())
        view_combo_->addItem(cm::indicator_title(id), id);
    view_combo_->addItem(tr("Yield curve"), QLatin1String(kCountryPanelCurve));
    view_combo_->setCurrentIndex(at);
}

void CountryPanel::on_fetch() {
    const QString country = country_combo_->currentData().toString();
    const QString view = view_combo_->currentData().toString();
    const QString command =
        view == QLatin1String(kCountryPanelCurve) ? QStringLiteral("curve") : QStringLiteral("snapshot");
    show_loading(tr("Asking the official sources of %1…").arg(country_combo_->currentText()));
    execute_query(QLatin1String(kCountryPanelId), QLatin1String(cm::kCountryMacroScript), command, {country},
                  QStringLiteral("panel|%1|%2").arg(country, view));
}

void CountryPanel::on_result(const QString& request_id, const services::EconomicsResult& result) {
    const QStringList id = request_id.split(QLatin1Char('|'));
    if (result.source_id != QLatin1String(kCountryPanelId) || id.size() != 3 || id.first() != QLatin1String("panel"))
        return;
    if (!result.success) {
        show_error(result.error);
        return;
    }
    if (!result.data.value(QLatin1String("ok")).toBool()) {
        show_empty(result.data.value(QLatin1String("message")).toString());
        return;
    }
    if (id.at(2) == QLatin1String(kCountryPanelCurve))
        show_curve(result.data);
    else if (id.at(2) == QLatin1String(kCountryPanelOverview))
        show_overview(result.data);
    else
        show_indicator(result.data, id.at(2));
}

void CountryPanel::show_overview(const QJsonObject& data) {
    const cm::Snapshot s = cm::read_snapshot(data);
    const QString kWhat = tr("Indicator"), kValue = tr("Value"), kUnit = tr("Unit"), kPeriod = tr("Period"),
                  kBefore = tr("Before"), kSource = tr("Source");
    QJsonArray rows;
    for (const QString& id : cm::indicator_ids()) {
        QJsonObject row{{kWhat, cm::indicator_title(id)}};
        if (const cm::Indicator* i = s.find(id)) {
            const bool money = std::abs(i->value) >= 1e9; // reserves: 146.76 USD bn, not twelve digits
            const auto shown = [money](double v) { return std::round((money ? v / 1e9 : v) * 100.0) / 100.0; };
            row.insert(kValue, shown(i->value));
            row.insert(kUnit, money ? tr("%1 bn").arg(i->unit) : i->unit);
            row.insert(kPeriod, i->date.toString(Qt::ISODate));
            if (i->previous)
                row.insert(kBefore, shown(*i->previous));
            row.insert(kSource,
                       i->note.isEmpty() ? i->source : i->source + QStringLiteral(" · ") + i18n::message_text(i->note));
        } else if (s.missing.contains(id)) {
            row.insert(kSource, tr("Not available: %1").arg(i18n::message_text(s.missing.value(id))));
        } else {
            continue;
        }
        rows.append(row);
    }
    if (s.indicators.isEmpty()) {
        show_empty(tr("No official source answered for this country."));
        return;
    }
    set_stats_visible(false);
    display(rows, country_panel_name(s.country), {kWhat, kValue, kUnit, kPeriod, kBefore, kSource},
            /*keep_row_order=*/true);
}

void CountryPanel::show_indicator(const QJsonObject& data, const QString& id) {
    const cm::Snapshot s = cm::read_snapshot(data);
    const cm::Indicator* i = s.find(id);
    if (!i) {
        const QString why = s.missing.value(id);
        show_empty(why.isEmpty() ? tr("No official source answered for this country.") : why);
        return;
    }
    QJsonArray rows;
    for (const auto& [day, value] : i->history)
        rows.append(QJsonObject{{QStringLiteral("date"), day.toString(Qt::ISODate)}, {QStringLiteral("value"), value}});
    if (rows.isEmpty())
        rows.append(
            QJsonObject{{QStringLiteral("date"), i->date.toString(Qt::ISODate)}, {QStringLiteral("value"), i->value}});
    SeriesMeta meta;
    meta.units = i->unit;
    meta.percent = i->unit.contains(QLatin1Char('%')) ? 1 : 0;
    meta.source = i->source;
    meta.note = i18n::message_text(i->note);
    meta.value_label = i->name;
    set_series_meta(meta);
    set_stats_visible(true);
    display(rows, QStringLiteral("%1: %2").arg(country_panel_name(s.country), cm::indicator_title(id)));
}

void CountryPanel::show_curve(const QJsonObject& data) {
    const cm::Curve c = cm::read_curve(data);
    if (c.now.isEmpty()) {
        show_empty(c.problem);
        return;
    }
    const QString kYears = tr("Years"), kNow = c.date.toString(Qt::ISODate), kMonth = tr("A month ago"),
                  kYear = tr("A year ago");
    const auto at = [](const QVector<QPointF>& curve, double years) {
        for (const QPointF& p : curve) {
            if (qFuzzyCompare(p.x() + 1, years + 1))
                return QJsonValue(p.y());
        }
        return QJsonValue();
    };
    QJsonArray rows;
    for (const QPointF& p : c.now)
        rows.append(QJsonObject{
            {kYears, p.x()}, {kNow, p.y()}, {kMonth, at(c.month_ago, p.x())}, {kYear, at(c.year_ago, p.x())}});
    SeriesMeta meta;
    meta.units = QStringLiteral("%");
    meta.source = c.source;
    meta.note = i18n::message_text(c.note);
    set_series_meta(meta);
    set_stats_visible(false);
    display(rows, tr("Government yield curve"), {kYears, kNow, kMonth, kYear}, /*keep_row_order=*/true);
}

void CountryPanel::retranslateUi() {
    if (country_lbl_) {
        country_lbl_->setText(tr("COUNTRY"));
        view_lbl_->setText(tr("SHOW"));
        const QSignalBlocker quiet(country_combo_);
        for (int i = 0; i < country_combo_->count(); ++i)
            country_combo_->setItemText(i, country_panel_name(country_combo_->itemData(i).toString()));
        fill_views();
    }
    EconPanelBase::retranslateUi();
}

} // namespace fincept::screens
