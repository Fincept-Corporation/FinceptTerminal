#pragma once
#include "screens/markets/MarketPanelConfig.h"

#include <QJsonArray>
#include <QVector>

namespace fincept::core::market {
struct MarketProfile;
}

namespace fincept::screens {

/// Sets of market panels as JSON and in the settings table. Every Markets screen keeps its
/// own set with its panel's state (MarketsScreen::save_state); the settings row holds the set
/// edited last in any window: what a screen starts from that has none of its own yet, and
/// what the header search lists.
/// Falls back to the 9 built-in defaults on first run.
class MarketPanelStore {
  public:
    static MarketPanelStore& instance();

    /// The set edited last, or the defaults when none was ever stored. `failed` is set when it
    /// could not be read: the defaults only stand in for it then and must not be saved over it.
    QVector<MarketPanelConfig> load(bool* failed = nullptr);

    /// Persist the full panel list as the set edited last.
    void save(const QVector<MarketPanelConfig>& panels);

    /// The built-in panels, with new ids on every call.
    static QVector<MarketPanelConfig> build_defaults(const core::market::MarketProfile* region = nullptr);

    /// A set nobody changed, but made for the region the user had before, becomes the current
    /// region's. True when `panels` was replaced.
    static bool follow_region(QVector<MarketPanelConfig>& panels);

    static QJsonArray to_json(const QVector<MarketPanelConfig>& panels);
    /// Entries without an id or a title are left out.
    static QVector<MarketPanelConfig> from_json(const QJsonArray& stored);

  private:
    MarketPanelStore() = default;

    static constexpr const char* kSettingsKey = "markets_panel_configs";
    static constexpr const char* kCategory = "markets_panels";
};

} // namespace fincept::screens
