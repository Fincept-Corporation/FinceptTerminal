#pragma once
// LayoutSaveAsDialog — single text field for layout name. Used by toolbar
// "Save Layout" (when no layout loaded), "Save Layout As…" and "New Layout". A name
// another layout has is only accepted after a question.

#include <QDialog>
#include <QEvent>

class QLineEdit;
class QLabel;

namespace fincept::ui {

class LayoutSaveAsDialog : public QDialog {
    Q_OBJECT
  public:
    enum class Purpose { SaveAs, NewLayout };

    explicit LayoutSaveAsDialog(QWidget* parent = nullptr, const QString& initial_name = {},
                                Purpose purpose = Purpose::SaveAs);

    /// Trimmed name. Valid only after exec() returns Accepted.
    QString name() const;

  protected:
    void changeEvent(QEvent* event) override;

  private:
    /// Re-apply tr() lookups to every widget whose text we keep a handle to.
    /// Called from changeEvent() on QEvent::LanguageChange.
    void retranslateUi();
    void on_accept();

    const Purpose purpose_;
    QLineEdit* name_edit_ = nullptr;
    QLabel* name_label_ = nullptr;
    QLabel* explain_label_ = nullptr;
};

} // namespace fincept::ui
