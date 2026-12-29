// src/screens/ai_quant_lab/QuantModulePanel_SeriesOwn.cpp
//
// The user's own data as the source of a series view, next to tickers and pasted values
// (QuantModulePanel_Series.cpp):
//
//   CSV file    one or more columns of prices or returns; the second series can be a symbol
//   Portfolio   its holdings at today's weights as one series, or as several (SeriesShape::List)
//   Watchlist   its symbols in equal parts, or as several
//
// Every run says what was used and what was left out, and why.
#include "screens/ai_quant_lab/QuantModulePanel_SeriesTypes.h"
#include "screens/ai_quant_lab/QuantModulePanel_Styles.h"
#include "services/ai_quant_lab/OwnBasket.h"
#include "services/ai_quant_lab/SeriesFile.h"
#include "services/llm/OwnDataLoader.h"
#include "services/markets/MarketDataService.h"
#include "storage/repositories/PortfolioRepository.h"
#include "storage/repositories/WatchlistRepository.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/AutoLoadPane.h"

#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLocale>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <memory>

namespace fincept::screens {

using namespace fincept::screens::quant_styles;
namespace qs = fincept::services::quant;
using fincept::services::HistoryPoint;

namespace {

constexpr int kOwnMaxParts = 40; ///< symbols of a portfolio or watchlist whose prices are downloaded
constexpr int kOwnMinDays = 30;  ///< as with tickers

QLabel* own_note(QWidget* parent) {
    auto* label = new QLabel(parent);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setStyleSheet(
        QStringLiteral("color:%1; font-size:%2px;").arg(ui::colors::TEXT_TERTIARY(), ui::fonts::px(-3)));
    return label;
}

/// The shortest period of the price history that reaches back to `first`.
QString own_period_since(const QDate& first) {
    const qint64 days = first.daysTo(QDate::currentDate());
    return QString::fromLatin1(days <= 180    ? "6mo"
                               : days <= 365  ? "1y"
                               : days <= 730  ? "2y"
                               : days <= 1095 ? "3y"
                                              : "5y");
}

/// "AAPL, MSFT, NVDA and 4 more"
QString own_names(const QStringList& names, int most = 12) {
    if (names.size() <= most)
        return names.join(QStringLiteral(", "));
    return QuantModulePanel::tr("%1 and %2 more")
        .arg(names.mid(0, most).join(QStringLiteral(", ")))
        .arg(names.size() - most);
}

QString own_percent(double share) {
    return QLocale().toString(share * 100.0, 'f', 1) + QLatin1Char('%');
}

QStringList own_symbols(const QVector<qs::BasketPart>& parts) {
    QStringList out;
    for (const qs::BasketPart& p : parts)
        out << p.symbol;
    return out;
}

} // namespace

// ── The inputs ───────────────────────────────────────────────────────────────

void QuantModulePanel::add_own_series_inputs(const std::shared_ptr<SeriesSource>& src, QWidget* page,
                                             QVBoxLayout* layout) {
    const QString view = src->view;
    const std::weak_ptr<SeriesSource> weak = src;
    const auto combo = [page](const QString& memory_name) {
        auto* c = new QComboBox(page);
        c->setProperty("quantMemoryName", memory_name);
        c->setStyleSheet(combo_ss());
        return c;
    };
    const auto add_row = [this, page, layout](const QString& label, QWidget* input, QPointer<QWidget>& row) {
        row = build_input_row(label, input, page);
        layout->addWidget(row);
    };

    // ── CSV file ──
    auto* file_box = new QWidget(page);
    auto* file_row = new QHBoxLayout(file_box);
    file_row->setContentsMargins(0, 0, 0, 0);
    file_row->setSpacing(4);
    auto* file = new QLineEdit(file_box);
    file->setProperty("quantMemoryName", QStringLiteral("src_file"));
    file->setPlaceholderText(tr("Path of a CSV file"));
    file->setAccessibleName(tr("CSV file"));
    file->setStyleSheet(input_ss());
    auto* browse = new QPushButton(tr("BROWSE…"), file_box);
    browse->setObjectName(QStringLiteral("quantQuietButton"));
    browse->setCursor(Qt::PointingHandCursor);
    browse->setToolTip(tr("Choose a CSV file: a column of dates and one or more columns of prices or returns"));
    file_row->addWidget(file, 1);
    file_row->addWidget(browse);
    src->file = file;
    add_row(tr("CSV File"), file_box, src->row_file);
    src->file_note = own_note(page);
    layout->addWidget(src->file_note);

    if (src->shape == SeriesShape::List) {
        auto* columns = new QLineEdit(page);
        columns->setProperty("quantMemoryName", QStringLiteral("src_columns"));
        columns->setPlaceholderText(tr("All columns (or their names, comma-separated)"));
        columns->setAccessibleName(tr("Columns"));
        columns->setStyleSheet(input_ss());
        src->columns = columns;
        add_row(tr("Columns"), columns, src->row_columns);
    } else {
        src->column = combo(QStringLiteral("src_column"));
        add_row(tr("Column"), src->column, src->row_column);
        if (src->shape == SeriesShape::Pair) {
            src->column2 = combo(QStringLiteral("src_column2"));
            add_row(tr("Second Series"), src->column2, src->row_column2);
            connect(src->column2, &QComboBox::currentIndexChanged, this, [this, view](int) { sync_series_mode(view); });
        }
    }
    src->values = combo(QStringLiteral("src_values"));
    src->values->addItem(tr("Prices or values"), int(qs::CsvValues::Prices));
    src->values->addItem(tr("Returns (0.01 = 1%)"), int(qs::CsvValues::Returns));
    src->values->addItem(tr("Returns in % (1 = 1%)"), int(qs::CsvValues::ReturnsPercent));
    add_row(tr("Values Are"), src->values, src->row_values);

    // The file is read when its path settles; what the user picks himself also sets the likely column.
    auto* settle = new QTimer(file);
    settle->setSingleShot(true);
    settle->setInterval(300);
    connect(file, &QLineEdit::textChanged, settle, [settle, file]() {
        if (file->hasFocus())
            file->setProperty("ownPicked", true);
        settle->start();
    });
    connect(settle, &QTimer::timeout, this, [this, weak, view]() {
        const auto s = weak.lock();
        if (!s || !s->file)
            return;
        const bool picked = s->file->property("ownPicked").toBool();
        s->file->setProperty("ownPicked", false);
        const QString path = s->file->text().trimmed();
        if (path.isEmpty()) {
            s->file_note->clear();
            sync_series_mode(view);
            return;
        }
        s->file_note->setText(tr("Reading the file…"));
        qs::load_series_file(path, s->file, [this, weak, view, path, picked](const qs::CsvSeries& f) {
            const auto now = weak.lock();
            if (now && now->file && now->file->text().trimmed() == path)
                show_series_file(*now, f, picked);
            sync_series_mode(view);
        });
    });
    connect(browse, &QPushButton::clicked, this, [this, weak]() {
        const auto s = weak.lock();
        if (!s || !s->file)
            return;
        const QString path = QFileDialog::getOpenFileName(this, tr("Choose a CSV File"),
                                                          QFileInfo(s->file->text().trimmed()).absolutePath(),
                                                          tr("CSV files (*.csv *.tsv *.txt);;All files (*)"));
        if (path.isEmpty() || !s->file)
            return;
        s->file->setProperty("ownPicked", true);
        s->file->setText(QString()); // the same file again is read again
        s->file->setText(path);
    });

    // ── Portfolio, watchlist ──
    src->portfolio = combo(QStringLiteral("src_portfolio"));
    if (const auto r = PortfolioRepository::instance().list_portfolios(); r.is_ok())
        for (const auto& p : r.value())
            src->portfolio->addItem(p.name, p.id);
    add_row(tr("Portfolio"), src->portfolio, src->row_portfolio);
    src->watchlist = combo(QStringLiteral("src_watchlist"));
    if (const auto r = WatchlistRepository::instance().list_all(); r.is_ok())
        for (const auto& w : r.value())
            src->watchlist->addItem(w.name, w.id);
    add_row(tr("Watchlist"), src->watchlist, src->row_watchlist);
    src->book_note = own_note(page);
    layout->addWidget(src->book_note);
    for (const auto& list : {src->portfolio, src->watchlist})
        connect(list, &QComboBox::currentIndexChanged, this, [this, view](int) { show_own_list(view); });
}

void QuantModulePanel::show_series_file(SeriesSource& src, const qs::CsvSeries& f, bool picked) {
    if (!f.ok()) {
        src.file_note->setText(QString::fromUtf8("⚠ ") + f.error);
        return;
    }
    const QStringList names = f.names();
    QStringList parts{tr("%1 rows").arg(QLocale().toString(f.rows))};
    if (!f.dates.isEmpty())
        parts << tr("%1 to %2")
                     .arg(QLocale().toString(f.dates.first(), QLocale::ShortFormat),
                          QLocale().toString(f.dates.last(), QLocale::ShortFormat));
    else
        parts << tr("no dates");
    parts << tr("columns: %1").arg(own_names(names));
    src.file_note->setText((QStringList{parts.join(QStringLiteral(" · "))} + f.notes).join(QLatin1Char('\n')));

    // The combos get their items in one go: a remembered column is put back when they arrive.
    const auto fill = [&names](QComboBox* c, const QString& last, const QString& last_data) {
        const QString before = c->currentText();
        QStringList items = names;
        if (!last.isEmpty())
            items << last;
        if (c->count() == items.size() && c->itemText(0) == items.first() &&
            c->itemText(c->count() - 1) == items.last())
            return;
        c->clear();
        c->addItems(items);
        if (!last.isEmpty())
            c->setItemData(c->count() - 1, last_data);
        if (const int at = before.isEmpty() ? -1 : c->findText(before); at >= 0)
            c->setCurrentIndex(at);
    };
    if (src.column)
        fill(src.column, {}, {});
    if (src.column2)
        fill(src.column2, tr("A symbol (below)"), QLatin1String(SeriesSource::kOtherTicker));
    if (!picked)
        return;
    const int likely = qs::default_column(f);
    if (src.column)
        src.column->setCurrentIndex(likely);
    if (src.column2)
        src.column2->setCurrentIndex(src.column2->count() - 1); // against the market, unless told otherwise
    if (src.values && likely >= 0)
        src.values->setCurrentIndex(src.values->findData(int(qs::guess_values(f.columns[likely]))));
}

void QuantModulePanel::show_own_list(const QString& view) {
    SeriesSource* src = series_source(view);
    if (!src || !src->book_note)
        return;
    src->book_note->clear();
    const bool portfolio = src->origin() == SeriesSource::Portfolio;
    if (!portfolio && src->origin() != SeriesSource::Watchlist)
        return;
    const QComboBox* list = portfolio ? src->portfolio : src->watchlist;
    const QString id = list ? list->currentData().toString() : QString();
    if (id.isEmpty()) {
        src->book_note->setText(portfolio ? tr("There is no portfolio yet. Create one in the Portfolio tab.")
                                          : tr("There is no watchlist yet. Create one in the Watchlist tab."));
        return;
    }
    const bool in_order = src->shape == SeriesShape::List;
    const auto show = [in_order, portfolio](QLabel* note, const QVector<qs::BasketPart>& all) {
        QVector<qs::BasketPart> parts = qs::largest_parts(all, kOwnMaxParts);
        const double total = [&parts]() {
            double t = 0;
            for (const auto& p : parts)
                t += p.weight;
            return t;
        }();
        if (in_order)
            std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.symbol < b.symbol; });
        QStringList names;
        for (const auto& p : std::as_const(parts))
            names << (portfolio && total != 0 ? QStringLiteral("%1 %2").arg(p.symbol, own_percent(p.weight / total))
                                              : p.symbol);
        note->setText(names.isEmpty() ? tr("It holds nothing that has a value now.")
                      : in_order      ? tr("In this order: %1").arg(own_names(names, kOwnMaxParts))
                                      : own_names(names));
    };
    if (!portfolio) {
        QVector<qs::BasketPart> all;
        if (const auto r = WatchlistRepository::instance().get_stocks(id); r.is_ok())
            for (const auto& s : r.value())
                all << qs::BasketPart{s.symbol, 1.0};
        show(src->book_note, all);
        return;
    }
    src->book_note->setText(tr("Reading its holdings…"));
    const std::weak_ptr<SeriesSource> weak = views_.constFind(view)->series;
    ai_chat::load_own_data(ai_chat::OwnData::Kind::Portfolio, id, list->currentText(), src->book_note,
                           [weak, id, show](const ai_chat::OwnData& d) {
                               const auto s = weak.lock();
                               if (!s || !s->book_note || s->origin() != SeriesSource::Portfolio ||
                                   s->portfolio->currentData().toString() != id)
                                   return; // another one was chosen in the meantime
                               if (!d.ok()) {
                                   s->book_note->setText(QString::fromUtf8("⚠ ") + d.error);
                                   return;
                               }
                               QVector<qs::BasketPart> all;
                               for (const auto& h : d.book.holdings)
                                   all << qs::BasketPart{h.symbol, h.weight};
                               show(s->book_note, all);
                           });
}

QString QuantModulePanel::series_label(const QString& view) const {
    const SeriesSource* src = series_source(view);
    if (!src)
        return {};
    QString own;
    switch (src->origin()) {
        case SeriesSource::File:
            own = src->file ? QFileInfo(src->file->text().trimmed()).fileName() : QString();
            if (!own.isEmpty() && src->column && !src->column->currentText().isEmpty())
                own += QStringLiteral(" · ") + src->column->currentText();
            break;
        case SeriesSource::Portfolio:
            own = src->portfolio ? src->portfolio->currentText() : QString();
            break;
        case SeriesSource::Watchlist:
            own = src->watchlist ? src->watchlist->currentText() : QString();
            break;
        case SeriesSource::Ticker:
        case SeriesSource::Custom:
            return series_symbols(view).join(QStringLiteral(", "));
    }
    if (own.isEmpty())
        return tr("nothing chosen yet");
    if (src->shape == SeriesShape::Pair && (src->origin() != SeriesSource::File || src->against_ticker()))
        return own + tr(" vs ") + second_series_symbol(*src);
    return own;
}

QString QuantModulePanel::series_file_stamp(const QString& view) const {
    const SeriesSource* src = series_source(view);
    if (!src || src->origin() != SeriesSource::File || !src->file)
        return {};
    const QFileInfo info(src->file->text().trimmed());
    return info.isFile() ? QStringLiteral("%1/%2").arg(info.lastModified().toMSecsSinceEpoch()).arg(info.size())
                         : QString();
}

QString QuantModulePanel::second_series_symbol(const SeriesSource& src) const {
    if (!src.box2)
        return {};
    const auto inst = src.box2->current_instrument();
    return (inst.is_valid() && !inst.symbol.isEmpty() ? inst.symbol : src.box2->text()).trimmed().toUpper();
}

// ── Reading it for a run ─────────────────────────────────────────────────────

void QuantModulePanel::fetch_own_series(quint64 pane_id, const QString& view, SeriesThen then) {
    const SeriesSource* src = series_source(view);
    if (!src)
        return;
    const bool pair = src->shape == SeriesShape::Pair;
    const bool versus = pair && (src->origin() != SeriesSource::File || src->against_ticker());
    const QString second = versus ? second_series_symbol(*src) : QString();
    if (versus && second.isEmpty()) {
        pane_->fail(pane_id, tr("Pick the symbol to compare with."), tr("Check the inputs"));
        return;
    }
    if (src->origin() == SeriesSource::File)
        fetch_file_series(pane_id, view, second, std::move(then));
    else
        fetch_list_series(pane_id, view, second, std::move(then));
}

void QuantModulePanel::fetch_file_series(quint64 pane_id, const QString& view, const QString& second, SeriesThen then) {
    const SeriesSource* src = series_source(view);
    const QString path = src->file ? src->file->text().trimmed() : QString();
    if (path.isEmpty()) {
        pane_->fail(pane_id, tr("Choose a CSV file, or another source."), tr("Check the inputs"));
        return;
    }
    const SeriesShape shape = src->shape;
    const auto kind = static_cast<qs::CsvValues>(src->values ? src->values->currentData().toInt() : 0);
    QStringList wanted;
    if (src->column)
        wanted << src->column->currentText();
    if (src->column2 && second.isEmpty())
        wanted << src->column2->currentText();
    if (src->columns)
        for (const QString& c : src->columns->text().split(QLatin1Char(','), Qt::SkipEmptyParts))
            wanted << c.trimmed();
    pane_->set_loading_text(tr("Reading %1…").arg(QFileInfo(path).fileName()));
    cancel_series_fetch(pane_id);
    auto* owner = new QObject(this);
    fetches_.insert(pane_id, owner);
    qs::load_series_file(path, owner, [=, this](const qs::CsvSeries& f) {
        if (!pane_ || !pane_->is_current(pane_id))
            return;
        const auto fail = [this, pane_id](const QString& why) {
            pane_->fail(pane_id, why, tr("The CSV file cannot be used as it is"));
        };
        if (!f.ok())
            return fail(f.error);
        QStringList names = wanted;
        names.removeAll(QString());
        if (names.isEmpty() && shape == SeriesShape::List)
            names = f.names();
        if (names.isEmpty())
            names << f.columns[qs::default_column(f)].name;
        const qs::CsvPick p = qs::pick_series(f, names, kind, kOwnMinDays);
        if (!p.error.isEmpty())
            return fail(p.error);
        if (shape == SeriesShape::List && p.names.size() < 2)
            return fail(tr("This analysis compares several series, and the file has one: “%1”.").arg(p.names.first()));
        if (shape == SeriesShape::Pair && second.isEmpty() && p.names.size() < 2)
            return fail(tr("Choose two different columns, or a symbol as the second series."));

        auto data = std::make_shared<SeriesData>();
        data->symbols = p.names;
        data->dates = p.dates;
        for (int i = 0; i < p.names.size(); ++i) {
            const bool range = i == 0 && !p.open.isEmpty() && !p.high.isEmpty() && !p.low.isEmpty();
            const bool volume = i == 0 && !p.volume.isEmpty();
            data->close << p.close[i];
            data->open << (range ? p.open : p.close[i]);
            data->high << (range ? p.high : p.close[i]);
            data->low << (range ? p.low : p.close[i]);
            data->volume << (volume ? p.volume : QVector<double>(p.close[i].size(), 0.0));
            data->has_range << range;
            data->has_volume << volume;
        }
        const QString file_name = QFileInfo(path).fileName();
        const QString note = p.notes.isEmpty() ? QString() : QLatin1Char(' ') + p.notes.join(QLatin1Char(' '));
        if (second.isEmpty()) {
            const int rows = static_cast<int>(p.close.first().size());
            const QString source = p.dates.isEmpty()
                                       ? tr("Data: %1 from your file %2 · %3 rows, without dates")
                                             .arg(own_names(p.names), file_name, QString::number(rows))
                                       : tr("Data: %1 from your file %2 · %3 rows, %4 to %5")
                                             .arg(own_names(p.names), file_name, QString::number(rows),
                                                  QLocale().toString(p.dates.first(), QLocale::ShortFormat),
                                                  QLocale().toString(p.dates.last(), QLocale::ShortFormat));
            series_ready(pane_id, view, data, source + QLatin1Char('.') + note, then);
            return;
        }

        // Against a symbol: its daily prices on the dates of the file.
        if (p.dates.isEmpty())
            return fail(tr("The file has no dates, so it cannot be matched with %1. Add a column of dates, or choose a "
                           "column of the file as the second series.")
                            .arg(second));
        download_bars(pane_id, {second}, own_period_since(p.dates.first()), true, [=, this](const SeriesBars& bars) {
            const auto other = align_bars({second}, bars);
            QHash<QDate, int> at;
            for (int i = 0; i < other->dates.size(); ++i)
                at.insert(other->dates[i], i);
            auto both = std::make_shared<SeriesData>();
            both->symbols = QStringList{p.names.first(), second};
            both->has_range = {false, true};
            both->has_volume = {false, true};
            QVector<double> mine, open, high, low, close, volume;
            for (int i = 0; i < p.dates.size(); ++i) {
                const int j = at.value(p.dates[i], -1);
                if (j < 0)
                    continue;
                both->dates << p.dates[i];
                mine << p.close.first()[i];
                open << other->open[0][j];
                high << other->high[0][j];
                low << other->low[0][j];
                close << other->close[0][j];
                volume << other->volume[0][j];
            }
            if (both->dates.size() < kOwnMinDays) {
                pane_->fail(pane_id,
                            tr("The file and %1 have only %2 days in common. At least %3 are needed.")
                                .arg(second)
                                .arg(both->dates.size())
                                .arg(kOwnMinDays),
                            tr("Not enough history"));
                return;
            }
            both->open = {mine, open};
            both->high = {mine, high};
            both->low = {mine, low};
            both->close = {mine, close};
            both->volume = {QVector<double>(mine.size(), 0.0), volume};
            series_ready(pane_id, view, both,
                         tr("Data: %1 from your file %2 against %3 · %4 days in common, %5 to %6.")
                                 .arg(p.names.first(), file_name, second, QString::number(both->dates.size()),
                                      QLocale().toString(both->dates.first(), QLocale::ShortFormat),
                                      QLocale().toString(both->dates.last(), QLocale::ShortFormat)) +
                             note,
                         then);
        });
    });
}

void QuantModulePanel::fetch_list_series(quint64 pane_id, const QString& view, const QString& second, SeriesThen then) {
    const SeriesSource* src = series_source(view);
    const bool portfolio = src->origin() == SeriesSource::Portfolio;
    const QComboBox* list = portfolio ? src->portfolio : src->watchlist;
    const QString id = list ? list->currentData().toString() : QString();
    const QString name = list ? list->currentText() : QString();
    if (id.isEmpty()) {
        pane_->fail(pane_id,
                    portfolio
                        ? tr("There is no portfolio yet. Create one in the Portfolio tab, or choose another source.")
                        : tr("There is no watchlist yet. Create one in the Watchlist tab, or choose another source."),
                    tr("Check the inputs"));
        return;
    }
    const bool several = src->shape == SeriesShape::List;
    const bool whole = src->order_matters;
    const QString period = src->period ? src->period->currentData().toString() : QStringLiteral("1y");
    const QString period_text = src->period ? src->period->currentText() : QString();
    const int need = several ? 2 : 1;
    pane_->set_loading_text(tr("Reading %1…").arg(name));

    const auto go_on = [=, this](const QVector<qs::BasketPart>& all, const QStringList& no_value, bool foreign) {
        if (!pane_ || !pane_->is_current(pane_id))
            return;
        const auto fail = [this, pane_id](const QString& why) { pane_->fail(pane_id, why, tr("Not enough data")); };
        QVector<qs::BasketPart> parts = qs::largest_parts(all, kOwnMaxParts);
        const double used = qs::weight_share(parts, qs::largest_parts(all, static_cast<int>(all.size())));
        const bool cut = parts.size() < qs::largest_parts(all, static_cast<int>(all.size())).size();
        if (parts.size() < need) {
            fail(several ? tr("“%1” has fewer than two symbols with a known value, and this analysis compares several.")
                               .arg(name)
                         : tr("“%1” holds nothing with a known value.").arg(name));
            return;
        }
        // The same order every time: inputs of some views belong to the symbols by position.
        if (several)
            std::sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) { return a.symbol < b.symbol; });
        QStringList symbols = own_symbols(parts);
        if (!second.isEmpty() && !symbols.contains(second))
            symbols << second;
        pane_->set_loading_text(
            tr("Downloading %1 of daily prices for %2 symbols…").arg(period_text).arg(symbols.size()));
        download_bars(pane_id, symbols, period, whole, [=, this](const SeriesBars& bars) {
            if (!second.isEmpty() && bars.value(second).isEmpty())
                return fail(tr("No daily prices for %1.").arg(second));
            QHash<QString, int> days;
            for (const auto& p : parts)
                days.insert(p.symbol, static_cast<int>(bars.value(p.symbol).size()));
            const QVector<qs::BasketPart> kept = whole ? parts : qs::parts_with_history(parts, days);
            if (kept.size() < need)
                return fail(tr("There are no daily prices for %1.").arg(own_names(own_symbols(parts))));

            QStringList columns = own_symbols(kept);
            if (!second.isEmpty())
                columns << second; // again, when it is also a holding: it is a series of its own
            auto data = align_bars(columns, bars);
            if (data->dates.size() < kOwnMinDays) {
                const auto youngest = std::min_element(kept.begin(), kept.end(), [&days](const auto& a, const auto& b) {
                    return days.value(a.symbol) < days.value(b.symbol);
                });
                return fail(
                    tr("Only %1 trading days have a price of every symbol, %2 has the fewest (%3). Choose a longer "
                       "period, or the Ticker source with the symbols you want.")
                        .arg(QString::number(data->dates.size()), youngest->symbol,
                             QString::number(days.value(youngest->symbol))));
            }
            const QString span = tr("%1 of daily prices · %2 trading days · last %3")
                                     .arg(period_text, QString::number(data->dates.size()),
                                          QLocale().toString(data->dates.last(), QLocale::ShortFormat));
            QString source;
            QStringList notes;
            if (several) {
                if (portfolio)
                    for (const auto& p : kept)
                        data->weights << p.weight;
                source = tr("Data: %1 (from “%2”) · %3.").arg(own_names(own_symbols(kept), kOwnMaxParts), name, span);
            } else {
                const QVector<double> index = qs::basket_index(data->close.mid(0, kept.size()), kept);
                if (index.isEmpty())
                    return fail(
                        tr("The long and short positions of “%1” cancel each other out, so there is no return of "
                           "the whole to analyse.")
                            .arg(name));
                auto one = std::make_shared<SeriesData>();
                one->dates = data->dates;
                one->symbols = QStringList{name};
                for (auto* v : {&one->open, &one->high, &one->low, &one->close})
                    *v << index;
                one->volume << QVector<double>(index.size(), 0.0);
                one->has_range << false;
                one->has_volume << false;
                if (!second.isEmpty()) {
                    const int s = static_cast<int>(kept.size());
                    one->symbols << second;
                    one->open << data->open[s];
                    one->high << data->high[s];
                    one->low << data->low[s];
                    one->close << data->close[s];
                    one->volume << data->volume[s];
                    one->has_range << true;
                    one->has_volume << true;
                }
                data = one;
                source = portfolio ? tr("Data: the %1 holdings of “%2” at today's weights%3 · %4.")
                                         .arg(QString::number(kept.size()), name,
                                              second.isEmpty() ? QString() : tr(" vs ") + second, span)
                                   : tr("Data: the %1 symbols of “%2” in equal parts%3 · %4.")
                                         .arg(QString::number(kept.size()), name,
                                              second.isEmpty() ? QString() : tr(" vs ") + second, span);
                if (portfolio)
                    notes << tr("This is not what the account earned: past purchases and sales are not in it.");
            }
            if (foreign)
                notes << tr("Each holding counts in its own currency, without exchange rate moves.");
            if (cut)
                notes << tr("Only the %1 largest are used (%2 of the value).").arg(kOwnMaxParts).arg(own_percent(used));
            if (const QStringList out = qs::left_out(parts, kept); !out.isEmpty())
                notes << tr("Left out, with no or too short a price history: %1 (%2).")
                             .arg(own_names(out), own_percent(1.0 - qs::weight_share(kept, parts)));
            if (!no_value.isEmpty())
                notes << tr("Left out, without a value now: %1.").arg(own_names(no_value));
            if (!notes.isEmpty())
                source += QLatin1Char(' ') + notes.join(QLatin1Char(' '));
            series_ready(pane_id, view, data, source, then);
        });
    };

    cancel_series_fetch(pane_id);
    auto* owner = new QObject(this);
    fetches_.insert(pane_id, owner);
    if (!portfolio) {
        const auto r = WatchlistRepository::instance().get_stocks(id);
        QVector<qs::BasketPart> all;
        if (r.is_ok())
            for (const auto& s : r.value())
                all << qs::BasketPart{s.symbol, 1.0};
        QTimer::singleShot(0, owner, [go_on, all]() { go_on(all, {}, false); });
        return;
    }
    ai_chat::load_own_data(ai_chat::OwnData::Kind::Portfolio, id, name, owner, [=, this](const ai_chat::OwnData& d) {
        if (!d.ok()) {
            if (pane_ && pane_->is_current(pane_id))
                pane_->fail(pane_id, d.error, tr("Could not read the portfolio"));
            return;
        }
        QVector<qs::BasketPart> all;
        QStringList no_value;
        bool foreign = false;
        for (const auto& h : d.book.holdings) {
            if (std::isfinite(h.weight)) {
                all << qs::BasketPart{h.symbol, h.weight};
                foreign = foreign || h.currency != d.book.base_currency;
            } else {
                no_value << h.symbol;
            }
        }
        go_on(all, no_value, foreign);
    });
}

void QuantModulePanel::series_ready(quint64 pane_id, const QString& view, const std::shared_ptr<SeriesData>& data,
                                    const QString& source, const SeriesThen& then) {
    // An analysis of ranges or volume cannot run on closing prices alone.
    const SeriesSource* src = series_source(view);
    for (const auto& e : src ? src->inputs : QList<QPointer<QLineEdit>>()) {
        if (!e)
            continue;
        const auto kind = static_cast<SeriesKind>(e->property("quantSeriesKind").toInt());
        const int role =
            std::clamp(e->property("quantSeriesRole").toInt(), 0, static_cast<int>(data->symbols.size()) - 1);
        const bool range = kind == SeriesKind::Open || kind == SeriesKind::High || kind == SeriesKind::Low ||
                           kind == SeriesKind::OhlcvJson;
        const bool volume = kind == SeriesKind::Volume || kind == SeriesKind::OhlcvJson;
        if ((range && !data->has_range.value(role, true)) || (volume && !data->has_volume.value(role, true))) {
            pane_->fail(pane_id,
                        tr("This analysis needs open, high, low and volume, and “%1” has closing prices only. Choose a "
                           "ticker, or a CSV file with these columns.")
                            .arg(data->symbols.value(role)),
                        tr("Not enough data"));
            return;
        }
    }
    series_data_.insert(view, data);
    QJsonObject meta;
    meta.insert(QStringLiteral("source"), source);
    meta.insert(QStringLiteral("symbols"), QJsonArray::fromStringList(data->symbols));
    meta.insert(QStringLiteral("period"), data->period);
    meta.insert(QStringLiteral("days"), static_cast<int>(data->close.isEmpty() ? 0 : data->close.first().size()));
    if (!data->dates.isEmpty())
        meta.insert(QStringLiteral("last"), data->dates.last().toString(Qt::ISODate));
    then(meta);
}

} // namespace fincept::screens
