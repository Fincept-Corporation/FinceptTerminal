#pragma once
// TEST STUB for tst_names_calendar_panel: the button without the report builder behind it.

#include "core/report/ReportBlocks.h"

#include <QWidget>

#include <functional>
#include <utility>

namespace fincept::ui {

class AddToReportButton : public QWidget {
  public:
    explicit AddToReportButton(const QString&, QWidget* parent = nullptr) : QWidget(parent) {}
    void set_payload_provider(std::function<fincept::report::ReportPayload()> p) { provider = std::move(p); }

    std::function<fincept::report::ReportPayload()> provider;
};

} // namespace fincept::ui
