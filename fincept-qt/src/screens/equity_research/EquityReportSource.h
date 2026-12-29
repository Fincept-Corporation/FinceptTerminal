// src/screens/equity_research/EquityReportSource.h
//
// "Add to report" on the Equity Research screen: what the sub-tab on show gives to a report.
#pragma once

#include "core/report/ReportBlocks.h"

class QWidget;

namespace fincept::screens::er_ui {

/// The tiles and tables on show in `tab`, each table under the title of its panel.
report::ReportPayload shown_payload(const QWidget* tab);

/// A sub-tab that knows better than shown_payload() what a report wants from it.
class ReportSource {
  public:
    virtual ~ReportSource() = default;
    /// Its title is what is shown ("Valuation"); the screen puts the company before it.
    virtual report::ReportPayload report_payload() const = 0;
};

} // namespace fincept::screens::er_ui
