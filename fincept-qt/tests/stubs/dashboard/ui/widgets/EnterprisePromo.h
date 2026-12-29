#pragma once
// TEST STUB — shadows src/ui/widgets/EnterprisePromo.h for tst_dashboard_screen: the strip is dismissed.

#include <QString>

namespace fincept::ui::enterprise {

inline bool placement_dismissed(const QString&) {
    return true;
}
inline void dismiss_placement(const QString&) {}
inline QString site_url() {
    return {};
}
inline QString url_with_ref(const QString& base, const QString&) {
    return base;
}
inline QString pitch_line() {
    return {};
}
inline void open_url(const QString&) {}

} // namespace fincept::ui::enterprise
