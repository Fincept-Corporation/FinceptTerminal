// src/screens/trade_journal/JournalKit.h
#pragma once
// JournalKit — what the views and dialogs of the Trade Journal share: one stylesheet, the dense table,
// and the words for a trade's figures.
//
// STYLING. TradeJournalScreen and JournalDialog set stylesheet() once, on themselves; everything inside
// carries object names: QFrame#tjPanel, QLabel#tjNote / #tjKey / #tjValue / #tjHero (property tone =
// pos | neg | warn | dim), QPushButton#tjButton / #tjPrimary, the inputs #tjField, QTableView#tjTable,
// QTabBar#tjTabs, QSplitter#tjSplitter. pos / neg are for results only.

#include "services/trade_journal/JournalExecution.h"
#include "services/trade_journal/JournalStats.h"

#include <QDialog>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

class QAbstractItemModel;
class QFrame;
class QLabel;
class QPushButton;
class QTableView;
class QVBoxLayout;

namespace fincept::ui {
class PanelHeader;
}

namespace fincept::screens::journal_kit {

QString stylesheet();

// ── Widgets ──

enum class Tone { None, Pos, Neg, Warn, Dim };
void set_tone(QWidget* widget, Tone tone);
Tone tone_of(double result); ///< by its sign
QVariant tone_color(Tone tone);

struct Panel {
    QFrame* frame = nullptr;
    ui::PanelHeader* header = nullptr;
    QVBoxLayout* body = nullptr;
};
Panel make_panel(QWidget* parent);
/// A label of the kind `name` ("tjNote", "tjKey", …). All but the names of fields (tjKey) wrap.
QLabel* make_label(const char* name, QWidget* parent, const QString& text = {});
QPushButton* make_button(const QString& text, const QString& tooltip, QWidget* parent, bool primary = false);
/// Dense, sortable, one row selected at a time; with an `export_name` it has the copy / PNG / CSV menu.
/// `chars` = widths of the columns in characters; they and the row height follow the font.
QTableView* make_table(QWidget* parent, QAbstractItemModel* rows, const QString& export_name,
                       const QVector<int>& chars);

/// A dialog in the journal's look.
class JournalDialog : public QDialog {
  public:
    JournalDialog(const QString& title, QWidget* parent);
};

// ── Words ──

QString dash();
/// "+₹1,234.50"; a dash for what is not known.
QString result_text(double amount, const QString& currency);
/// On the exchange's clock or as the user's settings say; the day alone when the time is not known.
QString moment_text(qint64 time_ms, int utc_offset_s, bool time_known);
/// "3 d 4 h", "25 min".
QString held_text(double ms);
QString product_text(const std::optional<trading::ProductType>& product);
QString side_text(const services::journal::Trade& trade);
QString state_text(const services::journal::Trade& trade);
/// "Estimated with the rates in force on each trade's day (table checked on 28 Dec 2026) …"
QString estimate_text();
/// One line for each item that is not zero.
QStringList charge_lines(const trading::charges::Charges& charges, const QString& currency);

QString group_title(services::journal::GroupBy by);
/// A group's key in words. `accounts`: id → name.
QString group_text(services::journal::GroupBy by, const QString& key, const QHash<QString, QString>& accounts);
QString execution_title(services::journal::ExecutionBy by);
QString execution_text(services::journal::ExecutionBy by, const QString& key);

} // namespace fincept::screens::journal_kit
