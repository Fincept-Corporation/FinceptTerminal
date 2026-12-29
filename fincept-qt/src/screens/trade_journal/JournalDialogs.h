// src/screens/trade_journal/JournalDialogs.h
#pragma once
// What the user puts into the Trade Journal: a broker's trade history (JournalImportDialog), a single
// execution the journal cannot know of (JournalFillDialog), the size of a contract
// (JournalSizeDialog), and what each broker takes (JournalPlanDialog).

#include "screens/trade_journal/JournalKit.h"
#include "services/trade_journal/JournalFiles.h"
#include "ui/tables/LiveTableModel.h"

#include <QFutureWatcher>

class QCheckBox;
class QComboBox;
class QDateTimeEdit;
class QLineEdit;
class QTableView;

namespace fincept::screens {

class JournalImportDialog : public journal_kit::JournalDialog {
    Q_OBJECT
  public:
    explicit JournalImportDialog(QWidget* parent);

    int imported() const { return imported_; }
    /// Of the fills it added, to take them back.
    QString source() const { return settings_.source; }
    void open_file(const QString& path);

  private:
    struct Loaded {
        QString problem;
        QVector<services::journal::TextRows> sheets;
    };
    struct Row {
        services::journal::Fill fill;
        bool known = false;
    };
    using Skipped = services::journal::ImportPreview::Skipped;

    static Loaded load(const QString& path);
    void choose_file();
    /// Reads the rows again with what the fields say.
    void understand();
    void show_preview(const services::journal::ImportPreview& preview);
    void run_import();
    void set_busy(bool busy);

    services::journal::ImportSettings settings_;
    QVector<services::journal::TextRows> sheets_;
    services::journal::ImportPreview preview_;
    int imported_ = 0;

    QFutureWatcher<Loaded> loading_;
    QFutureWatcher<services::journal::ImportPreview> reading_;
    bool read_again_ = false;

    QPushButton* file_ = nullptr;
    QLabel* path_ = nullptr;
    QComboBox* account_ = nullptr;
    QComboBox* dates_ = nullptr;
    QComboBox* exchange_ = nullptr;
    QLabel* exchange_label_ = nullptr;
    QLabel* summary_ = nullptr;
    QLabel* columns_ = nullptr;
    ui::LiveTableModel<Row> rows_;
    QTableView* rows_table_ = nullptr;
    ui::LiveTableModel<Skipped> skipped_;
    QLabel* skipped_label_ = nullptr;
    QTableView* skipped_table_ = nullptr;
    QPushButton* import_ = nullptr;
};

class JournalFillDialog : public journal_kit::JournalDialog {
    Q_OBJECT
  public:
    /// `draft` fills the fields; what `fixed` says cannot be changed. `about` tells what is asked for.
    JournalFillDialog(const services::journal::Fill& draft, bool fixed, const QString& about, QWidget* parent);

  private:
    void review();
    void save();

    services::journal::Fill fill_;
    QComboBox* account_ = nullptr;
    QLineEdit* symbol_ = nullptr;
    QComboBox* exchange_ = nullptr;
    QComboBox* product_ = nullptr;
    QComboBox* side_ = nullptr;
    QLineEdit* quantity_ = nullptr;
    QLineEdit* price_ = nullptr;
    QDateTimeEdit* time_ = nullptr;
    QCheckBox* day_only_ = nullptr;
    QLineEdit* charges_ = nullptr;
    QLabel* message_ = nullptr;
    QPushButton* save_ = nullptr;
};

class JournalSizeDialog : public journal_kit::JournalDialog {
    Q_OBJECT
  public:
    JournalSizeDialog(const services::journal::Trade& trade, QWidget* parent);
};

class JournalPlanDialog : public journal_kit::JournalDialog {
    Q_OBJECT
  public:
    /// `broker_id` first; empty = any.
    JournalPlanDialog(const QString& broker_id, QWidget* parent);

  private:
    void show_plan();
    void save();

    QComboBox* broker_ = nullptr;
    QLabel* about_ = nullptr;
    QVector<QLineEdit*> fields_;
    QVector<QLabel*> names_;
    QLabel* message_ = nullptr;
    QPushButton* usual_ = nullptr;
};

} // namespace fincept::screens
