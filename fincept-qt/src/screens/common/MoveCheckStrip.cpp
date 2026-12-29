#include "screens/common/MoveCheckStrip.h"

#include "core/instrument/QuoteMeaning.h"
#include "ui/charts/DistributionChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QEvent>
#include <QGridLayout>
#include <QLabel>
#include <QStyle>
#include <QVBoxLayout>

#include <cmath>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace an = fincept::services::analytics;

namespace {

QString mcs_sheet() {
    return QStringLiteral("#mcsRoot{background:%1;border:1px solid %2;}"
                          "QLabel#mcsTitle{color:%3;background:transparent;font-size:%6px;font-weight:700;}"
                          "QLabel#mcsVerdict{color:%4;background:transparent;font-size:%7px;font-weight:700;}"
                          "QLabel#mcsVerdict[unusual=\"true\"]{color:%5;}"
                          "QLabel#mcsBasis,QLabel#mcsText{color:%4;background:transparent;font-size:%8px;}"
                          "QLabel#mcsCaption{color:%3;background:transparent;font-size:%8px;}")
        .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_TERTIARY(),
             ui::colors::TEXT_PRIMARY(), ui::colors::WARNING())
        .arg(ui::fonts::px(-3))
        .arg(ui::fonts::px(0))
        .arg(ui::fonts::px(-2));
}

} // namespace

MoveCheckStrip::MoveCheckStrip(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("mcsRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(mcs_sheet()); // the only sheet, before any child exists

    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(10, 8, 10, 8);
    v->setSpacing(4);
    const auto text = [this](const char* name) {
        auto* l = new QLabel(this);
        l->setObjectName(QString::fromLatin1(name));
        l->setTextFormat(Qt::PlainText);
        l->setWordWrap(true);
        return l;
    };
    title_ = text("mcsTitle");
    v->addWidget(title_);
    verdict_ = text("mcsVerdict");
    v->addWidget(verdict_);
    basis_ = text("mcsBasis");
    v->addWidget(basis_);
    year_caption_ = text("mcsCaption");
    year_caption_->setWordWrap(false);
    v->addWidget(year_caption_);
    year_ = new ui::DistributionChart(this);
    year_->set_show_percent(false);
    year_->set_signed_colors(true);
    year_->set_value_formatter([](double p) { return fmt::pct(p, 1); });
    year_->setFixedHeight(ui::metrics::height(104));
    v->addWidget(year_);
    auto* grid = new QGridLayout;
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(3);
    grid->setColumnStretch(1, 1);
    for (int i = 0; i < kRows; ++i) {
        caption_[i] = text("mcsCaption");
        caption_[i]->setWordWrap(false);
        text_[i] = text("mcsText");
        grid->addWidget(caption_[i], i, 0, Qt::AlignTop);
        grid->addWidget(text_[i], i, 1, Qt::AlignTop);
    }
    v->addLayout(grid);

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

void MoveCheckStrip::clear() {
    series_ = {};
    has_bars_ = false;
    quote_ = {};
    usable_ = false;
    render();
}

void MoveCheckStrip::set_bars(const QVector<services::HistoryPoint>& bars) {
    series_ = an::daily_series(bars);
    has_bars_ = true;
    render();
}

void MoveCheckStrip::set_quote(const services::QuoteData& quote, bool usable, const QDateTime& now_utc) {
    quote_ = quote;
    usable_ = usable;
    now_ = now_utc;
    render();
}

void MoveCheckStrip::set_row(Row row, const QString& text, const QString& tip) {
    text_[row]->setText(text.isEmpty() ? fmt::placeholder() : text);
    text_[row]->setToolTip(tip);
    caption_[row]->setToolTip(tip);
}

void MoveCheckStrip::render() {
    const services::QuoteData quote = usable_ ? quote_ : services::QuoteData();
    const int sessions = usable_ ? an::sessions_before(series_, quote) : series_.size();
    const an::UsualMoves usual = an::usual_moves(series_, sessions);
    const an::MoveReading move = an::read_move(usual, quote);
    const auto day = [](const QDate& d) { return fmt::calendar_date(d); };

    // The verdict, or why there is none.
    const double times = std::abs(move.times);
    const bool unusual = move.known() && times > 2;
    QString verdict;
    QString basis;
    if (move.known()) {
        verdict = times > 3 ? tr("Far out of the ordinary")
                  : unusual ? tr("Out of the ordinary")
                            : tr("An ordinary move");
        verdict = QStringLiteral("%1, %2").arg(verdict, tr("%1 x normal").arg(fmt::number(times, 1)));
        // A yield's move in basis points and its normal day in percent of the yield would not compare.
        const bool yield = core::instrument::is_yield(quote.symbol);
        const auto size = [&](double percent) {
            return yield ? fmt::bp(percent * quote.price / (1 + move.move / 100), 1, false)
                         : fmt::pct(percent, 2, false);
        };
        basis = tr("%1, against a normal day of %2.")
                    .arg(yield ? fmt::bp(quote.change * 100, 1) : fmt::pct(move.move), size(usual.normal));
    } else if (!has_bars_) {
        verdict = tr("Loading a year of prices.");
    } else if (series_.size() == 0) {
        verdict = tr("No year of prices to measure it against");
    } else if (usual.days < an::kFewestMoves) {
        verdict = tr("Too little history to say");
        basis = tr("Earlier trading days: %1. Needed: %2.").arg(usual.days).arg(an::kFewestMoves);
    } else if (!std::isfinite(usual.normal)) {
        verdict = tr("This price hardly ever moves");
    } else {
        verdict = tr("No current quote to judge");
    }
    verdict_->setText(verdict);
    if (verdict_->property("unusual").toBool() != unusual) {
        verdict_->setProperty("unusual", unusual);
        verdict_->style()->unpolish(verdict_);
        verdict_->style()->polish(verdict_);
    }
    basis_->setText(basis.isEmpty() ? QStringLiteral(" ") : basis); // the strip keeps its height
    basis_->setToolTip(move.known() ? tr("A normal day is the standard deviation of the last %1 daily moves, the "
                                         "current session left out.")
                                          .arg(usual.recent)
                                    : QString());

    year_->clear_markers();
    year_->set_samples(usual.moves);
    if (std::isfinite(usual.normal)) { // a normal day down and up: the scale of the picture and its meaning
        year_->add_marker(-usual.normal, QString());
        year_->add_marker(usual.normal, QString());
    }
    if (move.known())
        year_->add_marker(move.move, tr("Now"), ui::DistributionChart::MarkerRole::Accent);
    year_->set_state(!has_bars_              ? ui::PaintedChart::Loading
                     : usual.moves.isEmpty() ? ui::PaintedChart::Empty
                                             : ui::PaintedChart::Ready,
                     has_bars_ ? tr("No year of prices to show.") : QString());

    caption_[Rank]->setText(move.known() && move.move > 0 ? tr("Larger rises") : tr("Larger falls"));
    set_row(Rank,
            move.place > 0
                ? (move.place == 1 ? tr("none in the past year") : tr("%1 in the past year").arg(move.place - 1))
                : QString(),
            tr("Counted among the daily moves of the past year: %1.").arg(usual.days));

    const an::VolumeReading volume = an::read_volume(series_, sessions, quote, now_);
    if (std::isfinite(volume.times)) {
        const QString times_average = fmt::number(volume.times, 1);
        set_row(
            Volume,
            volume.running
                ? tr("%1 x an average day, %2 into the session").arg(times_average, fmt::pct(volume.elapsed, 0, false))
                : tr("%1 x an average day").arg(times_average),
            tr("%1 against %2").arg(fmt::volume(volume.volume), fmt::volume(volume.average)));
    } else {
        set_row(Volume, move.known() ? tr("not reported") : QString());
    }

    const an::YearReading year = an::read_year(series_, quote);
    set_row(High,
            !std::isfinite(year.from_high) ? QString()
            : year.new_high()              ? tr("a new high of the past year")
            : year.high_day.isValid()      ? tr("%1, set on %2").arg(fmt::pct(year.from_high, 1), day(year.high_day))
                                           : fmt::pct(year.from_high, 1),
            std::isfinite(year.high)
                ? tr("Highest price of the past year: %1")
                      .arg(fmt::price(year.high, fmt::instrument_for_symbol(quote.symbol, quote.currency)))
                : QString());
    set_row(
        Fall,
        !std::isfinite(year.worst) || !year.worst_to.isValid() ? QString()
        : year.regained.isValid()                              ? tr("%1, since made good").arg(fmt::pct(year.worst, 1))
                                  : tr("%1, not made good yet").arg(fmt::pct(year.worst, 1)),
        !year.worst_to.isValid() ? QString()
        : year.regained.isValid()
            ? tr("From %1 to %2, made good on %3. Closing prices, dividends included.")
                  .arg(day(year.worst_from), day(year.worst_to), day(year.regained))
            : tr("From %1 to %2. Closing prices, dividends included.").arg(day(year.worst_from), day(year.worst_to)));
}

void MoveCheckStrip::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void MoveCheckStrip::retranslate() {
    title_->setText(tr("IS THIS MOVE NORMAL?"));
    year_->setAccessibleName(tr("Daily moves of the past year"));
    year_caption_->setText(tr("Its daily moves of the past year"));
    year_caption_->setToolTip(
        tr("How many trading days moved by how much. The dashed grey lines are a normal day down and up."));
    caption_[Volume]->setText(tr("Volume"));
    caption_[High]->setText(tr("From the high"));
    caption_[Fall]->setText(tr("Worst fall"));
    render(); // the caption of the rank depends on the direction
}

} // namespace fincept::screens
