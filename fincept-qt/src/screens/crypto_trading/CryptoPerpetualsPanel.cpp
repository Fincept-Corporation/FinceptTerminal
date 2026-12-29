#include "screens/crypto_trading/CryptoPerpetualsPanel.h"

#include "datahub/DataHub.h"
#include "screens/crypto_trading/CryptoTypes.h"
#include "services/crypto/PerpetualsProducer.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/tables/NumericTableWidgetItem.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/EmptyState.h"

#include <QComboBox>
#include <QDateTime>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::crypto {

namespace fmt = fincept::ui::formatting;
using services::crypto::Perpetual;
using services::crypto::PerpetualsProducer;

namespace {
enum PerpCol {
    PcContract,
    PcPrice,
    PcChange,
    PcFunding,
    PcEvery,
    PcYear,
    PcNext,
    PcInterest,
    PcInterestChange,
    PcVolume,
    PcCount
};
} // namespace

CryptoPerpetualsPanel::CryptoPerpetualsPanel(QWidget* parent) : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(8, 4, 8, 4);
    bar->setSpacing(8);
    filter_ = new QLineEdit;
    filter_->setObjectName("cryptoOeInput");
    filter_->setClearButtonEnabled(true);
    filter_->setMaximumWidth(180);
    least_volume_ = new QComboBox;
    least_volume_->setObjectName("cryptoOeCombo");
    for (const double least : {0.0, 1e6, 1e7, 1e8})
        least_volume_->addItem(QString(), least);
    least_volume_->setCurrentIndex(1); // funding jumps about on contracts that hardly trade
    summary_ = new QLabel;
    summary_->setObjectName("cryptoOeLabel");
    bar->addWidget(filter_);
    bar->addWidget(least_volume_);
    bar->addWidget(summary_, 1);
    root->addLayout(bar);

    table_ = new QTableWidget(0, PcCount);
    table_->setObjectName("cryptoBottomTable");
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setHighlightSections(false);
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setResizeContentsPrecision(40); // of up to a thousand rows
    table_->horizontalHeader()->setSectionResizeMode(PcContract, QHeaderView::Stretch);
    table_->horizontalHeader()->setSortIndicator(PcYear, Qt::DescendingOrder);
    table_->setSortingEnabled(true);
    state_ = new ui::EmptyState;
    stack_ = new QStackedWidget;
    stack_->addWidget(table_);
    stack_->addWidget(state_);
    root->addWidget(stack_, 1);

    connect(filter_, &QLineEdit::textChanged, this, &CryptoPerpetualsPanel::rebuild);
    connect(least_volume_, &QComboBox::currentIndexChanged, this, &CryptoPerpetualsPanel::rebuild);
    connect(table_, &QTableWidget::cellDoubleClicked, this,
            [this](int row, int) { emit symbol_selected(table_->item(row, PcContract)->text()); });
    connect(state_, &ui::EmptyState::primary_clicked, this, [this]() {
        fincept::datahub::DataHub::instance().request(PerpetualsProducer::topic(exchange_), /*force=*/true);
    });
    fmt::on_format_changed(this, [this]() { rebuild(); });
    retranslate();
}

void CryptoPerpetualsPanel::set_exchange(const QString& exchange_id) {
    if (exchange_ == exchange_id)
        return;
    exchange_ = exchange_id;
    list_ = {};
    error_.clear();
    rebuild();
    if (isVisible())
        subscribe();
}

void CryptoPerpetualsPanel::subscribe() {
    auto& hub = fincept::datahub::DataHub::instance();
    hub.unsubscribe(this);
    if (exchange_.isEmpty())
        return;
    const QString topic = PerpetualsProducer::topic(exchange_);
    QPointer<CryptoPerpetualsPanel> self = this;
    hub.subscribe(this, topic, [self](const QVariant& v) {
        if (!self || !v.canConvert<services::crypto::PerpetualList>())
            return;
        self->list_ = v.value<services::crypto::PerpetualList>();
        self->error_.clear();
        self->rebuild();
    });
    hub.subscribe_errors(this, topic, [self](const QString& error) {
        if (!self)
            return;
        self->error_ = error;
        self->rebuild();
    });
}

void CryptoPerpetualsPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    subscribe();
}

void CryptoPerpetualsPanel::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    fincept::datahub::DataHub::instance().unsubscribe(this);
}

void CryptoPerpetualsPanel::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(event);
}

void CryptoPerpetualsPanel::rebuild() {
    if (list_.rows.isEmpty()) {
        stack_->setCurrentWidget(state_);
        summary_->clear();
        state_->apply(
            error_.isEmpty()
                ? ui::EmptyState::no_data_spec(
                      tr("Loading…"),
                      tr("Every perpetual contract of %1 with its funding and open interest.").arg(exchange_.toUpper()))
                : ui::EmptyState::error_spec(error_));
        return;
    }
    stack_->setCurrentWidget(table_);
    const QString wanted = filter_->text().trimmed();
    const double least = least_volume_->currentData().toDouble();
    QVector<Perpetual> rows;
    for (const Perpetual& p : std::as_const(list_.rows))
        if (p.symbol.contains(wanted, Qt::CaseInsensitive) && !(p.in_dollars() && p.volume < least))
            rows.append(p);

    const int top = table_->verticalScrollBar()->value();
    table_->setSortingEnabled(false); // sorted, a row would move while its cells are being filled
    table_->setRowCount(int(rows.size()));
    const auto tone = [](double v) {
        return QColor(v > 0 ? ui::colors::POSITIVE() : v < 0 ? ui::colors::NEGATIVE() : ui::colors::TEXT_SECONDARY());
    };
    for (int r = 0; r < rows.size(); ++r) {
        const Perpetual& p = rows[r];
        const QString quote = pair_quote_ccy(p.symbol);
        const auto put = [this, r](int col, double value, const QString& text) {
            const bool known = std::isfinite(value);
            auto* item = new ui::NumericTableWidgetItem(known ? text : fmt::placeholder(), known ? value : -1e300);
            item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            table_->setItem(r, col, item);
            return item;
        };
        auto* name = new QTableWidgetItem(p.symbol);
        name->setToolTip(tr("Double-click to trade %1").arg(p.symbol));
        table_->setItem(r, PcContract, name);
        put(PcPrice, p.price, pair_price(p.price, p.symbol));
        put(PcChange, p.change_pct, fmt::pct(p.change_pct, 2))->setForeground(tone(p.change_pct));
        auto* funding = put(PcFunding, p.funding, fmt::pct(p.funding * 100.0, 4));
        funding->setForeground(tone(p.funding));
        funding->setToolTip(p.funding > 0   ? tr("Longs pay shorts")
                            : p.funding < 0 ? tr("Shorts pay longs")
                                            : QString());
        put(PcEvery, p.funding_hours, tr("%1 h").arg(p.funding_hours));
        put(PcYear, p.funding_per_year(), fmt::pct(p.funding_per_year(), 1))->setForeground(tone(p.funding));
        put(PcNext, p.next_funding_ms > 0 ? double(p.next_funding_ms) : Perpetual::kUnknown,
            fmt::time(QDateTime::fromMSecsSinceEpoch(p.next_funding_ms)));
        put(PcInterest, p.open_interest_value, fmt::money(p.open_interest_value, quote, fmt::Compact::FromSettings))
            ->setToolTip(QStringLiteral("%1 %2").arg(fmt::quantity(p.open_interest, 4),
                                                     p.symbol.section(QLatin1Char('/'), 0, 0)));
        const double change = list_.interest_change(p);
        put(PcInterestChange, change, fmt::pct(change, 2))->setForeground(tone(change));
        put(PcVolume, p.volume, fmt::money(p.volume, quote, fmt::Compact::FromSettings));
    }
    table_->setSortingEnabled(true);
    table_->verticalScrollBar()->setValue(top);
    table_->horizontalHeaderItem(PcInterestChange)
        ->setToolTip(
            tr("Of the coins open, since %1 when the terminal first read this list. It grows when new positions "
               "are opened and shrinks when they are closed.")
                .arg(fmt::time(QDateTime::fromMSecsSinceEpoch(list_.compared_with_ms))));

    const bool any_interest = std::any_of(list_.rows.cbegin(), list_.rows.cend(),
                                          [](const Perpetual& p) { return std::isfinite(p.open_interest); });
    table_->horizontalHeaderItem(PcInterest)
        ->setToolTip(any_interest ? tr("Positions open at the exchange, as it counts them: some count each contract "
                                       "once, some both sides.")
                                  : tr("%1 gives the open interest of one contract at a time only: see MARKET for the "
                                       "pair on screen.")
                                        .arg(exchange_.toUpper()));

    const auto mood = services::crypto::funding_mood(rows);
    QStringList text{tr("%1 of %2 contracts").arg(rows.size()).arg(list_.rows.size()),
                     tr("longs pay on %1, shorts on %2").arg(mood.longs_pay).arg(mood.shorts_pay)};
    if (std::isfinite(mood.median_per_year))
        text << tr("the middle one pays %1 a year").arg(fmt::pct(mood.median_per_year, 1));
    text << tr("as of %1").arg(fmt::time(QDateTime::fromMSecsSinceEpoch(list_.read_ms), true));
    summary_->setText(text.join(QStringLiteral(" · ")));
    QStringList problems = list_.gaps;
    if (!error_.isEmpty())
        problems << error_;
    if (!problems.isEmpty())
        summary_->setText(summary_->text() + QStringLiteral(" · ⚠ ") + problems.join(QLatin1Char(' ')));
    summary_->setToolTip(problems.join(QLatin1Char('\n')));
}

void CryptoPerpetualsPanel::retranslate() {
    filter_->setPlaceholderText(tr("Filter"));
    filter_->setAccessibleName(tr("Filter the contracts by name"));
    least_volume_->setItemText(0, tr("Every contract"));
    least_volume_->setItemText(1, tr("Trading over 1M a day"));
    least_volume_->setItemText(2, tr("Trading over 10M a day"));
    least_volume_->setItemText(3, tr("Trading over 100M a day"));
    least_volume_->setAccessibleName(tr("Least volume in 24 hours"));
    table_->setAccessibleName(tr("Perpetual contracts"));
    table_->setHorizontalHeaderLabels({tr("Contract"), tr("Price"), tr("24h"), tr("Funding"), tr("Paid every"),
                                       tr("A year"), tr("Next"), tr("Open interest"), tr("OI change"),
                                       tr("Volume 24h")});
    table_->horizontalHeaderItem(PcFunding)->setToolTip(
        tr("The next payment, in percent of the position. Positive: longs pay shorts; negative: shorts pay "
           "longs."));
    table_->horizontalHeaderItem(PcYear)->setToolTip(
        tr("What a year at this rate would come to, not compounded. The rate changes with every payment."));
    rebuild();
}

} // namespace fincept::screens::crypto
