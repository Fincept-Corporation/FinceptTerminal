// src/screens/portfolio/TaxRulePickers.h
#pragma once
#include "screens/portfolio/PortfolioFormat.h"
#include "services/portfolio/PortfolioTaxRules.h"
#include "ui/formatting/FormatSettings.h"

#include <QComboBox>
#include <QDateEdit>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QWidget>

#include <functional>

namespace fincept::screens::pfmt {

/// The rule for long-term gains: the usual periods, any other one, or none.
/// No Q_OBJECT: set `changed`.
class HoldingRulePicker : public QWidget {
  public:
    explicit HoldingRulePicker(QWidget* parent = nullptr) : QWidget(parent) {
        auto* h = new QHBoxLayout(this);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(4);
        kind_ = new QComboBox(this);
        for (const int months : {12, 24, 36})
            kind_->addItem(tr_pf("%1 months").arg(months), QStringLiteral("%1m").arg(months));
        kind_->addItem(tr_pf("Other, in months"), QStringLiteral("m"));
        kind_->addItem(tr_pf("Other, in days"), QStringLiteral("d"));
        kind_->addItem(tr_pf("No such rule"), QStringLiteral("none"));
        kind_->setAccessibleName(tr_pf("Long-term after"));
        kind_->setToolTip(
            tr_pf("Gains on units held for more than this count as long-term. The rule depends on your "
                  "country and on the asset: more than 12 months in the United States, 12 or 24 months in "
                  "India, no such rule in the United Kingdom."));
        h->addWidget(kind_);
        count_ = new QSpinBox(this);
        count_->setAccessibleName(tr_pf("Holding period"));
        h->addWidget(count_);
        set_rule({});
        QObject::connect(kind_, &QComboBox::currentIndexChanged, this, [this](int) {
            show_count();
            notify();
        });
        QObject::connect(count_, &QSpinBox::valueChanged, this, [this](int) { notify(); });
    }

    portfolio::HoldingRule rule() const {
        using Unit = portfolio::HoldingRule::Unit;
        const QString k = kind_->currentData().toString();
        if (k == QLatin1String("none"))
            return {Unit::None, 0};
        if (k.size() > 1)
            return {Unit::Months, k.chopped(1).toInt()};
        return {k == QLatin1String("m") ? Unit::Months : Unit::Days, count_->value()};
    }
    void set_rule(const portfolio::HoldingRule& r) {
        const QSignalBlocker b1(kind_), b2(count_);
        const QString key = portfolio::holding_rule_text(r);
        int i = kind_->findData(key);
        if (i < 0)
            i = kind_->findData(key.right(1));
        kind_->setCurrentIndex(i);
        show_count();
        if (r.unit != portfolio::HoldingRule::Unit::None)
            count_->setValue(r.count);
    }
    std::function<void()> changed;

  private:
    void show_count() {
        const QString k = kind_->currentData().toString();
        const bool months = k == QLatin1String("m");
        count_->setRange(1, months ? 1200 : 36500);
        count_->setVisible(months || k == QLatin1String("d"));
    }
    void notify() {
        if (changed)
            changed();
    }
    QComboBox* kind_ = nullptr;
    QSpinBox* count_ = nullptr;
};

/// The first day of the tax year. No Q_OBJECT: set `changed`.
class TaxYearPicker : public QWidget {
  public:
    explicit TaxYearPicker(QWidget* parent = nullptr) : QWidget(parent) {
        auto* h = new QHBoxLayout(this);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(4);
        start_ = new QComboBox(this);
        const QLocale loc = ui::formatting::FormatSettings::instance().locale();
        for (const QDate& d : {QDate(kYear, 1, 1), QDate(kYear, 3, 1), QDate(kYear, 4, 1), QDate(kYear, 4, 6),
                               QDate(kYear, 7, 1), QDate(kYear, 10, 1)})
            start_->addItem(loc.toString(d, QStringLiteral("d MMMM")), d);
        start_->addItem(tr_pf("Other day"), QDate());
        start_->setAccessibleName(tr_pf("Tax year starts on"));
        start_->setToolTip(tr_pf("The first day of your tax year: 1 January in most countries, 6 April in the United "
                                 "Kingdom, 1 April in India, 1 July in Australia"));
        h->addWidget(start_);
        other_ = new QDateEdit(this);
        other_->setDisplayFormat(QStringLiteral("d MMM"));
        other_->setDateRange(QDate(kYear, 1, 1), QDate(kYear, 12, 31));
        other_->setAccessibleName(start_->accessibleName());
        h->addWidget(other_);
        set_start(1, 1);
        QObject::connect(start_, &QComboBox::currentIndexChanged, this, [this](int) {
            other_->setVisible(!start_->currentData().toDate().isValid());
            notify();
        });
        QObject::connect(other_, &QDateEdit::dateChanged, this, [this](const QDate&) { notify(); });
    }

    QDate start() const { ///< month and day count
        const QDate d = start_->currentData().toDate();
        return d.isValid() ? d : other_->date();
    }
    void set_start(int month, int day) {
        const QSignalBlocker b1(start_), b2(other_);
        const QDate d(kYear, month, day);
        const int i = start_->findData(d);
        start_->setCurrentIndex(i >= 0 ? i : start_->count() - 1);
        other_->setDate(d);
        other_->setVisible(i < 0);
    }
    std::function<void()> changed;

  private:
    static constexpr int kYear = 2001; // not a leap year: no tax year starts on 29 February
    void notify() {
        if (changed)
            changed();
    }
    QComboBox* start_ = nullptr;
    QDateEdit* other_ = nullptr;
};

} // namespace fincept::screens::pfmt
