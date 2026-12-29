#include "ui/widgets/CountryPicker.h"

#include "core/market/MarketProfile.h"

#include <QAbstractItemView>
#include <QCompleter>
#include <QEvent>
#include <QLineEdit>
#include <QLocale>
#include <QSet>
#include <QSignalBlocker>
#include <QWheelEvent>

#include <algorithm>

namespace fincept::ui {

namespace {

struct CpkCountry {
    QString code;
    QString label;
};

/// Every country and region with its own ISO code, by English name: "Indonesia", "China · 中国".
const QVector<CpkCountry>& cpk_countries() {
    static const QVector<CpkCountry> kAll = [] {
        // Uninhabited or without an economy of their own.
        const QSet<QString> skip = {"AC", "AQ", "BV", "CP", "CQ", "DG", "EA", "GS",
                                    "HM", "IC", "IO", "PN", "SJ", "TA", "TF", "UM"};
        QVector<CpkCountry> out;
        for (int t = 1; t <= QLocale::LastTerritory; ++t) {
            const auto territory = static_cast<QLocale::Territory>(t);
            const QString code = QLocale::territoryToCode(territory);
            if (code.size() != 2 || !code.at(0).isLetter() || skip.contains(code))
                continue; // "001" world, "150" Europe, "419" Latin America
            const QString english = QLocale::territoryToString(territory);
            const QLocale local(QLocale::AnyLanguage, QLocale::AnyScript, territory);
            const QString native = local.territory() == territory ? local.nativeTerritoryName() : QString();
            const bool same = native.isEmpty() || native.compare(english, Qt::CaseInsensitive) == 0;
            out.append({code, same ? english : english + QStringLiteral(" · ") + native});
        }
        std::sort(out.begin(), out.end(), [](const CpkCountry& a, const CpkCountry& b) {
            return QString::localeAwareCompare(a.label, b.label) < 0;
        });
        return out;
    }();
    return kAll;
}

} // namespace

CountryPicker::CountryPicker(QWidget* parent) : QComboBox(parent) {
    setEditable(true);
    setInsertPolicy(QComboBox::NoInsert);
    setMaxVisibleItems(16);
    for (const CpkCountry& c : cpk_countries())
        addItem(c.label, c.code);
    completer()->setCompletionMode(QCompleter::PopupCompletion);
    completer()->setFilterMode(Qt::MatchContains);
    completer()->setCaseSensitivity(Qt::CaseInsensitive);

    retranslate();
    show_stored();

    connect(this, &QComboBox::activated, this, [this](int) { confirm(); });
    connect(&core::market::MarketProfileStore::instance(), &core::market::MarketProfileStore::profile_changed, this,
            [this](const QString&) { show_stored(); });
}

QString CountryPicker::country() const {
    return currentData().toString();
}

void CountryPicker::confirm() {
    if (!country().isEmpty())
        core::market::MarketProfileStore::instance().set_home_country(country());
}

void CountryPicker::show_stored() {
    const QSignalBlocker block(this);
    const QString code = core::market::MarketProfileStore::instance().home_country();
    setCurrentIndex(code.isEmpty() ? -1 : findData(code));
    lineEdit()->setText(currentIndex() < 0 ? QString() : itemText(currentIndex()));
    lineEdit()->setCursorPosition(0);
}

void CountryPicker::retranslate() {
    setAccessibleName(tr("Country or region"));
    lineEdit()->setPlaceholderText(tr("Choose your country or region"));
    setToolTip(tr("Sets your exchange, currency, news, market hours and default symbols"));
}

void CountryPicker::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QComboBox::changeEvent(event);
}

void CountryPicker::focusOutEvent(QFocusEvent* event) {
    QComboBox::focusOutEvent(event);
    // Half-typed text is not a choice. The completer's popup takes the focus while it is open.
    if (!completer()->popup()->isVisible())
        show_stored();
}

void CountryPicker::wheelEvent(QWheelEvent* event) {
    event->ignore(); // scrolling the page must not move the user to another country
}

} // namespace fincept::ui
