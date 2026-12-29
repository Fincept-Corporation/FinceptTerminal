// src/screens/equity_research/EquityFilingReader.h
//
// Reads one SEC filing inside the terminal: its items on the left ("Item 1A. Risk Factors"), the
// text on the right, a search over the whole filing, and what changed against the same report a
// year before: new paragraphs, dropped ones and reworded ones, item by item.
//
// The text comes from services::equity::SecFilingsService::read_document (edgar/reader.py). Long
// items arrive in parts, so no single page takes the window long to lay out.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSplitter;
class QTextBrowser;
class QTimer;
class QToolButton;

namespace fincept::screens {

namespace er_ui {
class Segmented;
class StatusStrip;
} // namespace er_ui

class EquityFilingReader : public QWidget {
    Q_OBJECT
  public:
    explicit EquityFilingReader(QWidget* parent = nullptr);

    /// The reader shows web pages and plain text; other documents (XML forms, PDFs) stay on SEC.gov.
    static bool can_read(const QString& url);

    /// `filing` as in the FILINGS list (form, filed, period, url); `before` is the one a year
    /// earlier, empty when there is none to compare with. `compare`: show the changes first.
    void open(const QString& symbol, const QJsonObject& filing, const QJsonObject& before, bool compare = false);

  signals:
    void closed();
    void link_requested(const QString& url); ///< open this address in the web browser

  protected:
    void changeEvent(QEvent* e) override;

  private:
    /// One line of the list and the text behind it.
    struct Entry {
        QString id; ///< the item ("1A"); the parts of a long item share it
        QString label;
        QString note;       ///< changes in the item, or that there are none
        QString plain;      ///< what the search looks through
        QJsonArray content; ///< blocks (read) or ops (compare)
        bool fresh = false; ///< compare: the item is in one of the two filings only
        bool gone = false;
        bool unchanged = false;
        int hits = 0;
    };

    bool comparing() const;
    void retranslate();
    void load();
    void on_ready(const QString& key, const QJsonObject& data);
    void on_failed(const QString& key, const QString& error);
    /// The list and the text from data_.
    void rebuild();
    QVector<Entry> read_entries(const QJsonObject& data) const;
    QVector<Entry> compare_entries(const QJsonObject& data) const;
    void fill_list();
    void show_entry(int row);
    QString blocks_html(const QJsonArray& blocks) const;
    QString changes_html(const Entry& entry) const;
    /// Count the search text in every item and mark it in the one on show.
    void search();
    void step(int direction);
    void update_hits_label();

    QPushButton* back_btn_ = nullptr;
    QLabel* title_lbl_ = nullptr;
    er_ui::Segmented* mode_ = nullptr;
    QLineEdit* find_ = nullptr;
    QToolButton* prev_btn_ = nullptr;
    QToolButton* next_btn_ = nullptr;
    QLabel* hits_lbl_ = nullptr;
    QPushButton* web_btn_ = nullptr;
    QLabel* basis_lbl_ = nullptr;      ///< compare: with which filing, and what the marks mean
    QCheckBox* figures_box_ = nullptr; ///< compare: hide paragraphs whose figures alone changed
    er_ui::StatusStrip* status_ = nullptr;
    QSplitter* splitter_ = nullptr;
    QListWidget* list_ = nullptr;
    QTextBrowser* text_ = nullptr;
    QTimer* find_timer_ = nullptr;

    QString symbol_;
    QJsonObject filing_;
    QJsonObject before_;
    QString wanted_key_; ///< the answer waited for
    QString shown_id_;   ///< the item on show, kept when the mode changes
    QJsonObject data_;   ///< the answer on show
    QVector<Entry> entries_;
};

} // namespace fincept::screens
