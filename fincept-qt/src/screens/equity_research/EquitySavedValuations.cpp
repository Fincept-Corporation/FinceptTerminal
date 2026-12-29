// src/screens/equity_research/EquitySavedValuations.cpp
#include "screens/equity_research/EquitySavedValuations.h"

#include "screens/equity_research/EquityResearchFormat.h"
#include "services/equity/EquityResearchService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QDate>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStyle>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace {

namespace sv_model = services::equity::valuation;
namespace sv_fmt = ui::formatting;

enum Column { kDate, kName, kModel, kValue, kPrice, kThen, kNow, kColumns };

const double kUnknown = std::numeric_limits<double>::quiet_NaN();

QTableWidgetItem* sv_cell(const QString& text, bool right = false) {
    auto* it = new QTableWidgetItem(text);
    it->setTextAlignment((right ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
    return it;
}

QString sv_pct(double v) {
    return std::isfinite(v) ? equity_fmt::pct(v, 1, /*signed_=*/true) : equity_fmt::dash();
}

/// "Base case, 28 Dec 2026"; a valuation that is not saved is the one on screen.
QString sv_title(const services::equity::SavedValuation& v) {
    if (v.id == 0)
        return EquitySavedValuations::tr("On screen now");
    const QString when = sv_fmt::date(v.created_at);
    return v.name.isEmpty() ? when : EquitySavedValuations::tr("%1, %2").arg(v.name, when);
}

} // namespace

QString EquitySavedValuations::assumption_text(double v, sv_model::Unit unit, const QString& currency) {
    if (!std::isfinite(v))
        return equity_fmt::dash();
    switch (unit) {
        case sv_model::Unit::Money:
            return equity_fmt::money(v, currency);
        case sv_model::Unit::PerShare:
            return equity_fmt::price(v, currency);
        case sv_model::Unit::Percent:
            return equity_fmt::pct(v, 2);
        case sv_model::Unit::Years:
            return sv_fmt::number(v, 0);
        case sv_model::Unit::YesNo:
            return v > 0.5 ? tr("yes") : tr("no");
        case sv_model::Unit::Shares:
            return sv_fmt::volume(v);
        case sv_model::Unit::Number:
            break;
    }
    return sv_fmt::number(v, 2);
}

EquitySavedValuations::EquitySavedValuations(std::function<SavedValuation()> current, QWidget* parent)
    : QWidget(parent), current_(std::move(current)) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(6);
    auto* bar = new QHBoxLayout;
    bar->setSpacing(6);
    for (QPushButton** b : {&save_btn_, &load_btn_, &compare_btn_, &rename_btn_, &delete_btn_, &export_btn_}) {
        *b = new QPushButton(this);
        (*b)->setObjectName(QStringLiteral("erBtn"));
        (*b)->setCursor(Qt::PointingHandCursor);
        bar->addWidget(*b);
    }
    bar->addStretch(1);
    root->addLayout(bar);

    table_ = new QTableWidget(0, kColumns, this);
    table_->setObjectName(QStringLiteral("valProj"));
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    ui::metrics::follow_row_height(table_, 22);
    root->addWidget(table_);
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("valNote"));
    note_->setWordWrap(true);
    root->addWidget(note_);

    connect(save_btn_, &QPushButton::clicked, this, &EquitySavedValuations::save_current);
    connect(load_btn_, &QPushButton::clicked, this, [this]() {
        if (const auto v = selected(); v.size() == 1)
            request_load(v.first());
    });
    connect(compare_btn_, &QPushButton::clicked, this, &EquitySavedValuations::compare);
    connect(rename_btn_, &QPushButton::clicked, this, &EquitySavedValuations::rename);
    connect(delete_btn_, &QPushButton::clicked, this, &EquitySavedValuations::remove);
    connect(export_btn_, &QPushButton::clicked, this, &EquitySavedValuations::export_excel);
    connect(table_, &QTableWidget::itemSelectionChanged, this, &EquitySavedValuations::update_buttons);
    connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (row >= 0 && row < rows_.size())
            request_load(rows_.at(row));
    });
    connect(&services::equity::ValuationLibrary::instance(), &services::equity::ValuationLibrary::changed, this,
            [this](const QString& symbol) {
                if (symbol == symbol_)
                    reload();
            });
    auto& research = services::equity::EquityResearchService::instance();
    const auto splits_answered = [this](Splits state, const QVector<services::equity::SplitEvent>& splits) {
        splits_state_ = state;
        splits_ = splits;
        render_upside_now();
        const qint64 waiting = std::exchange(load_waiting_, 0);
        for (const SavedValuation& v : std::as_const(rows_))
            if (waiting != 0 && v.id == waiting) {
                show_note({});
                request_load(SavedValuation(v));
                break;
            }
    };
    connect(&research, &services::equity::EquityResearchService::events_loaded, this,
            [this, splits_answered](const services::equity::EquityEvents& e) {
                if (e.symbol == symbol_)
                    splits_answered(e.actions_known ? Splits::Known : Splits::Failed, e.splits);
            });
    connect(&research, &services::equity::EquityResearchService::load_failed, this,
            [this, splits_answered](const services::equity::LoadFailure& f) {
                if (f.symbol == symbol_ && f.leg == QLatin1String("Events") && splits_state_ == Splits::Loading)
                    splits_answered(Splits::Failed, {});
            });
    retranslate();
}

void EquitySavedValuations::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::LanguageChange)
        retranslate();
}

void EquitySavedValuations::retranslate() {
    save_btn_->setText(tr("SAVE THIS VALUATION…"));
    save_btn_->setToolTip(tr("Keep the model above with all its assumptions, under a name and today's date"));
    load_btn_->setText(tr("LOAD"));
    load_btn_->setToolTip(tr("Put the selected valuation back into the model (double-click)"));
    compare_btn_->setText(tr("COMPARE"));
    compare_btn_->setToolTip(tr("Two selected valuations side by side, or the selected one with the model above"));
    rename_btn_->setText(tr("RENAME…"));
    delete_btn_->setText(tr("DELETE"));
    export_btn_->setText(tr("EXCEL…"));
    export_btn_->setToolTip(tr("Write the selected valuations, or the model above, to an Excel file whose formulas "
                               "follow when you change an assumption"));
    table_->setAccessibleName(tr("Saved valuations"));
    table_->setHorizontalHeaderLabels({tr("SAVED"), tr("NAME"), tr("MODEL"), tr("VALUE / SHARE"), tr("PRICE THEN"),
                                       tr("UPSIDE THEN"), tr("UPSIDE NOW")});
    render();
    show_note({});
}

void EquitySavedValuations::set_symbol(const QString& symbol) {
    if (symbol == symbol_)
        return;
    symbol_ = symbol;
    price_ = kUnknown;
    splits_state_ = Splits::NotAsked;
    splits_.clear();
    load_waiting_ = 0;
    reload();
}

void EquitySavedValuations::set_price(double price, const QString& currency) {
    if (price_ == price && price_currency_ == currency)
        return;
    price_ = price;
    price_currency_ = currency;
    render_upside_now();
}

void EquitySavedValuations::show_note(const QString& text, bool warn) {
    note_->setText(!text.isEmpty()   ? text
                   : rows_.isEmpty() ? tr("None yet for %1. A saved valuation keeps every assumption, so you can see "
                                          "later what you expected and what has changed.")
                                           .arg(symbol_)
                                     : QString());
    note_->setVisible(!note_->text().isEmpty());
    const QString name = warn ? QStringLiteral("valWarn") : QStringLiteral("valNote");
    if (note_->objectName() != name) {
        note_->setObjectName(name);
        note_->style()->unpolish(note_);
        note_->style()->polish(note_);
    }
}

void EquitySavedValuations::reload() {
    rows_.clear();
    QString problem;
    if (!symbol_.isEmpty()) {
        const auto r = services::equity::ValuationLibrary::instance().list(symbol_);
        if (r.is_err())
            problem = tr("The saved valuations could not be read: %1").arg(QString::fromStdString(r.error()));
        else
            rows_ = r.value();
    }
    render();
    show_note(problem, !problem.isEmpty());
    if (!rows_.isEmpty())
        ask_for_splits();
}

void EquitySavedValuations::ask_for_splits() {
    if (splits_state_ == Splits::Known || splits_state_ == Splits::Loading)
        return;
    splits_state_ = Splits::Loading;
    services::equity::EquityResearchService::instance().fetch_events(symbol_); // cached: the Overview asks for it too
}

double EquitySavedValuations::split_factor(const SavedValuation& v) const {
    if (v.id == 0)
        return 1.0; // the model on screen
    return splits_state_ == Splits::Known
               ? sv_model::shares_per_old_share(splits_, QDateTime::fromSecsSinceEpoch(v.created_at).date())
               : kUnknown;
}

void EquitySavedValuations::render() {
    table_->setVisible(!rows_.isEmpty());
    table_->setRowCount(static_cast<int>(rows_.size()));
    for (int i = 0; i < rows_.size(); ++i) {
        const SavedValuation& v = rows_.at(i);
        const double value = v.value.value_or(kUnknown);
        auto* date = sv_cell(sv_fmt::date(v.created_at));
        date->setToolTip(sv_fmt::date_time(v.created_at));
        table_->setItem(i, kDate, date);
        auto* name = sv_cell(v.name);
        name->setToolTip(v.note.isEmpty() ? v.name : QStringLiteral("%1\n%2").arg(v.name, v.note));
        table_->setItem(i, kName, name);
        table_->setItem(i, kModel, sv_cell(sv_model::model_name(v.assumptions.model)));
        table_->setItem(i, kValue, sv_cell(equity_fmt::price(value, v.assumptions.currency), true));
        table_->setItem(i, kPrice,
                        sv_cell(v.quote ? equity_fmt::price(*v.quote, v.quote_currency) : equity_fmt::dash(), true));
        table_->setItem(i, kThen, sv_cell(sv_pct(v.upside.value_or(kUnknown)), true));
        table_->setItem(i, kNow, sv_cell(equity_fmt::dash(), true));
    }
    render_upside_now();
    const int shown = std::min<int>(static_cast<int>(rows_.size()), 8);
    table_->setFixedHeight(table_->horizontalHeader()->sizeHint().height() +
                           shown * table_->verticalHeader()->defaultSectionSize() + 2 * table_->frameWidth() + 2);
    update_buttons();
}

void EquitySavedValuations::render_upside_now() {
    for (int i = 0; i < rows_.size() && i < table_->rowCount(); ++i) {
        const SavedValuation& v = rows_.at(i);
        const double factor = split_factor(v);
        QString text = equity_fmt::dash(), why;
        if (splits_state_ == Splits::Loading || splits_state_ == Splits::NotAsked)
            why = tr("Checking for share splits since then…");
        else if (splits_state_ == Splits::Failed)
            why =
                tr("The company's share splits could not be loaded, so the value cannot be set beside today's price.");
        else if (!std::isfinite(factor))
            why = tr("The share was split on about the day this was saved: the value may be per old or per new share.");
        else if (!(price_ > 0.0))
            why = tr("Waiting for today's price.");
        else if (price_currency_ != v.assumptions.currency)
            why = tr("The valuation is in %1, today's price in %2.").arg(v.assumptions.currency, price_currency_);
        else if (v.value) {
            text = sv_pct(*v.value / factor / price_ - 1.0);
            if (factor != 1.0)
                why = tr("One share of that day is %1 shares now: %2 for each of them.")
                          .arg(sv_fmt::number(factor, factor == std::floor(factor) ? 0 : 3),
                               equity_fmt::price(*v.value / factor, v.assumptions.currency));
        }
        if (auto* cell = table_->item(i, kNow)) {
            cell->setText(text);
            cell->setToolTip(why);
        }
        if (auto* cell = table_->item(i, kValue))
            cell->setToolTip(factor != 1.0 ? why : QString());
    }
}

QVector<EquitySavedValuations::SavedValuation> EquitySavedValuations::selected() const {
    QVector<SavedValuation> out;
    const auto picked = table_->selectionModel()->selectedRows();
    for (const QModelIndex& i : picked)
        if (i.row() < rows_.size())
            out.append(rows_.at(i.row()));
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.created_at != b.created_at ? a.created_at < b.created_at : a.id < b.id;
    });
    return out;
}

void EquitySavedValuations::update_buttons() {
    const auto n = table_->selectionModel()->selectedRows().size();
    save_btn_->setEnabled(!symbol_.isEmpty());
    export_btn_->setEnabled(!symbol_.isEmpty());
    load_btn_->setEnabled(n == 1);
    compare_btn_->setEnabled(n == 1 || n == 2);
    rename_btn_->setEnabled(n == 1);
    delete_btn_->setEnabled(n > 0);
}

// ── Actions ──────────────────────────────────────────────────────────────────

void EquitySavedValuations::request_load(const SavedValuation& v) {
    if (splits_state_ == Splits::Loading) {
        load_waiting_ = v.id;
        show_note(tr("Checking for share splits since then…"));
        return;
    }
    emit load_requested(v, split_factor(v));
}

bool EquitySavedValuations::ask_name(const QString& title, QString& name, QString& note) {
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto* form = new QFormLayout(&dialog);
    auto* name_edit = new QLineEdit(name, &dialog);
    auto* note_edit = new QLineEdit(note, &dialog);
    name_edit->setMinimumWidth(ui::metrics::width(320));
    name_edit->setMaxLength(80);
    note_edit->setPlaceholderText(tr("Why these assumptions (optional)"));
    form->addRow(tr("Name"), name_edit);
    form->addRow(tr("Note"), note_edit);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto* save = buttons->button(QDialogButtonBox::Save);
    const auto check = [save, name_edit]() { save->setEnabled(!name_edit->text().trimmed().isEmpty()); };
    connect(name_edit, &QLineEdit::textChanged, save, check);
    check();
    name_edit->selectAll();
    if (dialog.exec() != QDialog::Accepted)
        return false;
    name = name_edit->text().trimmed();
    note = note_edit->text().trimmed();
    return true;
}

void EquitySavedValuations::save_current() {
    SavedValuation v = current_();
    QString why;
    if (!std::isfinite(sv_model::value_per_share(v.assumptions, &why))) {
        show_note(tr("Not saved: the model has no value to keep. %1").arg(why), true);
        return;
    }
    v.name = sv_model::model_name(v.assumptions.model);
    // What is saved is what was on screen when SAVE was pressed, however long the dialog stays open.
    if (!ask_name(tr("Save This Valuation"), v.name, v.note))
        return;
    const auto r = services::equity::ValuationLibrary::instance().save(v);
    if (r.is_err()) {
        show_note(tr("The valuation could not be saved: %1").arg(QString::fromStdString(r.error())), true);
        return;
    }
    if (v.symbol == symbol_ && table_->rowCount() > 0)
        table_->selectRow(0); // the newest
}

void EquitySavedValuations::rename() {
    const auto picked = selected();
    if (picked.size() != 1)
        return;
    QString name = picked.first().name, note = picked.first().note;
    if (!ask_name(tr("Rename Valuation"), name, note))
        return;
    const auto r = services::equity::ValuationLibrary::instance().rename(picked.first(), name, note);
    if (r.is_err())
        show_note(tr("The name could not be saved: %1").arg(QString::fromStdString(r.error())), true);
}

void EquitySavedValuations::remove() {
    const auto picked = selected();
    if (picked.isEmpty())
        return;
    const QString question =
        picked.size() == 1
            ? tr("Delete the valuation \"%1\"?").arg(sv_title(picked.first()))
            : tr("Delete these %1 valuations?").arg(sv_fmt::number(static_cast<double>(picked.size()), 0));
    if (QMessageBox::question(this, tr("Delete Valuation"), question) != QMessageBox::Yes)
        return;
    for (const SavedValuation& v : picked)
        if (const auto r = services::equity::ValuationLibrary::instance().remove(v); r.is_err()) {
            show_note(tr("Not deleted: %1").arg(QString::fromStdString(r.error())), true);
            return;
        }
}

void EquitySavedValuations::export_excel() {
    auto picked = selected();
    if (picked.isEmpty()) {
        SavedValuation v = current_();
        QString why;
        if (!std::isfinite(sv_model::value_per_share(v.assumptions, &why))) {
            show_note(tr("Nothing to export: the model has no value. %1").arg(why), true);
            return;
        }
        v.created_at = QDateTime::currentSecsSinceEpoch();
        picked.append(v);
    }
    static const QRegularExpression kUnsafe(QStringLiteral("[^A-Za-z0-9._-]"));
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString file =
        QStringLiteral("%1_valuation_%2.xlsx")
            .arg(QString(symbol_).replace(kUnsafe, QStringLiteral("_")), QDate::currentDate().toString(Qt::ISODate));
    QString path = QFileDialog::getSaveFileName(this, tr("Export to Excel"), QDir(folder).filePath(file),
                                                tr("Excel workbook (*.xlsx)"));
    if (path.isEmpty())
        return;
    if (!path.endsWith(QLatin1String(".xlsx"), Qt::CaseInsensitive))
        path += QStringLiteral(".xlsx");
    services::equity::ValuationLibrary::instance().export_xlsx(path, picked, this, [this, path](const QString& error) {
        show_note(error.isEmpty() ? tr("Written to %1").arg(QDir::toNativeSeparators(path)) : error, !error.isEmpty());
    });
}

void EquitySavedValuations::compare() {
    const auto picked = selected();
    if (picked.size() == 2)
        compare_dialog(picked.first(), picked.last());
    else if (picked.size() == 1)
        compare_dialog(picked.first(), current_());
}

void EquitySavedValuations::compare_dialog(const SavedValuation& first, const SavedValuation& second) {
    // Both per share of today: a split between the two is not a change of mind.
    const double first_factor = split_factor(first), second_factor = split_factor(second);
    const auto a = sv_model::per_todays_share(first.assumptions, first_factor);
    const auto b = sv_model::per_todays_share(second.assumptions, second_factor);
    const double va = sv_model::value_per_share(a), vb = sv_model::value_per_share(b);
    const auto rows = sv_model::differences(a, b);
    const bool effects = a.model == b.model && a.currency == b.currency;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("%1: two valuations").arg(symbol_));
    auto* root = new QVBoxLayout(&dialog);
    auto* table = new QTableWidget(static_cast<int>(rows.size()) + 4, effects ? 4 : 3, &dialog);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->verticalHeader()->hide();
    table->setAccessibleName(tr("Assumptions of the two valuations"));
    QStringList headers{QString(), sv_title(first), sv_title(second)};
    if (effects)
        headers << tr("EFFECT ON THE VALUE");
    table->setHorizontalHeaderLabels(headers);
    int row = 0;
    const auto add = [&](const QString& label, const QString& x, const QString& y, const QString& effect, bool strong) {
        const QStringList texts{label, x, y, effect};
        for (int c = 0; c < table->columnCount(); ++c) {
            auto* cell = sv_cell(texts.at(c), c > 0);
            QFont f = cell->font();
            f.setBold(strong);
            cell->setFont(f);
            table->setItem(row, c, cell);
        }
        ++row;
    };
    const auto signed_price = [&](double v) {
        if (!std::isfinite(v))
            return equity_fmt::dash();
        const QString text = equity_fmt::price(v, a.currency);
        return v > 0.0 ? QString(QLatin1Char('+') + text) : text;
    };
    add(tr("Value per share"), equity_fmt::price(va, a.currency), equity_fmt::price(vb, b.currency),
        effects ? signed_price(vb - va) : QString(), true);
    add(tr("Price at the time"), equity_fmt::price(a.price, a.currency), equity_fmt::price(b.price, b.currency), {},
        false);
    add(tr("Upside"), sv_pct(va / a.price - 1.0), sv_pct(vb / b.price - 1.0), {}, false);
    add(tr("Model"), sv_model::model_name(a.model), sv_model::model_name(b.model), {}, a.model != b.model);
    for (const auto& d : rows) {
        const bool differs = !(std::isnan(d.first) && std::isnan(d.second)) && !(d.first == d.second);
        const bool moves = std::isfinite(d.effect) && std::fabs(d.effect) >= 0.005;
        add(d.label, assumption_text(d.first, d.unit, a.currency), assumption_text(d.second, d.unit, b.currency),
            moves ? signed_price(d.effect) : QString(), differs);
    }
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    root->addWidget(table, 1);

    QStringList notes;
    notes << (effects ? tr("The effect of an assumption is what the first value moves by when only that one is taken "
                           "from the second valuation. They need not add up: assumptions act on each other.")
                      : tr("Different models or currencies: the assumptions stand side by side, and no effects are "
                           "given."));
    if (!std::isfinite(first_factor) || !std::isfinite(second_factor))
        notes << tr("Whether the share was split since could not be established: the figures per share are as saved.");
    else if (first_factor != 1.0 || second_factor != 1.0)
        notes << tr("The share was split since: all figures are per share of today.");
    auto* about = new QLabel(notes.join(QLatin1Char('\n')), &dialog);
    about->setWordWrap(true);
    root->addWidget(about);
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    root->addWidget(close);
    dialog.resize(ui::metrics::width(860), ui::metrics::height(620));
    dialog.exec();
}

} // namespace fincept::screens
