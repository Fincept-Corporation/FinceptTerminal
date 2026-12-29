#pragma once
// MarketSourcesPanel.h — who is asked for prices when Yahoo Finance has none: the order, each
// source's switch, and how it stands with it. A block of Settings › Data Sources; the sources are in
// services/markets/MarketSources.h.

#include "services/markets/MarketFallback.h"
#include "services/markets/MarketSources.h"

#include <QFrame>
#include <QVector>

class QGridLayout;
class QLabel;

namespace fincept::screens {

class MarketSourcesPanel : public QFrame {
    Q_OBJECT
  public:
    explicit MarketSourcesPanel(QWidget* parent = nullptr);

    /// How it stands with one source, for the user. `brokers`: names of the signed-in brokers that
    /// can stand in. Pure.
    static QString status_text(const services::MarketFallback::SourceState& state, const QStringList& brokers);

  protected:
    void showEvent(QShowEvent* e) override;
    void changeEvent(QEvent* e) override;

  private:
    void apply_theme();
    void retranslateUi();
    void reload();
    void add_row(int row, const services::MarketFallback::SourceState& state, bool first, bool last);
    /// Store the order and the switches, or say why that failed.
    void save(const QVector<services::MarketSourceChoice>& choices);
    void move(services::MarketSource id, int by);

    QLabel* title_ = nullptr;
    QLabel* info_ = nullptr;
    QGridLayout* grid_ = nullptr;
    QLabel* problem_ = nullptr;
};

} // namespace fincept::screens
