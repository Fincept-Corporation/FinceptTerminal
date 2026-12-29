#pragma once
// TEST STUB — shadows src/ui/widgets/HealthFix.h: counts the repairs asked for.

class QWidget;

namespace fincept::ui {

inline int repairs_asked = 0;

inline void repair_python_environment(QWidget*) {
    ++repairs_asked;
}

} // namespace fincept::ui
