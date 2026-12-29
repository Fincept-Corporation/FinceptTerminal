// src/screens/equity_research/EquityFilingReader.cpp
#include "screens/equity_research/EquityFilingReader.h"

#include "screens/equity_research/EquityResearchUi.h"
#include "services/equity/SecFilingsService.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QCheckBox>
#include <QDate>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStringList>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace fincept::screens {

namespace {

constexpr int kPartChars = 50000; ///< text laid out at once in the comparison (the reader's parts come cut)
constexpr int kMarkedHits = 2000; ///< matches marked in one item
constexpr int kFindDelayMs = 250;

QString count_text(qsizetype n) {
    return ui::formatting::number(static_cast<double>(n), 0);
}

/// "31 Oct 2025" of an ISO date; the text itself when it is none.
QString day_text(const QJsonObject& filing, const char* field) {
    const QString iso = filing.value(QLatin1String(field)).toString();
    const QDate d = QDate::fromString(iso, Qt::ISODate);
    return d.isValid() ? ui::formatting::calendar_date(d) : iso;
}

/// "10-K for 27 Sep 2025, filed 31 Oct 2025"
QString filing_text(const QJsonObject& filing) {
    const QString form = filing.value(QLatin1String("form")).toString();
    const QString period = day_text(filing, "period"), filed = day_text(filing, "filed");
    return period.isEmpty() ? EquityFilingReader::tr("%1 filed %2").arg(form, filed)
                            : EquityFilingReader::tr("%1 for %2, filed %3").arg(form, period, filed);
}

QString joined(const QJsonArray& cells) {
    QStringList out;
    for (const QJsonValue& c : cells)
        out << c.toString();
    return out.join(QLatin1Char('\n')); // the search does not look across cells, nor does the text view
}

} // namespace

bool EquityFilingReader::can_read(const QString& url) {
    const QString u = url.toLower();
    return u.startsWith(QLatin1String("https://www.sec.gov/archives/")) && !u.contains(QLatin1String("-index.htm")) &&
           (u.endsWith(QLatin1String(".htm")) || u.endsWith(QLatin1String(".html")) ||
            u.endsWith(QLatin1String(".txt")));
}

EquityFilingReader::EquityFilingReader(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("filingReader"));
    er_ui::apply_style(this, []() { return er_ui::stylesheet(); }); // the mode switch and the status line
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    auto* bar = new QHBoxLayout;
    bar->setSpacing(8);
    back_btn_ = new QPushButton(this);
    back_btn_->setObjectName(QStringLiteral("filingsBtn"));
    title_lbl_ = new QLabel(this);
    title_lbl_->setObjectName(QStringLiteral("filingsPanelTitle"));
    title_lbl_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    mode_ = new er_ui::Segmented(this);
    mode_->add(QStringLiteral("read"), QString());
    mode_->add(QStringLiteral("compare"), QString());
    find_ = new QLineEdit(this);
    find_->setObjectName(QStringLiteral("filingFind"));
    find_->setClearButtonEnabled(true);
    find_->setFixedWidth(220);
    prev_btn_ = new QToolButton(this);
    prev_btn_->setText(QString(QChar(0x25B2)));
    next_btn_ = new QToolButton(this);
    next_btn_->setText(QString(QChar(0x25BC)));
    hits_lbl_ = new QLabel(this);
    hits_lbl_->setObjectName(QStringLiteral("filingsNote"));
    web_btn_ = new QPushButton(this);
    web_btn_->setObjectName(QStringLiteral("filingsBtn"));
    bar->addWidget(back_btn_);
    bar->addWidget(title_lbl_, 1);
    bar->addWidget(mode_);
    bar->addWidget(find_);
    bar->addWidget(prev_btn_);
    bar->addWidget(next_btn_);
    bar->addWidget(hits_lbl_);
    bar->addWidget(web_btn_);
    root->addLayout(bar);

    auto* basis = new QHBoxLayout;
    basis_lbl_ = new QLabel(this);
    basis_lbl_->setObjectName(QStringLiteral("filingsNote"));
    basis_lbl_->setTextFormat(Qt::RichText);
    basis_lbl_->setWordWrap(true);
    figures_box_ = new QCheckBox(this);
    figures_box_->setChecked(true);
    basis->addWidget(basis_lbl_, 1);
    basis->addWidget(figures_box_);
    root->addLayout(basis);

    status_ = new er_ui::StatusStrip(this);
    root->addWidget(status_);

    splitter_ = new QSplitter(Qt::Horizontal, this);
    splitter_->setChildrenCollapsible(false);
    list_ = new QListWidget(splitter_);
    list_->setObjectName(QStringLiteral("filingItems"));
    list_->setTextElideMode(Qt::ElideRight);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    text_ = new QTextBrowser(splitter_);
    text_->setObjectName(QStringLiteral("filingText"));
    text_->setOpenLinks(false);
    splitter_->addWidget(list_);
    splitter_->addWidget(text_);
    splitter_->setStretchFactor(0, 0);
    splitter_->setStretchFactor(1, 1);
    splitter_->setSizes({330, 900});
    root->addWidget(splitter_, 1);

    find_timer_ = new QTimer(this);
    find_timer_->setSingleShot(true);
    find_timer_->setInterval(kFindDelayMs);

    connect(back_btn_, &QPushButton::clicked, this, &EquityFilingReader::closed);
    connect(web_btn_, &QPushButton::clicked, this,
            [this]() { emit link_requested(filing_.value(QLatin1String("url")).toString()); });
    connect(mode_, &er_ui::Segmented::changed, this, [this](const QString&) { load(); });
    connect(figures_box_, &QCheckBox::toggled, this, &EquityFilingReader::rebuild);
    connect(status_, &er_ui::StatusStrip::retry_requested, this, &EquityFilingReader::load);
    connect(list_, &QListWidget::currentRowChanged, this, &EquityFilingReader::show_entry);
    connect(find_, &QLineEdit::textChanged, find_timer_, qOverload<>(&QTimer::start));
    connect(find_timer_, &QTimer::timeout, this, &EquityFilingReader::search);
    connect(find_, &QLineEdit::returnPressed, this, [this]() {
        if (find_timer_->isActive()) {
            find_timer_->stop();
            search();
        }
        step(+1);
    });
    connect(prev_btn_, &QToolButton::clicked, this, [this]() { step(-1); });
    connect(next_btn_, &QToolButton::clicked, this, [this]() { step(+1); });
    auto* find_key = new QShortcut(QKeySequence::Find, this);
    find_key->setContext(Qt::WidgetWithChildrenShortcut);
    connect(find_key, &QShortcut::activated, this, [this]() {
        find_->setFocus();
        find_->selectAll();
    });

    auto& svc = services::equity::SecFilingsService::instance();
    connect(&svc, &services::equity::SecFilingsService::document_ready, this, &EquityFilingReader::on_ready);
    connect(&svc, &services::equity::SecFilingsService::document_failed, this, &EquityFilingReader::on_failed);
    retranslate();
}

void EquityFilingReader::changeEvent(QEvent* e) {
    QWidget::changeEvent(e);
    if (e->type() == QEvent::LanguageChange)
        retranslate();
}

void EquityFilingReader::retranslate() {
    back_btn_->setText(tr("BACK TO THE LIST"));
    web_btn_->setText(tr("OPEN ON SEC.GOV"));
    mode_->set_text(QStringLiteral("read"), tr("READ"), tr("The text of the filing, item by item"));
    mode_->set_text(QStringLiteral("compare"), tr("CHANGES IN A YEAR"),
                    tr("What this report says that last year's did not, and what it no longer says"));
    find_->setPlaceholderText(tr("Search the filing"));
    find_->setAccessibleName(tr("Search the filing"));
    prev_btn_->setToolTip(tr("Previous match"));
    prev_btn_->setAccessibleName(tr("Previous match"));
    next_btn_->setToolTip(tr("Next match (Enter)"));
    next_btn_->setAccessibleName(tr("Next match"));
    list_->setAccessibleName(tr("Items of the filing"));
    text_->setAccessibleName(tr("Text of the item"));
    figures_box_->setText(tr("Hide changes in figures and dates only"));
    if (!filing_.isEmpty()) {
        title_lbl_->setText(tr("%1  ·  %2").arg(symbol_, filing_text(filing_)));
        load();
    }
}

bool EquityFilingReader::comparing() const {
    return mode_->current() == QLatin1String("compare");
}

void EquityFilingReader::open(const QString& symbol, const QJsonObject& filing, const QJsonObject& before,
                              bool compare) {
    symbol_ = symbol;
    filing_ = filing;
    before_ = before;
    shown_id_.clear();
    mode_->set_enabled(QStringLiteral("compare"), !before.isEmpty());
    mode_->set_current(compare && !before.isEmpty() ? QStringLiteral("compare") : QStringLiteral("read"));
    {
        const QSignalBlocker block(find_);
        find_->clear();
    }
    title_lbl_->setText(tr("%1  ·  %2").arg(symbol_, filing_text(filing_)));
    title_lbl_->setToolTip(title_lbl_->text());
    load();
}

// ── Loading ──────────────────────────────────────────────────────────────────

void EquityFilingReader::load() {
    if (filing_.isEmpty())
        return;
    const bool compare = comparing();
    basis_lbl_->setVisible(compare);
    figures_box_->setVisible(compare);
    if (compare)
        basis_lbl_->setText(
            tr("Compared with the %1. %2 = new, %3 = no longer there. Tables are not compared: their figures change "
               "with every report.")
                .arg(filing_text(before_).toHtmlEscaped(),
                     QStringLiteral("<u style=\"color:%1\">%2</u>").arg(ui::colors::POSITIVE(), tr("underlined")),
                     QStringLiteral("<s style=\"color:%1\">%2</s>").arg(ui::colors::NEGATIVE(), tr("struck through"))));
    data_ = {};
    entries_.clear();
    list_->clear();
    text_->clear();
    update_hits_label();
    status_->show_loading(compare ? tr("Reading both reports from the SEC and comparing them…")
                                  : tr("Reading the filing from the SEC…"));
    wanted_key_ = services::equity::SecFilingsService::instance().read_document(
        filing_.value(QLatin1String("url")).toString(), filing_.value(QLatin1String("form")).toString(),
        compare ? before_.value(QLatin1String("url")).toString() : QString());
}

void EquityFilingReader::on_failed(const QString& key, const QString& error) {
    if (key == wanted_key_)
        status_->show_error(tr("The filing could not be read: %1").arg(error), error);
}

void EquityFilingReader::on_ready(const QString& key, const QJsonObject& data) {
    if (key != wanted_key_)
        return;
    data_ = data;
    status_->clear();
    rebuild();
}

void EquityFilingReader::rebuild() {
    if (data_.isEmpty())
        return;
    entries_ = comparing() ? compare_entries(data_) : read_entries(data_);
    {
        const QSignalBlocker block(list_);
        list_->clear();
    }
    fill_list();
    // The item that was on show, else the first with something to say.
    int row = -1;
    for (int i = 0; i < entries_.size() && row < 0; ++i)
        if (!shown_id_.isEmpty() && entries_[i].id == shown_id_)
            row = i;
    for (int i = 0; i < entries_.size() && row < 0; ++i)
        if (entries_[i].id != QLatin1String("cover") && !entries_[i].plain.isEmpty())
            row = i;
    list_->setCurrentRow(std::max(row, 0));
    if (!find_->text().trimmed().isEmpty())
        search();
}

QVector<EquityFilingReader::Entry> EquityFilingReader::read_entries(const QJsonObject& data) const {
    QVector<Entry> out;
    for (const QJsonValue& v : data.value(QLatin1String("sections")).toArray()) {
        const QJsonObject s = v.toObject();
        Entry e;
        e.id = s.value(QLatin1String("id")).toString();
        const QString item = s.value(QLatin1String("item")).toString(),
                      title = s.value(QLatin1String("title")).toString();
        e.label = e.id == QLatin1String("cover") ? tr("Cover page")
                  : e.id.isEmpty()               ? tr("Whole document")
                  : title.isEmpty()              ? item
                                                 : tr("%1. %2").arg(item, title);
        const int part = s.value(QLatin1String("part")).toInt(1), parts = s.value(QLatin1String("parts")).toInt(1);
        if (parts > 1) {
            const QString heading = s.value(QLatin1String("heading")).toString();
            e.label = heading.isEmpty() || part == 1 ? tr("%1 (%2 of %3)").arg(e.label).arg(part).arg(parts)
                                                     : tr("    %1 (%2 of %3)").arg(heading).arg(part).arg(parts);
        }
        e.content = s.value(QLatin1String("blocks")).toArray();
        QStringList plain;
        for (const QJsonValue& b : std::as_const(e.content)) {
            const QJsonValue body = b.toArray().at(1);
            if (body.isArray())
                for (const QJsonValue& cells : body.toArray())
                    plain << joined(cells.toArray());
            else
                plain << body.toString();
        }
        e.plain = plain.join(QLatin1Char('\n'));
        out.append(e);
    }
    return out;
}

QVector<EquityFilingReader::Entry> EquityFilingReader::compare_entries(const QJsonObject& data) const {
    QVector<Entry> out;
    for (const QJsonValue& v : data.value(QLatin1String("sections")).toArray()) {
        const QJsonObject s = v.toObject();
        const auto number = [&s](const char* key) { return s.value(QLatin1String(key)).toInt(); };
        const QString id = s.value(QLatin1String("id")).toString(), item = s.value(QLatin1String("item")).toString(),
                      title = s.value(QLatin1String("title")).toString(),
                      state = s.value(QLatin1String("state")).toString();
        const QString label = id == QLatin1String("cover") ? tr("Cover page")
                              : id.isEmpty()               ? tr("Whole document")
                              : title.isEmpty()            ? item
                                                           : tr("%1. %2").arg(item, title);
        QStringList counts;
        if (number("added") > 0)
            counts << tr("%1 new").arg(count_text(number("added")));
        if (number("removed") > 0)
            counts << tr("%1 gone").arg(count_text(number("removed")));
        if (number("changed") > 0)
            counts << tr("%1 reworded").arg(count_text(number("changed")));
        // Cut into parts that lay out quickly.
        QVector<Entry> parts(1);
        qsizetype size = 0;
        QStringList plain;
        const auto finish = [&parts, &plain]() {
            parts.last().plain = std::exchange(plain, {}).join(QLatin1Char('\n'));
        };
        for (const QJsonValue& op : s.value(QLatin1String("ops")).toArray()) {
            const bool hidden = figures_box_->isChecked() && op.toArray().at(0).toString() == QLatin1String("#");
            if (size >= kPartChars) {
                finish();
                parts.append(Entry{});
                size = 0;
            }
            parts.last().content.append(op);
            const QJsonValue body = op.toArray().at(1);
            QString text = body.toString();
            for (const QJsonValue& change : body.toArray())
                text += change.toArray().at(1).toString();
            if (hidden || text.isEmpty())
                continue;
            size += text.size();
            plain << text;
        }
        finish();
        for (int i = 0; i < parts.size(); ++i) {
            Entry& e = parts[i];
            e.id = id;
            e.label = parts.size() > 1 ? tr("%1 (%2 of %3)").arg(label).arg(i + 1).arg(parts.size()) : label;
            e.fresh = state == QLatin1String("new");
            e.gone = state == QLatin1String("gone");
            e.unchanged = counts.isEmpty();
            e.note = i > 0              ? QString()
                     : e.fresh          ? tr("new item")
                     : e.gone           ? tr("no longer there")
                     : counts.isEmpty() ? (number("figures") > 0 ? tr("figures only") : tr("no change"))
                                        : counts.join(QStringLiteral(", "));
            out.append(e);
        }
    }
    return out;
}

// ── The list and the text ────────────────────────────────────────────────────

void EquityFilingReader::fill_list() {
    const int keep = list_->currentRow();
    const bool finding = !find_->text().trimmed().isEmpty();
    const QSignalBlocker block(list_);
    if (list_->count() != entries_.size()) {
        list_->clear();
        for (int i = 0; i < entries_.size(); ++i)
            list_->addItem(QString());
    }
    for (int i = 0; i < entries_.size(); ++i) {
        const Entry& e = entries_[i];
        QListWidgetItem* it = list_->item(i);
        QString text = e.label;
        if (finding && e.hits > 0)
            text = tr("%1  [%2]").arg(count_text(e.hits), text); // first, so a long title cannot push it out
        if (!e.note.isEmpty())
            text += QStringLiteral("\n    ") + e.note;
        it->setText(text);
        it->setToolTip(e.note.isEmpty() ? e.label : e.label + QLatin1Char('\n') + e.note);
        const bool quiet = finding ? e.hits == 0 : e.plain.isEmpty() || e.unchanged;
        it->setForeground(QColor(quiet ? ui::colors::TEXT_TERTIARY() : ui::colors::TEXT_PRIMARY()));
    }
    if (keep >= 0 && keep < list_->count())
        list_->setCurrentRow(keep);
}

QString EquityFilingReader::blocks_html(const QJsonArray& blocks) const {
    QString html;
    for (const QJsonValue& v : blocks) {
        const QJsonArray block = v.toArray();
        const QString kind = block.at(0).toString();
        if (kind == QLatin1String("t")) {
            const QJsonArray rows = block.at(1).toArray();
            qsizetype columns = 1;
            for (const QJsonValue& r : rows)
                columns = std::max(columns, r.toArray().size());
            html += QStringLiteral("<table cellspacing=\"0\" cellpadding=\"3\" style=\"margin:8px 0\">");
            for (const QJsonValue& r : rows) {
                const QJsonArray cells = r.toArray();
                html += QStringLiteral("<tr>");
                // The label stands left; the figures line up from the right, as in the filing.
                const bool labelled = cells.size() > 1 || columns == 1;
                qsizetype next = 0;
                html += QStringLiteral("<td>%1</td>")
                            .arg(labelled ? cells.at(next++).toString().toHtmlEscaped() : QString());
                for (qsizetype blank = columns - 1 - (cells.size() - next); blank > 0; --blank)
                    html += QStringLiteral("<td></td>");
                for (; next < cells.size(); ++next)
                    html += QStringLiteral("<td align=\"right\">&nbsp;&nbsp;%1</td>")
                                .arg(cells.at(next).toString().toHtmlEscaped());
                html += QStringLiteral("</tr>");
            }
            html += QStringLiteral("</table>");
            continue;
        }
        const QString text = block.at(1).toString().toHtmlEscaped();
        html += kind == QLatin1String("h") ? QStringLiteral("<p style=\"margin:14px 0 4px 0\"><b>%1</b></p>").arg(text)
                                           : QStringLiteral("<p style=\"margin:6px 0\">%1</p>").arg(text);
    }
    return html;
}

QString EquityFilingReader::changes_html(const Entry& entry) const {
    const QString added = QStringLiteral("<u style=\"color:%1\">%2</u>").arg(ui::colors::POSITIVE());
    const QString removed = QStringLiteral("<s style=\"color:%1\">%2</s>").arg(ui::colors::NEGATIVE());
    const QString quiet =
        QStringLiteral("<p style=\"margin:8px 0; color:%1\"><i>%2</i></p>").arg(ui::colors::TEXT_TERTIARY());
    const QString paragraph = QStringLiteral("<p style=\"margin:8px 0\">%1</p>");
    const bool hide_figures = figures_box_->isChecked();
    QString html;
    if (entry.fresh)
        html += quiet.arg(tr("This item is not in the earlier report."));
    if (entry.gone)
        html += quiet.arg(tr("This item is only in the earlier report."));
    qsizetype same = 0, figures = 0;
    const auto tell_quiet = [&]() {
        if (same > 0)
            html += quiet.arg(same == 1 ? tr("one paragraph as before")
                                        : tr("%1 paragraphs as before").arg(count_text(same)));
        if (figures > 0)
            html +=
                quiet.arg(figures == 1 ? tr("one paragraph changed in its figures only")
                                       : tr("%1 paragraphs changed in their figures only").arg(count_text(figures)));
        same = figures = 0;
    };
    for (const QJsonValue& v : entry.content) {
        const QJsonArray op = v.toArray();
        const QString kind = op.at(0).toString();
        if (kind == QLatin1String("=")) {
            same += op.at(1).toInt();
            continue;
        }
        if (kind == QLatin1String("#") && hide_figures) {
            ++figures;
            continue;
        }
        tell_quiet();
        if (kind == QLatin1String("+") || kind == QLatin1String("-")) {
            html +=
                paragraph.arg((kind == QLatin1String("+") ? added : removed).arg(op.at(1).toString().toHtmlEscaped()));
            continue;
        }
        QString text;
        for (const QJsonValue& c : op.at(1).toArray()) {
            const QString how = c.toArray().at(0).toString(), words = c.toArray().at(1).toString().toHtmlEscaped();
            text += how == QLatin1String("+")   ? added.arg(words)
                    : how == QLatin1String("-") ? removed.arg(words)
                                                : words;
        }
        html += paragraph.arg(text);
    }
    tell_quiet();
    return html;
}

void EquityFilingReader::show_entry(int row) {
    if (row < 0 || row >= entries_.size())
        return;
    const Entry& e = entries_[row];
    shown_id_ = e.id;
    if (e.content.isEmpty())
        text_->setHtml(QStringLiteral("<p>%1</p>").arg(tr("This item has no text in the filing.").toHtmlEscaped()));
    else
        text_->setHtml(comparing() ? changes_html(e) : blocks_html(e.content));
    if (!find_->text().trimmed().isEmpty())
        search();
}

// ── Search ───────────────────────────────────────────────────────────────────

void EquityFilingReader::search() {
    const QString what = find_->text().trimmed();
    for (Entry& e : entries_)
        e.hits = what.isEmpty() ? 0 : static_cast<int>(e.plain.count(what, Qt::CaseInsensitive));
    fill_list();

    QList<QTextEdit::ExtraSelection> marks;
    if (!what.isEmpty()) {
        QTextCharFormat format;
        format.setBackground(QColor(ui::colors::AMBER()));
        format.setForeground(QColor(ui::colors::TEXT_ON_ACCENT()));
        for (QTextCursor at = text_->document()->find(what); !at.isNull() && marks.size() < kMarkedHits;
             at = text_->document()->find(what, at)) {
            QTextEdit::ExtraSelection mark;
            mark.cursor = at;
            mark.format = format;
            marks.append(mark);
        }
    }
    text_->setExtraSelections(marks);
    if (!marks.isEmpty() && !text_->textCursor().hasSelection()) {
        QTextCursor first = marks.first().cursor;
        first.setPosition(first.selectionStart());
        text_->setTextCursor(first);
        text_->ensureCursorVisible();
    }
    update_hits_label();
}

void EquityFilingReader::step(int direction) {
    const QString what = find_->text().trimmed();
    if (what.isEmpty() || entries_.isEmpty())
        return;
    const QTextDocument::FindFlags flags = direction < 0 ? QTextDocument::FindBackward : QTextDocument::FindFlags();
    if (text_->find(what, flags))
        return;
    // On to the next item that has it, around the filing once.
    const int n = static_cast<int>(entries_.size());
    for (int k = 1; k <= n; ++k) {
        const int row = ((list_->currentRow() + direction * k) % n + n) % n;
        if (entries_[row].hits == 0)
            continue;
        list_->setCurrentRow(row);
        text_->moveCursor(direction < 0 ? QTextCursor::End : QTextCursor::Start);
        text_->find(what, flags);
        return;
    }
}

void EquityFilingReader::update_hits_label() {
    const bool finding = !find_->text().trimmed().isEmpty() && !entries_.isEmpty();
    qsizetype all = 0;
    for (const Entry& e : std::as_const(entries_))
        all += e.hits;
    hits_lbl_->setText(!finding ? QString() : all == 0 ? tr("not found") : tr("%1 found").arg(count_text(all)));
    prev_btn_->setEnabled(finding && all > 0);
    next_btn_->setEnabled(finding && all > 0);
}

} // namespace fincept::screens
