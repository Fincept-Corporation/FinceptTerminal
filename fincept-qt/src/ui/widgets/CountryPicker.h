#pragma once
// CountryPicker — the user's country, which sets the market region (MarketProfileStore):
// exchanges, currency, news, calendars and default symbols. Used by the first-run setup and
// Settings > General. Type to search: each country is listed in English and in its own language.
//
// Choosing a country stores it at once; the picker also follows changes made elsewhere
// (the dashboard's region selector).

#include <QComboBox>

namespace fincept::ui {

class CountryPicker : public QComboBox {
    Q_OBJECT
  public:
    explicit CountryPicker(QWidget* parent = nullptr);

    /// ISO 3166-1 alpha-2 of the shown country; empty when none is known.
    QString country() const;
    /// Store the shown country as the user's own choice (the first-run setup confirms the proposal).
    void confirm();

  protected:
    void changeEvent(QEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

  private:
    void show_stored();
    void retranslate();
};

} // namespace fincept::ui
