#pragma once
// TEST STUB for tst_names_calendar_panel: remembers what the page says.

#include <QPushButton>
#include <QString>
#include <QWidget>

namespace fincept::ui {

class EmptyState : public QWidget {
    Q_OBJECT
  public:
    struct Spec {
        QString glyph, title, message, primary;
    };
    explicit EmptyState(QWidget* parent = nullptr) : QWidget(parent) {}
    static Spec no_data_spec(const QString& title, const QString& message, const QString& action = {}) {
        return {{}, title, message, action};
    }
    static Spec error_spec(const QString& message) { return {{}, QStringLiteral("error"), message, {}}; }
    void apply(const Spec& s) { spec = s; }

    Spec spec;

  signals:
    void primary_clicked();
};

} // namespace fincept::ui
