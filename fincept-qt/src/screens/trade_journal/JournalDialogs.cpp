// src/screens/trade_journal/JournalDialogs.cpp
#include "screens/trade_journal/JournalDialogs.h"

#include "core/logging/Logger.h"
#include "screens/excel/SpreadsheetFile.h"
#include "services/trade_journal/TradeJournalService.h"
#include "trading/AccountManager.h"
#include "trading/BrokerRegistry.h"
#include "trading/charges/BrokeragePlans.h"
#include "ui/formatting/AmountInput.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMap>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTableView>
#include <QUuid>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <utility>

namespace fincept::screens {

using namespace journal_kit;
using namespace services::journal;
using trading::charges::BrokeragePlan;
namespace fmt = fincept::ui::formatting;

namespace {

constexpr int kMaxCsvRecords = 1'000'000;
// Where the account's id is kept behind its name; empty for a name the user typed.
constexpr int kIdRole = Qt::UserRole;
constexpr int kBrokerRole = Qt::UserRole + 1;

/// The accounts at brokers, and those that only files know.
void fill_accounts(QComboBox* box) {
    QSet<QString> known;
    for (const trading::BrokerAccount& a : trading::AccountManager::instance().list_accounts()) {
        box->addItem(a.display_name, a.account_id);
        box->setItemData(box->count() - 1, a.broker_id, kBrokerRole);
        known.insert(a.account_id);
    }
    if (const auto book = services::TradeJournalService::instance().book(services::TradeJournalService::Ledger::Live)) {
        for (const Fill& f : book->fills) {
            if (known.contains(f.account_id))
                continue;
            known.insert(f.account_id);
            box->addItem(f.account_name, f.account_id);
            box->setItemData(box->count() - 1, f.broker_id, kBrokerRole);
        }
    }
}

FillOwner chosen_owner(const QComboBox* box) {
    FillOwner owner;
    const QString name = box->currentText().simplified();
    const int at = box->findText(name, Qt::MatchFixedString);
    owner.account_name = name;
    // An account without a sign-in here, such as one that was closed: its name is all there is.
    owner.account_id = at >= 0 ? box->itemData(at, kIdRole).toString() : QStringLiteral("file:") + name.toLower();
    owner.broker_id = at >= 0 ? box->itemData(at, kBrokerRole).toString() : QString();
    const auto* broker = trading::BrokerRegistry::instance().get(owner.broker_id);
    owner.currency = broker ? broker->profile().currency : QStringLiteral("INR");
    return owner;
}

QString home_exchange(const QString& broker_id) {
    const auto* broker = trading::BrokerRegistry::instance().get(broker_id);
    return broker ? broker->profile().default_exchange : QStringLiteral("NSE");
}

QComboBox* make_combo(QWidget* parent, const QString& accessible_name, bool editable = false) {
    auto* box = new QComboBox(parent);
    box->setObjectName(QStringLiteral("tjField"));
    box->setAccessibleName(accessible_name);
    box->setEditable(editable);
    if (editable)
        box->setInsertPolicy(QComboBox::NoInsert);
    return box;
}

QComboBox* make_exchanges(QWidget* parent) {
    QComboBox* box = make_combo(parent, JournalText::tr("Exchange"), true);
    box->addItems({QStringLiteral("NSE"), QStringLiteral("BSE"), QStringLiteral("NFO"), QStringLiteral("BFO"),
                   QStringLiteral("MCX"), QStringLiteral("CDS"), QStringLiteral("NASDAQ"), QStringLiteral("NYSE"),
                   QStringLiteral("LSE"), QStringLiteral("CRYPTO")});
    return box;
}

QLineEdit* make_line(QWidget* parent, const QString& accessible_name) {
    auto* edit = new QLineEdit(parent);
    edit->setObjectName(QStringLiteral("tjField"));
    edit->setAccessibleName(accessible_name);
    return edit;
}

QVBoxLayout* dialog_layout(QDialog* dialog) {
    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(8);
    return layout;
}

QHBoxLayout* button_row(QDialog* dialog, QPushButton* primary, QPushButton* extra = nullptr) {
    auto* row = new QHBoxLayout;
    if (extra)
        row->addWidget(extra);
    row->addStretch(1);
    QPushButton* cancel = make_button(JournalText::tr("CANCEL"), {}, dialog);
    QObject::connect(cancel, &QPushButton::clicked, dialog, &QDialog::reject);
    row->addWidget(cancel);
    row->addWidget(primary);
    return row;
}

/// The number in a field; an empty one is `empty`. Nothing, and why, when it cannot be read.
std::optional<double> read_field(const QLineEdit* edit, std::optional<double> empty, QString& problem) {
    if (edit->text().trimmed().isEmpty())
        return empty;
    const fmt::AmountInput typed = fmt::read_number_input(edit->text());
    if (typed.ok() && *typed.value >= 0)
        return typed.value;
    if (problem.isEmpty())
        problem = JournalText::tr("%1: %2").arg(edit->accessibleName(),
                                                typed.ok() ? JournalText::tr("it cannot be below zero") : typed.error);
    return std::nullopt;
}

} // namespace

// ── A broker's trade history ─────────────────────────────────────────────────

namespace {
enum PreviewColumn { kWhen, kInstrument, kOn, kBuySell, kPieces, kAt, kNew, kPreviewColumns };
enum SkippedColumn { kLine, kReason, kText, kSkippedColumns };
} // namespace

JournalImportDialog::JournalImportDialog(QWidget* parent) : JournalDialog(tr("Import trade history"), parent) {
    resize(860, 640);
    settings_.source = kFromFile + QString::number(QDateTime::currentMSecsSinceEpoch());
    auto* layout = dialog_layout(this);
    layout->addWidget(make_label("tjNote", this,
                                 tr("A file from the broker's website with one row per execution, as CSV or Excel "
                                    "workbook: at Zerodha it is Console › "
                                    "Reports › Tradebook. The columns are found by their names. What the journal has "
                                    "already is not added again.")));

    auto* form = new QGridLayout;
    form->setHorizontalSpacing(8);
    form->setVerticalSpacing(6);
    file_ = make_button(tr("CHOOSE FILE…"), {}, this, true);
    path_ = make_label("tjValue", this, tr("no file chosen"));
    account_ = make_combo(this, tr("Account"), true);
    fill_accounts(account_);
    account_->setToolTip(
        tr("The account the trades belong to. Type a name for one that is not set up in the terminal."));
    dates_ = make_combo(this, tr("Order of the dates"));
    dates_->addItem(tr("As the file shows"), static_cast<int>(DateOrder::Detect));
    dates_->addItem(tr("Day first (31/12/2026)"), static_cast<int>(DateOrder::DayFirst));
    dates_->addItem(tr("Month first (12/31/2026)"), static_cast<int>(DateOrder::MonthFirst));
    exchange_ = make_exchanges(this);
    exchange_label_ = make_label("tjKey", this, tr("EXCHANGE"));
    exchange_->setToolTip(tr("The file names no exchange: all of its trades are taken to be on this one."));
    form->addWidget(file_, 0, 0);
    form->addWidget(path_, 0, 1, 1, 5);
    form->addWidget(make_label("tjKey", this, tr("ACCOUNT")), 1, 0);
    form->addWidget(account_, 1, 1);
    form->addWidget(make_label("tjKey", this, tr("DATES")), 1, 2);
    form->addWidget(dates_, 1, 3);
    form->addWidget(exchange_label_, 1, 4);
    form->addWidget(exchange_, 1, 5);
    form->setColumnStretch(1, 2);
    form->setColumnStretch(3, 1);
    form->setColumnStretch(5, 1);
    layout->addLayout(form);

    summary_ = make_label("tjValue", this);
    columns_ = make_label("tjNote", this);
    layout->addWidget(summary_);
    layout->addWidget(columns_);

    rows_.set_cell([](const Row& r, int column, int role) -> QVariant {
        const Fill& f = r.fill;
        if (role == Qt::ForegroundRole)
            return r.known ? tone_color(Tone::Dim) : QVariant();
        if (role == Qt::TextAlignmentRole)
            return QVariant::fromValue(Qt::Alignment(
                (column == kPieces || column == kAt ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter));
        if (role != Qt::DisplayRole)
            return {};
        switch (column) {
            case kWhen:
                return moment_text(f.time_ms, f.utc_offset_s, f.time_known);
            case kInstrument:
                return f.symbol;
            case kOn:
                return f.exchange;
            case kBuySell:
                return f.buy ? JournalImportDialog::tr("BUY") : JournalImportDialog::tr("SELL");
            case kPieces:
                return fmt::quantity(f.quantity);
            case kAt:
                return fmt::price(f.price, {f.currency});
            case kNew:
                return r.known ? JournalImportDialog::tr("already recorded") : JournalImportDialog::tr("new");
            default:
                return {};
        }
    });
    rows_.set_headers({tr("TIME"), tr("SYMBOL"), tr("EXCHANGE"), tr("SIDE"), tr("QUANTITY"), tr("PRICE"), QString()});
    rows_table_ = make_table(this, &rows_, {}, {20, 31, 12, 7, 12, 12, 14});
    rows_table_->setAccessibleName(tr("Executions in the file"));
    rows_table_->setSortingEnabled(false);
    layout->addWidget(rows_table_, 3);

    skipped_.set_cell([](const Skipped& s, int column, int role) -> QVariant {
        if (role != Qt::DisplayRole && role != Qt::ToolTipRole)
            return {};
        return column == kLine ? QVariant(s.line) : column == kReason ? QVariant(s.reason) : QVariant(s.text);
    });
    skipped_.set_headers({tr("LINE"), tr("NOT TAKEN BECAUSE"), tr("WHAT IT SAYS")});
    skipped_label_ = make_label("tjKey", this);
    skipped_table_ = make_table(this, &skipped_, {}, {7, 32, 60});
    skipped_table_->setAccessibleName(tr("Rows that were not taken"));
    skipped_table_->setSortingEnabled(false);
    layout->addWidget(skipped_label_);
    layout->addWidget(skipped_table_, 1);

    import_ = make_button(tr("IMPORT"), {}, this, true);
    layout->addLayout(button_row(this, import_));

    connect(file_, &QPushButton::clicked, this, &JournalImportDialog::choose_file);
    connect(account_, &QComboBox::currentTextChanged, this, [this]() {
        const QSignalBlocker quiet(exchange_);
        exchange_->setEditText(home_exchange(chosen_owner(account_).broker_id));
        understand();
    });
    connect(dates_, &QComboBox::currentIndexChanged, this, &JournalImportDialog::understand);
    connect(exchange_, &QComboBox::currentTextChanged, this, &JournalImportDialog::understand);
    connect(import_, &QPushButton::clicked, this, &JournalImportDialog::run_import);
    connect(&loading_, &QFutureWatcher<Loaded>::finished, this, [this]() {
        const Loaded loaded = loading_.result();
        sheets_ = loaded.sheets;
        set_busy(false);
        if (!loaded.problem.isEmpty()) {
            ImportPreview nothing;
            nothing.problem = loaded.problem;
            show_preview(nothing);
            return;
        }
        understand();
    });
    connect(&reading_, &QFutureWatcher<ImportPreview>::finished, this, [this]() {
        set_busy(false);
        if (std::exchange(read_again_, false))
            understand();
        else
            show_preview(reading_.result());
    });
    exchange_->setEditText(home_exchange(chosen_owner(account_).broker_id));
    for (QWidget* w : std::initializer_list<QWidget*>{exchange_, exchange_label_, skipped_label_, skipped_table_})
        w->hide();
    import_->setEnabled(false);
}

JournalImportDialog::Loaded JournalImportDialog::load(const QString& path) {
    Loaded out;
    const auto text = [](const QString& cell) { return cell.startsWith(QLatin1Char('\'')) ? cell.mid(1) : cell; };
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix != QLatin1String("xlsx") && suffix != QLatin1String("xlsm")) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            out.problem = tr("The file cannot be read: %1").arg(file.errorString());
            return out;
        }
        const CsvFile csv = read_csv(file.readAll(), kMaxCsvRecords);
        TextRows rows;
        rows.reserve(csv.records.size());
        for (const CsvRecord& record : csv.records)
            rows.append(record.fields);
        out.sheets.append(rows);
        return out;
    }
    const OpenedSpreadsheet opened = open_spreadsheet(path);
    if (opened.problem != OpenProblem::None) {
        LOG_WARN("TradeJournal",
                 logf("Trade history could not be opened", {{"path", log_path(path)}, {"detail", opened.detail}}));
        out.problem = tr("The workbook cannot be opened. Save it in Excel as CSV and import that.");
        return out;
    }
    if (opened.file.partly_loaded()) {
        out.problem = tr("The workbook is too large to be read whole. Save it in Excel as CSV and import that.");
        return out;
    }
    for (const SheetState& sheet : opened.sheets) {
        TextRows rows = sheet.cells;
        for (QVector<QString>& row : rows)
            std::transform(row.cbegin(), row.cend(), row.begin(), text);
        out.sheets.append(rows);
    }
    return out;
}

void JournalImportDialog::choose_file() {
    static QString last_folder;
    const QString path = QFileDialog::getOpenFileName(
        this, tr("Trade history of the broker"),
        last_folder.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) : last_folder,
        tr("Trade history (*.csv *.xlsx *.xlsm *.txt *.tsv);;All files (*)"));
    if (path.isEmpty())
        return;
    last_folder = QFileInfo(path).absolutePath();
    open_file(path);
}

void JournalImportDialog::open_file(const QString& path) {
    path_->setText(QFileInfo(path).fileName());
    set_busy(true);
    loading_.setFuture(QtConcurrent::run([path]() { return load(path); }));
}

void JournalImportDialog::set_busy(bool busy) {
    file_->setEnabled(!busy);
    if (busy) {
        import_->setEnabled(false);
        summary_->setText(tr("Reading the file…"));
        set_tone(summary_, Tone::Dim);
    }
}

void JournalImportDialog::understand() {
    if (sheets_.isEmpty() || loading_.isRunning())
        return;
    if (reading_.isRunning()) {
        read_again_ = true;
        return;
    }
    settings_.owner = chosen_owner(account_);
    settings_.exchange = exchange_->currentText().trimmed().toUpper();
    settings_.dates = static_cast<DateOrder>(dates_->currentData().toInt());
    const auto* broker = trading::BrokerRegistry::instance().get(settings_.owner.broker_id);
    settings_.day_first = !broker || broker->profile().region != QLatin1String("US");
    set_busy(true);
    reading_.setFuture(QtConcurrent::run([sheets = sheets_, settings = settings_]() {
        ImportPreview best = read_trade_history(sheets.first(), settings);
        for (qsizetype i = 1; i < sheets.size(); ++i) { // a workbook may begin with a summary
            ImportPreview other = read_trade_history(sheets[i], settings);
            if (other.fills.size() > best.fills.size())
                best = std::move(other);
        }
        return best;
    }));
}

void JournalImportDialog::show_preview(const ImportPreview& preview) {
    preview_ = preview;
    const NewFills found = services::TradeJournalService::instance().compare(settings_.owner.account_id, preview.fills);
    QSet<QString> fresh;
    for (const Fill& f : found.fresh)
        fresh.insert(f.key);
    QVector<Row> rows;
    rows.reserve(preview.fills.size());
    for (const Fill& f : preview.fills)
        rows.append({f, !fresh.contains(f.key)});
    rows_.clear();
    rows_.upsert(rows);
    skipped_.clear();
    skipped_.upsert(preview.skipped);
    skipped_label_->setText(tr("ROWS NOT TAKEN: %1").arg(preview.skipped.size()));
    skipped_label_->setVisible(!preview.skipped.isEmpty());
    skipped_table_->setVisible(!preview.skipped.isEmpty());

    // Asked for only where the file leaves it open.
    static const QHash<QString, const char*> kNames{{QStringLiteral("symbol"), QT_TR_NOOP("symbol")},
                                                    {QStringLiteral("side"), QT_TR_NOOP("side")},
                                                    {QStringLiteral("quantity"), QT_TR_NOOP("quantity")},
                                                    {QStringLiteral("price"), QT_TR_NOOP("price")},
                                                    {QStringLiteral("value"), QT_TR_NOOP("value")},
                                                    {QStringLiteral("date"), QT_TR_NOOP("date")},
                                                    {QStringLiteral("time"), QT_TR_NOOP("time")},
                                                    {QStringLiteral("exchange"), QT_TR_NOOP("exchange")},
                                                    {QStringLiteral("segment"), QT_TR_NOOP("segment")},
                                                    {QStringLiteral("trade number"), QT_TR_NOOP("trade number")},
                                                    {QStringLiteral("order number"), QT_TR_NOOP("order number")},
                                                    {QStringLiteral("product"), QT_TR_NOOP("product")},
                                                    {QStringLiteral("charges"), QT_TR_NOOP("charges")},
                                                    {QStringLiteral("currency"), QT_TR_NOOP("currency")},
                                                    {QStringLiteral("status"), QT_TR_NOOP("status")},
                                                    {QStringLiteral("expiry"), QT_TR_NOOP("expiry")},
                                                    {QStringLiteral("strike"), QT_TR_NOOP("strike")},
                                                    {QStringLiteral("option type"), QT_TR_NOOP("option type")},
                                                    {QStringLiteral("contract size"), QT_TR_NOOP("contract size")}};
    QStringList columns;
    bool names_exchange = false;
    for (const auto& [meaning, header] : preview.columns) {
        columns << tr("%1 = “%2”").arg(tr(kNames.value(meaning, "")), header);
        names_exchange = names_exchange || meaning == QLatin1String("exchange");
    }
    columns_->setText(columns.isEmpty() ? QString() : tr("Columns: %1").arg(columns.join(QStringLiteral(" · "))));
    exchange_->setVisible(!preview.columns.isEmpty() && !names_exchange);
    exchange_label_->setVisible(exchange_->isVisibleTo(this));

    if (!preview.problem.isEmpty()) {
        summary_->setText(preview.problem);
        set_tone(summary_, Tone::Warn);
        import_->setEnabled(false);
        return;
    }
    const Fill& first = preview.fills.first();
    const Fill& last = preview.fills.last();
    QStringList says{tr("%1 executions from %2 to %3: %4 new, %5 already recorded.")
                         .arg(preview.fills.size())
                         .arg(fmt::calendar_date(day_of(first)), fmt::calendar_date(day_of(last)))
                         .arg(found.fresh.size())
                         .arg(found.known)};
    if (preview.repeated > 0)
        says << tr("Rows that stood in the file twice: %1.").arg(preview.repeated);
    if (preview.dates_ambiguous)
        says << (preview.day_first ? tr("The dates can be read two ways: they were taken as day first. Check them.")
                                   : tr("The dates can be read two ways: they were taken as month first. Check them."));
    if (preview.without_time > 0)
        says << tr("Without a time of day: %1.").arg(preview.without_time);
    summary_->setText(says.join(QLatin1Char(' ')));
    set_tone(summary_, preview.dates_ambiguous ? Tone::Warn : Tone::None);
    import_->setEnabled(!found.fresh.isEmpty() && !settings_.owner.account_name.isEmpty());
    import_->setText(found.fresh.isEmpty() ? tr("NOTHING NEW") : tr("IMPORT %1").arg(found.fresh.size()));
}

void JournalImportDialog::run_import() {
    const auto added = services::TradeJournalService::instance().add_fills(preview_.fills);
    if (added.is_err()) {
        summary_->setText(tr("Nothing was imported: %1").arg(QString::fromStdString(added.error())));
        set_tone(summary_, Tone::Warn);
        return;
    }
    imported_ = added.value();
    accept();
}

// ── One execution by hand ────────────────────────────────────────────────────

JournalFillDialog::JournalFillDialog(const Fill& draft, bool fixed, const QString& about, QWidget* parent)
    : JournalDialog(tr("Enter an execution"), parent), fill_(draft) {
    setMinimumWidth(460);
    auto* layout = dialog_layout(this);
    layout->addWidget(make_label("tjNote", this, about));

    account_ = make_combo(this, tr("Account"), true);
    fill_accounts(account_);
    symbol_ = make_line(this, tr("Symbol"));
    exchange_ = make_exchanges(this);
    product_ = make_combo(this, tr("Product"));
    product_->addItem(tr("not known"), QString());
    for (const auto p : {trading::ProductType::Delivery, trading::ProductType::Intraday, trading::ProductType::Margin,
                         trading::ProductType::MTF})
        product_->addItem(product_text(p), QString::fromLatin1(trading::product_to_broker_str(p)));
    side_ = make_combo(this, tr("Side"));
    side_->addItem(tr("Bought"), true);
    side_->addItem(tr("Sold"), false);
    quantity_ = make_line(this, tr("Quantity"));
    price_ = make_line(this, tr("Price"));
    time_ = new QDateTimeEdit(this);
    time_->setObjectName(QStringLiteral("tjField"));
    time_->setAccessibleName(tr("Date and time"));
    time_->setCalendarPopup(true);
    time_->setTimeZone(QTimeZone::utc()); // a wall clock: which one, the exchange says
    day_only_ = new QCheckBox(tr("only the day is known"), this);
    charges_ = make_line(this, tr("Charges"));
    charges_->setPlaceholderText(tr("empty = estimated"));
    message_ = make_label("tjNote", this);
    set_tone(message_, Tone::Warn);

    if (!draft.account_id.isEmpty()) {
        if (account_->findData(draft.account_id, kIdRole) < 0) {
            account_->addItem(draft.account_name, draft.account_id);
            account_->setItemData(account_->count() - 1, draft.broker_id, kBrokerRole);
        }
        account_->setCurrentIndex(account_->findData(draft.account_id, kIdRole));
    }
    symbol_->setText(draft.symbol);
    exchange_->setEditText(draft.exchange.isEmpty() ? home_exchange(chosen_owner(account_).broker_id) : draft.exchange);
    product_->setCurrentIndex(std::max(0, product_->findData(draft.product)));
    side_->setCurrentIndex(draft.buy ? 0 : 1);
    if (draft.quantity > 0)
        quantity_->setText(fmt::amount_input_text(draft.quantity));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 at = draft.time_ms > 0 ? draft.time_ms : now;
    const int offset = draft.time_ms > 0 ? draft.utc_offset_s : clock_offset_s(exchange_->currentText(), now, 19800);
    time_->setDateTime(QDateTime::fromMSecsSinceEpoch(at + qint64(offset) * 1000, QTimeZone::utc()));
    day_only_->setChecked(!draft.time_known);
    for (QWidget* w : std::initializer_list<QWidget*>{account_, symbol_, exchange_, side_})
        w->setEnabled(!fixed);

    auto* form = new QFormLayout;
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(6);
    const auto row = [&](const QString& name, QWidget* field) { form->addRow(make_label("tjKey", this, name), field); };
    row(tr("ACCOUNT"), account_);
    row(tr("SYMBOL"), symbol_);
    row(tr("EXCHANGE"), exchange_);
    row(tr("PRODUCT"), product_);
    row(tr("SIDE"), side_);
    row(tr("QUANTITY"), quantity_);
    row(tr("PRICE"), price_);
    row(tr("WHEN"), time_);
    row({}, day_only_);
    row(tr("CHARGES"), charges_);
    if (draft.source == kAtExpiry) {
        form->setRowVisible(charges_, false);
        form->setRowVisible(product_, false);
    }
    layout->addLayout(form);
    layout->addWidget(message_);
    save_ = make_button(tr("ADD"), {}, this, true);
    layout->addLayout(button_row(this, save_));

    for (QLineEdit* edit : {symbol_, quantity_, price_, charges_})
        connect(edit, &QLineEdit::textChanged, this, &JournalFillDialog::review);
    connect(account_, &QComboBox::currentTextChanged, this, &JournalFillDialog::review);
    connect(exchange_, &QComboBox::currentTextChanged, this, &JournalFillDialog::review);
    const auto show_format = [this]() {
        const QString day = QLocale().dateFormat(QLocale::ShortFormat);
        time_->setDisplayFormat(day_only_->isChecked() ? day : day + QStringLiteral(" HH:mm"));
    };
    connect(day_only_, &QCheckBox::toggled, this, show_format);
    show_format();
    connect(save_, &QPushButton::clicked, this, &JournalFillDialog::save);
    review();
}

void JournalFillDialog::review() {
    QString problem;
    const auto quantity = read_field(quantity_, std::nullopt, problem);
    const auto price = read_field(price_, std::nullopt, problem);
    const auto charges = read_field(charges_, -1.0, problem);
    const bool complete = !symbol_->text().trimmed().isEmpty() && !account_->currentText().trimmed().isEmpty() &&
                          !exchange_->currentText().trimmed().isEmpty() && quantity && *quantity > 0 && price &&
                          charges;
    fill_.quantity = quantity.value_or(0);
    fill_.price = price.value_or(0);
    fill_.charges = charges && *charges >= 0 ? charges : std::nullopt;
    message_->setText(problem);
    message_->setVisible(!problem.isEmpty());
    save_->setEnabled(complete && problem.isEmpty());
}

void JournalFillDialog::save() {
    review();
    if (!save_->isEnabled())
        return;
    const FillOwner owner = chosen_owner(account_);
    fill_.account_id = owner.account_id;
    fill_.account_name = owner.account_name;
    fill_.broker_id = owner.broker_id;
    fill_.symbol = symbol_->text().trimmed().toUpper();
    fill_.exchange = exchange_->currentText().trimmed().toUpper();
    fill_.product = product_->currentData().toString();
    fill_.buy = side_->currentData().toBool();
    const qint64 wall = time_->dateTime().toMSecsSinceEpoch();
    fill_.utc_offset_s = clock_offset_s(fill_.exchange, wall, 19800);
    fill_.time_ms = wall - qint64(fill_.utc_offset_s) * 1000;
    fill_.time_known = !day_only_->isChecked();
    if (fill_.source != kAtExpiry)
        fill_.source = kByHand;
    fill_.fill_id = QStringLiteral("hand-") + QUuid::createUuid().toString(QUuid::Id128).left(12);
    fill_.order_id.clear();
    fill_.currency.clear();
    complete_money(fill_, owner.currency, 0);
    if (fill_.time_ms > QDateTime::currentMSecsSinceEpoch() + 60'000) {
        message_->setText(tr("That is in the future."));
        message_->show();
        return;
    }
    QVector<Fill> one{fill_};
    assign_keys(one);
    const auto added = services::TradeJournalService::instance().add_fills(one);
    if (added.is_err() || added.value() == 0) {
        message_->setText(added.is_err() ? tr("It could not be saved: %1").arg(QString::fromStdString(added.error()))
                                         : tr("The journal has this execution already."));
        message_->show();
        return;
    }
    accept();
}

// ── The size of a contract ───────────────────────────────────────────────────

JournalSizeDialog::JournalSizeDialog(const Trade& trade, QWidget* parent) : JournalDialog(tr("Contract size"), parent) {
    setMinimumWidth(420);
    const QString underlying = underlying_of(trade.symbol);
    auto* layout = dialog_layout(this);
    QString about = tr("What is one point of price worth for one unit of the quantity? The journal multiplies with it "
                       "for all contracts on %1 in this account.")
                        .arg(underlying);
    const auto lot = trading::charges::point_value(trade.exchange, trade.symbol, 1);
    if (lot)
        about += QLatin1Char(' ') + tr("One lot of %1 gains %2 when the price rises by one. That is the number if a "
                                       "quantity of 1 means one lot.")
                                        .arg(underlying, fmt::money(*lot, trade.currency));
    const double now = trade.multiplier > 0 ? trade.multiplier : lot.value_or(0);
    layout->addWidget(make_label("tjNote", this, about));
    auto* value = make_line(this, tr("Value of one point"));
    if (now > 0)
        value->setText(fmt::amount_input_text(now));
    auto* example = make_label("tjValue", this);
    layout->addWidget(value);
    layout->addWidget(example);
    auto* message = make_label("tjNote", this);
    set_tone(message, Tone::Warn);
    layout->addWidget(message);
    auto* save = make_button(tr("USE THIS SIZE"), {}, this, true);
    layout->addLayout(button_row(this, save));

    const auto review = [=]() {
        QString problem;
        const auto size = read_field(value, std::nullopt, problem);
        message->setText(problem);
        message->setVisible(!problem.isEmpty());
        save->setEnabled(size && *size > 0);
        const double moved = (trade.avg_exit - trade.avg_entry) * (trade.is_long ? 1 : -1);
        const bool shown = size && *size > 0 && std::isfinite(moved);
        example->setVisible(shown);
        if (shown)
            example->setText(JournalSizeDialog::tr("This trade then made %1 before charges.")
                                 .arg(result_text(moved * trade.exit_quantity * *size, trade.currency)));
    };
    connect(value, &QLineEdit::textChanged, this, review);
    connect(save, &QPushButton::clicked, this, [this, value, message, trade, underlying]() {
        QString problem;
        const auto size = read_field(value, std::nullopt, problem);
        if (!size || !(*size > 0))
            return;
        const auto done = services::TradeJournalService::instance().set_contract_size(trade.account_id, trade.exchange,
                                                                                      underlying, *size);
        if (done.is_ok()) {
            accept();
            return;
        }
        message->setText(tr("It could not be saved: %1").arg(QString::fromStdString(done.error())));
        message->show();
    });
    review();
}

// ── What a broker takes ──────────────────────────────────────────────────────

namespace {
struct PlanField {
    const char* name;
    const char* hint;
    double BrokeragePlan::*value;
    bool india;
};
constexpr PlanField kPlanFields[] = {
    {QT_TRANSLATE_NOOP("TradeJournal", "Percent of the value"),
     QT_TRANSLATE_NOOP("TradeJournal", "0.03 = three hundredths of a percent. In India: intraday shares and futures"),
     &BrokeragePlan::percent, false},
    {QT_TRANSLATE_NOOP("TradeJournal", "At most per order"),
     QT_TRANSLATE_NOOP("TradeJournal", "The cap on that percentage; 0 = no cap"), &BrokeragePlan::max_per_order, false},
    {QT_TRANSLATE_NOOP("TradeJournal", "Options, per order"),
     QT_TRANSLATE_NOOP("TradeJournal", "A flat fee for each option order"), &BrokeragePlan::per_option_order, true},
    {QT_TRANSLATE_NOOP("TradeJournal", "Delivery, percent of the value"),
     QT_TRANSLATE_NOOP("TradeJournal", "Shares that are held overnight"), &BrokeragePlan::delivery_percent, true},
    {QT_TRANSLATE_NOOP("TradeJournal", "Delivery sale, per share name and day"),
     QT_TRANSLATE_NOOP("TradeJournal", "The depository's charge when shares leave the account, tax included"),
     &BrokeragePlan::per_delivery_sale, true},
    {QT_TRANSLATE_NOOP("TradeJournal", "Per order"),
     QT_TRANSLATE_NOOP("TradeJournal", "A flat fee for every order, on top"), &BrokeragePlan::per_order, false},
    {QT_TRANSLATE_NOOP("TradeJournal", "Per share or contract"), QT_TRANSLATE_NOOP("TradeJournal", "For example 0.005"),
     &BrokeragePlan::per_unit, false},
    {QT_TRANSLATE_NOOP("TradeJournal", "At least per order"),
     QT_TRANSLATE_NOOP("TradeJournal", "The minimum brokerage"), &BrokeragePlan::min_per_order, false},
};
} // namespace

JournalPlanDialog::JournalPlanDialog(const QString& broker_id, QWidget* parent)
    : JournalDialog(tr("Brokerage"), parent) {
    setMinimumWidth(520);
    auto* layout = dialog_layout(this);
    broker_ = make_combo(this, tr("Broker"));
    QSet<QString> listed;
    for (const trading::BrokerAccount& a : trading::AccountManager::instance().list_accounts())
        listed.insert(a.broker_id);
    if (const auto book = services::TradeJournalService::instance().book(services::TradeJournalService::Ledger::Live)) {
        for (const Fill& f : book->fills)
            listed.insert(f.broker_id);
    }
    QMap<QString, QString> names;
    for (const QString& id : std::as_const(listed)) {
        const auto* broker = trading::BrokerRegistry::instance().get(id);
        names.insert(broker         ? broker->profile().display_name
                     : id.isEmpty() ? tr("Accounts that are not set up here")
                                    : id,
                     id);
    }
    if (names.isEmpty())
        names.insert(tr("Accounts that are not set up here"), QString());
    for (auto it = names.cbegin(); it != names.cend(); ++it)
        broker_->addItem(it.key(), it.value());
    broker_->setCurrentIndex(std::max(0, broker_->findData(broker_id)));
    layout->addWidget(broker_);
    about_ = make_label("tjNote", this);
    layout->addWidget(about_);
    auto* form = new QFormLayout;
    form->setHorizontalSpacing(10);
    for (const PlanField& f : kPlanFields) {
        const QString name = QCoreApplication::translate("TradeJournal", f.name);
        QLineEdit* edit = make_line(this, name);
        edit->setToolTip(QCoreApplication::translate("TradeJournal", f.hint));
        QLabel* label = make_label("tjKey", this, name);
        label->setToolTip(edit->toolTip());
        form->addRow(label, edit);
        fields_.append(edit);
        names_.append(label);
    }
    layout->addLayout(form);
    message_ = make_label("tjNote", this);
    set_tone(message_, Tone::Warn);
    layout->addWidget(message_);
    usual_ = make_button(tr("BACK TO THE USUAL"), tr("Forget what was entered for this broker"), this);
    auto* save_button = make_button(tr("SAVE"), {}, this, true);
    layout->addLayout(button_row(this, save_button, usual_));
    connect(broker_, &QComboBox::currentIndexChanged, this, &JournalPlanDialog::show_plan);
    connect(save_button, &QPushButton::clicked, this, &JournalPlanDialog::save);
    connect(usual_, &QPushButton::clicked, this, [this]() {
        if (trading::charges::save_brokerage_plan(broker_->currentData().toString(), std::nullopt).is_ok()) {
            services::TradeJournalService::instance().brokerage_changed();
            show_plan();
        }
    });
    show_plan();
}

void JournalPlanDialog::show_plan() {
    const QString id = broker_->currentData().toString();
    const auto* broker = trading::BrokerRegistry::instance().get(id);
    const bool india = !broker || broker->profile().region == QLatin1String("IN");
    const auto own = trading::charges::own_brokerage_plan(id);
    const BrokeragePlan plan = own ? *own : india ? trading::charges::indian_plan() : BrokeragePlan{};
    for (int i = 0; i < fields_.size(); ++i) {
        const double v = plan.*kPlanFields[i].value;
        fields_[i]->setText(v > 0 ? fmt::amount_input_text(v) : QString());
        fields_[i]->setVisible(india || !kPlanFields[i].india);
        names_[i]->setVisible(fields_[i]->isVisibleTo(this));
    }
    usual_->setEnabled(own.has_value());
    about_->setText(
        india ? tr("What the broker takes for itself, before tax. Transaction tax, exchange and SEBI fees, stamp duty "
                   "and GST are added with the rates of each trade's day (table checked on %1). Costs that a broker or "
                   "a file reports are used as they are.")
                    .arg(fmt::calendar_date(trading::charges::rates_checked()))
              : tr("What the broker takes for itself, in the currency of the trade. It is used where the broker does "
                   "not report the costs. If it takes nothing, leave the fields empty and save."));
    message_->setText(own ? QString()
                      : india
                          ? tr("Nothing was entered for this broker: these are the fees most discount brokers take.")
                          : tr("Nothing was entered for this broker: what its trades cost is shown as not known."));
    message_->setVisible(!own);
}

void JournalPlanDialog::save() {
    BrokeragePlan plan;
    QString problem;
    for (int i = 0; i < fields_.size(); ++i) {
        const auto v = read_field(fields_[i], 0.0, problem);
        if (fields_[i]->isVisibleTo(this))
            plan.*kPlanFields[i].value = v.value_or(0);
    }
    if (problem.isEmpty() && (plan.percent > 5 || plan.delivery_percent > 5))
        problem = tr("More than 5 percent of the value? Enter 0.03 for three hundredths of a percent.");
    if (problem.isEmpty()) {
        const auto saved = trading::charges::save_brokerage_plan(broker_->currentData().toString(), plan);
        if (saved.is_ok()) {
            services::TradeJournalService::instance().brokerage_changed();
            accept();
            return;
        }
        problem = tr("It could not be saved: %1").arg(QString::fromStdString(saved.error()));
    }
    message_->setText(problem);
    message_->show();
}

} // namespace fincept::screens
