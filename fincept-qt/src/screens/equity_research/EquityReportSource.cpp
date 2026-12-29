// src/screens/equity_research/EquityReportSource.cpp
#include "screens/equity_research/EquityReportSource.h"

#include "screens/equity_research/EquityResearchUi.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/StatTile.h"

#include <QLabel>
#include <QTableView>
#include <QWidget>

namespace fincept::screens::er_ui {

namespace {

/// The title standing over `w`, inside `tab`.
QString er_panel_title(const QWidget* w, const QWidget* tab) {
    for (const QWidget* p = w->parentWidget(); p && p != tab; p = p->parentWidget())
        for (const auto* l : p->findChildren<QLabel*>())
            if (l->objectName().endsWith(QLatin1String("Title")) && l->isVisibleTo(tab))
                return l->text();
    return w->accessibleName();
}

} // namespace

report::ReportPayload shown_payload(const QWidget* tab) {
    report::ReportPayload out;
    for (const auto* strip : tab->findChildren<ui::KpiStrip*>()) {
        if (!strip->isVisibleTo(tab))
            continue;
        for (int i = 0; i < strip->count(); ++i) {
            const auto* tile = strip->tile(i);
            if (!tile || tile->value_text().isEmpty())
                continue;
            const auto tone = tile->tone();
            out.kpis << report::PayloadKpi{tile->label(),
                                           tile->value_text(),
                                           {},
                                           tone == ui::StatTile::Tone::Positive   ? QStringLiteral("positive")
                                           : tone == ui::StatTile::Tone::Negative ? QStringLiteral("negative")
                                                                                  : QString()};
        }
    }
    for (const auto* view : tab->findChildren<QTableView*>()) {
        if (!view->isVisibleTo(tab))
            continue;
        const auto table = report_table(view, er_panel_title(view, tab));
        if (!table.rows.isEmpty() && !table.columns.isEmpty())
            out.tables << table;
    }
    return out;
}

} // namespace fincept::screens::er_ui
