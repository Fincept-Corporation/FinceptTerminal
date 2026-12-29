// src/screens/ai_quant_lab/QuantModulePanel_Export.cpp
//
// What can be done with a result: CSV and ADD TO REPORT, above the result of every module. Nothing here
// knows a module. The CSV holds the whole answer of the analysis in full precision (ResultTables.h);
// the report gets what is on screen: the cards, the tables and the charts as the user sees them.
#include "core/logging/Logger.h"
#include "core/report/ReportBlocks.h"
#include "screens/ai_quant_lab/QuantModulePanel.h"
#include "services/ai_quant_lab/ResultTables.h"
#include "ui/charts/CandleChart.h"
#include "ui/charts/ChartExport.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/theme/ChartStyle.h"
#include "ui/widgets/AutoLoadPane.h"
#include "ui/widgets/report/AddToReportButton.h"

#include <QAbstractSpinBox>
#include <QBuffer>
#include <QChartView>
#include <QHBoxLayout>
#include <QLayout>
#include <QRegularExpression>
#include <QTextDocumentFragment>

namespace fincept::screens {

namespace qs = fincept::services::quant;

namespace {

constexpr int kQxMaxKpis = 40; ///< figures shown as cards; the rest becomes a table

bool qx_is_chart(QWidget* w) {
    return qobject_cast<ui::TimeSeriesChart*>(w) || qobject_cast<ui::PaintedChart*>(w) ||
           qobject_cast<ui::CandleChart*>(w) || qobject_cast<QChartView*>(w);
}

QString qx_plain(const QString& text) {
    return (Qt::mightBeRichText(text) ? QTextDocumentFragment::fromHtml(text).toPlainText() : text).simplified();
}

/// The result on screen, top to bottom, as the parts of a report.
class QxReader {
  public:
    explicit QxReader(report::ReportPayload& out) : out_(out) {}

    void read(QLayout* layout) {
        for (int i = 0; layout && i < layout->count(); ++i) {
            QLayoutItem* item = layout->itemAt(i);
            if (item->widget())
                read(item->widget());
            else
                read(item->layout());
        }
    }

    /// Everything has been read: the notes, and what found no place of its own on the way.
    QString finish() {
        drop_caption();
        if (!more_.rows.isEmpty())
            out_.tables.append(more_);
        return notes_.join(QLatin1Char('\n'));
    }

  private:
    /// A caption no table or chart followed is a note.
    void drop_caption() {
        if (!caption_.isEmpty())
            notes_ << caption_;
        caption_.clear();
    }

    void read(QWidget* w) {
        if (w->isHidden() || w->property("quantActions").toBool())
            return;
        if (const QStringList card = w->property("quantCard").toStringList(); card.size() >= 2) {
            if (out_.kpis.size() < kQxMaxKpis) {
                out_.kpis.append(report::PayloadKpi{card[0], qx_plain(card[1]), QString(), QString()});
            } else {
                if (more_.rows.isEmpty()) {
                    more_.title = QuantModulePanel::tr("More figures");
                    more_.columns = QStringList{QuantModulePanel::tr("Figure"), QuantModulePanel::tr("Value")};
                }
                more_.rows << QStringList{card[0], qx_plain(card[1])};
            }
            if (!card.value(2).isEmpty())
                notes_ << card[0] + QStringLiteral(": ") + qx_plain(card[2]);
            return;
        }
        if (auto* table = qobject_cast<QTableWidget*>(w)) {
            const auto t = ui::ChartExport::table_from_model(table->model());
            if (!t.rows.isEmpty())
                out_.tables.append(report::PayloadTable{section_, t.headers, t.rows, caption_, {}});
            caption_.clear();
            return;
        }
        if (qx_is_chart(w)) {
            report::PayloadChart chart;
            chart.title = section_;
            chart.caption = caption_;
            caption_.clear();
            QBuffer png(&chart.image);
            png.open(QIODevice::WriteOnly);
            ui::ChartExport::grab(w).save(&png, "PNG");
            out_.charts.append(chart);
            return;
        }
        if (auto* label = qobject_cast<QLabel*>(w)) {
            const QString text = qx_plain(label->text());
            if (text.isEmpty())
                return;
            if (label->property("quantSection").toBool()) {
                drop_caption();
                section_ = text;
            } else if (label->property("quantCaption").toBool()) {
                drop_caption();
                caption_ = text; // it belongs to the table or the chart that follows
            } else {
                notes_ << text;
            }
            return;
        }
        read(w->layout());
    }

    report::ReportPayload& out_;
    report::PayloadTable more_;
    QStringList notes_;
    QString section_;
    QString caption_;
};

} // namespace

QString QuantModulePanel::result_title() const {
    const auto it = views_.constFind(current_view_);
    const QString view = it == views_.cend() ? QString() : it->spec.title.isEmpty() ? it->title : it->spec.title;
    return view.isEmpty() || view == module_.label ? module_.label : module_.label + QStringLiteral(" · ") + view;
}

QJsonArray QuantModulePanel::inputs_shown(const QString& view) const {
    QJsonArray out;
    const auto it = views_.constFind(view);
    if (it == views_.cend())
        return out;
    const QWidget* page = it->page;
    for (const QString& name : it->input_keys) {
        QWidget* w = named_input(name);
        if (!w || w->accessibleName().isEmpty() || (page && !w->isVisibleTo(page)))
            continue;
        QString value;
        if (auto* line = qobject_cast<QLineEdit*>(w))
            value = line->text().trimmed();
        else if (auto* combo = qobject_cast<QComboBox*>(w))
            value = combo->currentText();
        else if (auto* spin = qobject_cast<QAbstractSpinBox*>(w))
            value = spin->text();
        if (value.size() > 120) // pasted numbers: their data line says what they are
            value.clear();
        if (!value.isEmpty())
            out.append(QJsonArray{w->accessibleName(), value});
    }
    return out;
}

void QuantModulePanel::add_result_actions(const QJsonObject& data, const QJsonObject& meta) {
    if (!results_layout_ || results_layout_->count() == 0)
        return;
    auto* bar = new QWidget(result_host_);
    bar->setProperty("quantActions", true);
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(6);
    row->addStretch(1);
    auto* csv = new QPushButton(tr("CSV"), bar);
    csv->setObjectName(QStringLiteral("quantQuietButton"));
    csv->setCursor(Qt::PointingHandCursor);
    csv->setToolTip(tr("Save every figure and every row of this result, in full precision, as one CSV file"));
    csv->setAccessibleName(tr("Save the result as CSV"));
    connect(csv, &QPushButton::clicked, this, [this, data, meta]() { save_result_csv(data, meta); });
    row->addWidget(csv);
    auto* add = new ui::AddToReportButton(QStringLiteral("AI Quant Lab"), bar);
    add->set_payload_provider([this, meta]() { return result_report(meta); });
    row->addWidget(add);
    results_layout_->insertWidget(0, bar);
}

void QuantModulePanel::save_result_csv(const QJsonObject& data, const QJsonObject& meta) {
    QVector<QPair<QString, QString>> about;
    if (pane_ && pane_->as_of().isValid())
        about.append({tr("Computed"), pane_->as_of().toString(Qt::ISODate)});
    if (const QString source = meta.value(QStringLiteral("source")).toString(); !source.isEmpty())
        about.append({tr("Source"), source});
    if (meta.value(QStringLiteral("sample")).toBool())
        about.append({tr("Source"), tr("Generated sample input, not market data")});
    const QJsonArray inputs = meta.value(QStringLiteral("inputs")).toArray();
    for (const auto& v : inputs)
        about.append({v.toArray().at(0).toString(), v.toArray().at(1).toString()});
    static const QRegularExpression kNotWord(QStringLiteral("[^a-z0-9]+"));
    const QString name =
        QStringLiteral("quant_") + result_title().toLower().replace(kNotWord, QStringLiteral("_")).left(60);
    const auto rows = qs::result_sheet(about, qs::result_tables(data));
    if (ui::ChartExport::save_csv({QStringLiteral("AI Quant Lab"), result_title()}, rows, name, this))
        LOG_INFO("AIQuantLab", QStringLiteral("Result saved as CSV (%1 rows)").arg(rows.size()));
}

report::ReportPayload QuantModulePanel::result_report(const QJsonObject& meta) const {
    report::ReportPayload p;
    p.title = result_title();
    p.source = QStringLiteral("AI Quant Lab");
    p.as_of = pane_ ? pane_->as_of() : QDateTime();
    QxReader reader(p);
    reader.read(results_layout_);
    const QJsonArray inputs = meta.value(QStringLiteral("inputs")).toArray();
    for (const auto& v : inputs)
        p.inputs.append({v.toArray().at(0).toString(), v.toArray().at(1).toString()});
    p.notes = reader.finish();
    return p;
}

} // namespace fincept::screens
