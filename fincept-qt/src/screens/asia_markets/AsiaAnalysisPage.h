#pragma once
// AsiaAnalysisPage — the ANALYSIS page beside TABLE and JSON of the Asia Markets and AkShare
// explorers. Their results are tables of any shape, so the page looks at what came: a list of names
// with their moves gets AsiaSnapshotPanel, a history SeriesContextPanel, anything else a sentence
// that says why there is nothing to analyse.
//
// set_result() only keeps the table; it is read when the page is on screen.

#include <QJsonArray>
#include <QString>
#include <QStringList>
#include <QWidget>

class QStackedWidget;

namespace fincept::ui {
class EmptyState;
}

namespace fincept::screens {

class AsiaSnapshotPanel;
class SeriesContextPanel;

class AsiaAnalysisPage : public QWidget {
    Q_OBJECT
  public:
    explicit AsiaAnalysisPage(QWidget* parent = nullptr);

    void set_result(const QJsonArray& rows, const QStringList& columns, const QString& endpoint);

  signals:
    /// A name was clicked: its row in the table that was handed in.
    void row_clicked(int source_row);

  protected:
    void showEvent(QShowEvent* e) override;
    void changeEvent(QEvent* e) override;

  private:
    void read();
    void retranslate();

    QJsonArray rows_;
    QStringList columns_;
    QString endpoint_;
    bool dirty_ = false;

    QStackedWidget* stack_ = nullptr;
    AsiaSnapshotPanel* snapshot_ = nullptr; ///< built when first needed
    SeriesContextPanel* series_ = nullptr;  ///< built when first needed
    ui::EmptyState* none_ = nullptr;
};

} // namespace fincept::screens
