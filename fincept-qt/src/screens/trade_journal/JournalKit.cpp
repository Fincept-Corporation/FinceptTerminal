// src/screens/trade_journal/JournalKit.cpp
#include "screens/trade_journal/JournalKit.h"

#include "ui/charts/ChartExport.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"
#include "ui/widgets/PanelHeader.h"

#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QFontMetrics>
#include <QFrame>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QShortcut>
#include <QStyle>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::screens::journal_kit {

namespace fmt = fincept::ui::formatting;
using services::journal::ExecutionBy;
using services::journal::GroupBy;
using services::journal::JournalText;
using services::journal::Trade;
using services::journal::TradeState;

QString stylesheet() {
    namespace c = fincept::ui::colors;
    using fincept::ui::fonts::px;
    const QString data = QString(ui::fonts::DATA_FAMILY);
    QString css;
    css += QStringLiteral("#tjRoot{background:%1;color:%2;}").arg(c::BG_BASE(), c::TEXT_PRIMARY());
    css += QStringLiteral("QFrame#tjPanel{background:%1;border:1px solid %2;}").arg(c::BG_SURFACE(), c::BORDER_DIM());
    css += QStringLiteral("QLabel{background:transparent;color:%1;font-size:%2px;}").arg(c::TEXT_PRIMARY(), px(-1));
    css += QStringLiteral("QLabel#tjNote{color:%1;font-size:%2px;}").arg(c::TEXT_SECONDARY(), px(-2));
    css += QStringLiteral("QLabel#tjKey{color:%1;font-size:%2px;font-weight:700;}").arg(c::TEXT_TERTIARY(), px(-3));
    css +=
        QStringLiteral("QLabel#tjValue{color:%1;font-family:%2;font-size:%3px;}").arg(c::TEXT_PRIMARY(), data, px(-1));
    css += QStringLiteral("QLabel#tjHero{color:%1;font-family:%2;font-size:%3px;font-weight:700;}")
               .arg(c::TEXT_PRIMARY(), data, px(4));
    const std::pair<const char*, QString> tones[] = {
        {"pos", c::POSITIVE()}, {"neg", c::NEGATIVE()}, {"warn", c::WARNING()}, {"dim", c::TEXT_TERTIARY()}};
    for (const auto& [name, color] : tones)
        css += QStringLiteral(
                   "QLabel#tjNote[tone=\"%1\"],QLabel#tjValue[tone=\"%1\"],QLabel#tjHero[tone=\"%1\"]{color:%2;}")
                   .arg(QLatin1String(name), color);
    css += QStringLiteral("QPushButton#tjButton{background:%1;color:%2;border:1px solid %3;"
                          "padding:3px 10px;font-size:%4px;font-weight:700;}")
               .arg(c::BG_RAISED(), c::TEXT_PRIMARY(), c::BORDER_MED(), px(-3));
    css += QStringLiteral("QPushButton#tjButton:hover{border-color:%1;}").arg(c::BORDER_BRIGHT());
    css += QStringLiteral("QPushButton#tjButton:focus{border-color:%1;}").arg(c::AMBER());
    css +=
        QStringLiteral("QPushButton#tjButton:disabled{color:%1;border-color:%2;}").arg(c::TEXT_DIM(), c::BORDER_DIM());
    css += QStringLiteral("QPushButton#tjPrimary{background:%1;color:%2;border:1px solid %1;padding:3px 12px;"
                          "font-size:%3px;font-weight:700;}")
               .arg(c::AMBER(), c::TEXT_ON_ACCENT(), px(-3));
    css += QStringLiteral("QPushButton#tjPrimary:focus{border-color:%1;}").arg(c::TEXT_PRIMARY());
    css += QStringLiteral("QPushButton#tjPrimary:disabled{background:%1;color:%2;border-color:%3;}")
               .arg(c::BG_RAISED(), c::TEXT_DIM(), c::BORDER_DIM());
    css += QStringLiteral("QLineEdit#tjField,QComboBox#tjField,QAbstractSpinBox#tjField,QPlainTextEdit#tjField{"
                          "background:%1;color:%2;border:1px solid %3;padding:2px 4px;font-size:%4px;}")
               .arg(c::BG_BASE(), c::TEXT_PRIMARY(), c::BORDER_MED(), px(-2));
    css += QStringLiteral("QLineEdit#tjField:focus,QComboBox#tjField:focus,QAbstractSpinBox#tjField:focus,"
                          "QPlainTextEdit#tjField:focus{border-color:%1;}")
               .arg(c::AMBER());
    css += QStringLiteral("QLineEdit#tjField[wrong=\"true\"]{border-color:%1;}").arg(c::DANGER());
    css +=
        QStringLiteral("QCheckBox{background:transparent;color:%1;font-size:%2px;}").arg(c::TEXT_SECONDARY(), px(-2));
    css += QStringLiteral("QTableView#tjTable{background:%1;alternate-background-color:%2;color:%3;border:none;"
                          "selection-background-color:%4;selection-color:%3;font-size:%5px;}")
               .arg(c::BG_BASE(), c::ROW_ALT(), c::TEXT_PRIMARY(), c::ACCENT_BG(), px(-2));
    css += QStringLiteral("QTableView#tjTable QHeaderView::section{background:%1;color:%2;border:none;"
                          "border-bottom:1px solid %3;padding:2px 6px;font-size:%4px;font-weight:700;}")
               .arg(c::BG_SURFACE(), c::TEXT_TERTIARY(), c::BORDER_DIM(), px(-4));
    css += QStringLiteral("QTabBar#tjTabs{background:%1;border-bottom:1px solid %2;}")
               .arg(c::BG_SURFACE(), c::BORDER_DIM());
    css += QStringLiteral("QTabBar#tjTabs::tab{background:%1;color:%2;padding:5px 14px;border:none;"
                          "border-bottom:2px solid transparent;font-size:%3px;font-weight:700;}")
               .arg(c::BG_SURFACE(), c::TEXT_SECONDARY(), px(-3));
    css += QStringLiteral("QTabBar#tjTabs::tab:hover{color:%1;}").arg(c::TEXT_PRIMARY());
    css += QStringLiteral("QTabBar#tjTabs::tab:selected{color:%1;border-bottom-color:%1;}").arg(c::AMBER());
    css += QStringLiteral("QSplitter#tjSplitter::handle{background:%1;}").arg(c::BORDER_DIM());
    return css;
}

// ── Widgets ──────────────────────────────────────────────────────────────────

void set_tone(QWidget* widget, Tone tone) {
    static constexpr const char* kNames[] = {"", "pos", "neg", "warn", "dim"};
    const QString name = QString::fromLatin1(kNames[static_cast<int>(tone)]);
    if (widget->property("tone").toString() == name)
        return;
    widget->setProperty("tone", name);
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
}

Tone tone_of(double result) {
    return result > 0 ? Tone::Pos : result < 0 ? Tone::Neg : Tone::None;
}

QVariant tone_color(Tone tone) {
    switch (tone) {
        case Tone::Pos:
            return QColor(ui::colors::POSITIVE());
        case Tone::Neg:
            return QColor(ui::colors::NEGATIVE());
        case Tone::Warn:
            return QColor(ui::colors::WARNING());
        case Tone::Dim:
            return QColor(ui::colors::TEXT_TERTIARY());
        case Tone::None:
            break;
    }
    return {};
}

Panel make_panel(QWidget* parent) {
    Panel p;
    p.frame = new QFrame(parent);
    p.frame->setObjectName(QStringLiteral("tjPanel"));
    auto* outer = new QVBoxLayout(p.frame);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    p.header = new ui::PanelHeader({}, p.frame);
    outer->addWidget(p.header);
    p.body = new QVBoxLayout;
    p.body->setContentsMargins(0, 0, 0, 0);
    p.body->setSpacing(6);
    outer->addLayout(p.body, 1);
    return p;
}

QLabel* make_label(const char* name, QWidget* parent, const QString& text) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QString::fromLatin1(name));
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(qstrcmp(name, "tjKey") != 0);
    return label;
}

QPushButton* make_button(const QString& text, const QString& tooltip, QWidget* parent, bool primary) {
    auto* button = new QPushButton(text, parent);
    button->setObjectName(primary ? QStringLiteral("tjPrimary") : QStringLiteral("tjButton"));
    button->setToolTip(tooltip);
    button->setCursor(Qt::PointingHandCursor);
    button->setAutoDefault(false);
    return button;
}

QTableView* make_table(QWidget* parent, QAbstractItemModel* rows, const QString& export_name,
                       const QVector<int>& chars) {
    auto* view = new QTableView(parent);
    // Before it has a model: with the first columns its header looks up its style, by this name.
    view->setObjectName(QStringLiteral("tjTable"));
    view->setModel(rows);
    view->verticalHeader()->hide();
    view->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    view->setAlternatingRowColors(true);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->setShowGrid(false);
    view->setWordWrap(false);
    view->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    view->horizontalHeader()->setStretchLastSection(true);
    view->horizontalHeader()->setHighlightSections(false);
    view->setSortingEnabled(true);
    if (!export_name.isEmpty())
        ui::ChartExport::install_table_context_menu(view, export_name);

    const auto fit = [view, chars]() {
        const QFontMetrics metrics(view->font());
        view->verticalHeader()->setDefaultSectionSize(std::max(18, metrics.height() + 6));
        for (int i = 0; i < chars.size(); ++i)
            view->setColumnWidth(i, chars[i] * metrics.averageCharWidth() + 16);
    };
    fit();
    QObject::connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, view, fit);

    auto* copy = new QShortcut(QKeySequence::Copy, view);
    copy->setContext(Qt::WidgetShortcut);
    QObject::connect(copy, &QShortcut::activated, view, [view]() {
        QStringList cells;
        for (const QModelIndex& index : view->selectionModel()->selectedIndexes())
            cells << index.data(Qt::DisplayRole).toString();
        if (!cells.isEmpty())
            QApplication::clipboard()->setText(cells.join(QLatin1Char('\t')));
    });
    return view;
}

JournalDialog::JournalDialog(const QString& title, QWidget* parent) : QDialog(parent) {
    setObjectName(QStringLiteral("tjRoot"));
    setStyleSheet(stylesheet());
    setWindowTitle(title);
}

// ── Words ────────────────────────────────────────────────────────────────────

QString dash() {
    return fmt::placeholder();
}

QString result_text(double amount, const QString& currency) {
    return fmt::signed_money(amount, currency);
}

QString moment_text(qint64 time_ms, int utc_offset_s, bool time_known) {
    if (time_ms <= 0)
        return dash();
    if (!time_known)
        return fmt::calendar_date(services::journal::journal_day(time_ms, utc_offset_s));
    const QTimeZone zone = QTimeZone::fromSecondsAheadOfUtc(utc_offset_s);
    return fmt::date_time(QDateTime::fromMSecsSinceEpoch(time_ms, zone), fmt::DateStyle::Medium, false, zone);
}

QString held_text(double ms) {
    if (!std::isfinite(ms))
        return dash();
    const qint64 minutes = qRound64(ms / 60'000.0);
    if (minutes < 1)
        return JournalText::tr("< 1 min");
    if (minutes < 60)
        return JournalText::tr("%1 min").arg(minutes);
    if (minutes < 24LL * 60)
        return JournalText::tr("%1 h %2 min").arg(minutes / 60).arg(minutes % 60);
    return JournalText::tr("%1 d %2 h").arg(minutes / 1440).arg(minutes % 1440 / 60);
}

QString product_text(const std::optional<trading::ProductType>& product) {
    if (!product)
        return dash();
    switch (*product) {
        case trading::ProductType::Intraday:
        case trading::ProductType::CoverOrder:
        case trading::ProductType::BracketOrder:
            return JournalText::tr("Intraday");
        case trading::ProductType::Delivery:
            return JournalText::tr("Delivery");
        case trading::ProductType::Margin:
            return JournalText::tr("Carried (NRML)");
        case trading::ProductType::MTF:
            return JournalText::tr("Margin funded (MTF)");
    }
    return dash();
}

QString side_text(const Trade& trade) {
    return trade.is_long ? JournalText::tr("LONG") : JournalText::tr("SHORT");
}

QString state_text(const Trade& trade) {
    switch (trade.state) {
        case TradeState::Open:
            return trade.expiry.isValid() && trade.expiry < services::journal::journal_day(
                                                                QDateTime::currentMSecsSinceEpoch(), trade.utc_offset_s)
                       ? JournalText::tr("Expired")
                       : JournalText::tr("Open");
        case TradeState::EntryMissing:
            return JournalText::tr("Entry not known");
        case TradeState::Closed:
            break;
    }
    return trade.multiplier > 0 ? JournalText::tr("Closed") : JournalText::tr("Size not known");
}

QString estimate_text() {
    return JournalText::tr("Estimated with the rates in force on the day of each trade (table checked on %1) and the "
                           "brokerage plan of the broker. The contract note rounds the tax and the stamp duty of a day "
                           "to whole rupees.")
        .arg(fmt::calendar_date(trading::charges::rates_checked()));
}

QStringList charge_lines(const trading::charges::Charges& charges, const QString& currency) {
    const std::pair<QString, double> items[] = {
        {JournalText::tr("Brokerage"), charges.brokerage},
        {JournalText::tr("Transaction tax (STT / CTT)"), charges.stt},
        {JournalText::tr("Exchange fees"), charges.exchange},
        {JournalText::tr("SEBI fee"), charges.regulator},
        {JournalText::tr("Stamp duty"), charges.stamp},
        {JournalText::tr("GST"), charges.gst},
        {JournalText::tr("Depository"), charges.depository},
    };
    QStringList out;
    for (const auto& [name, amount] : items) {
        if (amount > 0)
            out << QStringLiteral("%1: %2").arg(name, fmt::money(amount, currency));
    }
    return out;
}

QString group_title(GroupBy by) {
    switch (by) {
        case GroupBy::Setup:
            return JournalText::tr("Setup");
        case GroupBy::Symbol:
            return JournalText::tr("Symbol");
        case GroupBy::Side:
            return JournalText::tr("Side");
        case GroupBy::Weekday:
            return JournalText::tr("Weekday");
        case GroupBy::Hour:
            return JournalText::tr("Hour of entry");
        case GroupBy::Product:
            return JournalText::tr("Product");
        case GroupBy::Account:
            return JournalText::tr("Account");
        case GroupBy::Month:
            return JournalText::tr("Month");
    }
    return {};
}

QString group_text(GroupBy by, const QString& key, const QHash<QString, QString>& accounts) {
    switch (by) {
        case GroupBy::Setup:
            return key.isEmpty() ? JournalText::tr("(no setup)") : key;
        case GroupBy::Symbol:
            return key;
        case GroupBy::Side:
            return key == QLatin1String("long") ? JournalText::tr("Long") : JournalText::tr("Short");
        case GroupBy::Weekday:
            return QLocale().standaloneDayName(key.toInt(), QLocale::ShortFormat);
        case GroupBy::Hour:
            return key.isEmpty() ? JournalText::tr("(time not known)") : JournalText::tr("%1:00").arg(key);
        case GroupBy::Product: {
            for (const auto product : {trading::ProductType::Intraday, trading::ProductType::Delivery,
                                       trading::ProductType::Margin, trading::ProductType::MTF}) {
                if (key == QLatin1String(trading::product_type_str(product)))
                    return product_text(product);
            }
            return JournalText::tr("(not known)");
        }
        case GroupBy::Account:
            return accounts.value(key, key);
        case GroupBy::Month:
            return QLocale().toString(QDate::fromString(key, QStringLiteral("yyyy-MM")), QStringLiteral("MMM yyyy"));
    }
    return key;
}

QString execution_title(ExecutionBy by) {
    switch (by) {
        case ExecutionBy::Kind:
            return JournalText::tr("Order type");
        case ExecutionBy::Symbol:
            return JournalText::tr("Symbol");
        case ExecutionBy::Hour:
            return JournalText::tr("Time of day");
    }
    return {};
}

QString execution_text(ExecutionBy by, const QString& key) {
    switch (by) {
        case ExecutionBy::Kind:
            return key == QLatin1String("limit") ? JournalText::tr("Limit") : JournalText::tr("Market");
        case ExecutionBy::Symbol:
            return key;
        case ExecutionBy::Hour:
            return group_text(GroupBy::Hour, key, {});
    }
    return key;
}

} // namespace fincept::screens::journal_kit
