#pragma once
// SettingsScreen.h — top-level settings shell. Hosts a left-nav + QStackedWidget
// of sub-section widgets. All section state and UI lives in *Section.h/.cpp
// files in this directory; this class only owns the navigation, the MCP
// event subscription that triggers a cross-section reload, and the centralised
// language-change handler that rebuilds every section so their newly
// constructed widgets pick up the active QTranslator.

#include "core/events/EventBus.h"
#include "screens/common/IStatefulScreen.h"

#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QPushButton>
#include <QShowEvent>
#include <QStackedWidget>
#include <QVariantMap>
#include <QWidget>

#include <functional>

namespace fincept::screens {

class SettingsScreen : public QWidget, public IStatefulScreen {
    Q_OBJECT
  public:
    explicit SettingsScreen(QWidget* parent = nullptr);

    void restore_state(const QVariantMap& state) override;
    QVariantMap save_state() const override;
    QString state_key() const override { return "settings"; }

    /// Deep link: switch to a section exactly as a click on its nav entry does.
    /// `section_id` (stable, lower_snake): general, appearance, notifications,
    /// keybindings, voice, logging, developer, profiles, credentials, security,
    /// data_sources, llm_config, ai_agents, mcp_servers, python_env, storage,
    /// cloud_sync. An unknown id leaves the screen where it is (logged).
    /// `focus`: for credentials, narrows the cards to it (an env-key name such
    /// as "FRED_API_KEY" or a provider name; empty shows every card); elsewhere
    /// the object name of the block to scroll to ("proxyPanel"). Driven by nav.switch_screen {"screen_id":
    /// "settings", "section": ..., "focus": ...} (WindowFrame).
    void open_section(const QString& section_id, const QString& focus = QString());

  protected:
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;
    void changeEvent(QEvent* e) override;

  private:
    QStackedWidget* sections_ = nullptr;
    QWidget* nav_ = nullptr;
    QLabel* nav_title_ = nullptr;

    void refresh_theme();
    void retranslateUi();
    /// Width of the left panel: follows the font size and the footer link's text.
    void fit_nav_width();

    /// Wire the signals of the section at `idx` (if it has any) to external
    /// services. Called after that section is (re)built — first visit, or a
    /// language-change rebuild — so the wiring survives the destruction of the
    /// old section widget.
    void wire_section_signals(int idx);

    /// Sections are built on first visit, not up front: constructing all 17 at
    /// once cost every Settings open (130 credential cards, a storage scan, DB
    /// reads for providers / profiles / servers) for sections the user never
    /// looked at. Until then each stack slot holds an empty placeholder.
    /// No-op once built.
    void ensure_section_built(int idx);

    /// Rebuild every already-built section widget by constructing fresh
    /// instances via the stored factories. Preserves the current section index.
    /// Each rebuilt section picks up the active QTranslator at construction time.
    void rebuild_sections_for_language_change();

    /// Nav button → source key map used to retranslate button labels and
    /// scope headers without rebuilding the nav.
    ///
    /// `keywords` is a space-separated list of terms the section covers but
    /// does not have in its label ("pin" → Security, "api key" → Credentials).
    /// It backs the nav filter box: 16 sections spread over ~38 files are not
    /// discoverable by reading a nav list alone.
    struct NavButton {
        QPushButton* btn;
        QString source_key;
        QString keywords;
    };
    QList<NavButton> nav_buttons_;

    QLineEdit* nav_filter_ = nullptr;
    /// Show only nav entries matching `text` (label or keywords). Scope
    /// headers are hidden while a filter is active — with a partial list they
    /// no longer describe what sits under them.
    void apply_nav_filter(const QString& text);
    /// After a section opens from a search, pass the query into the section's
    /// own filter when it names something inside it (Credentials, Keybindings).
    void forward_search_to_section(int idx);
    QLabel* nav_no_match_ = nullptr;
    QList<QLabel*> scope_headers_; // entries align with scope_header_keys_
    QList<QString> scope_header_keys_;

    /// Factories for each section index. Used by the language-change rebuild
    /// path so we can recreate widgets without hardcoding the type list twice.
    QList<std::function<QWidget*()>> section_factories_;
    QList<bool> section_built_; // aligned with section_factories_

    // ── MCP-driven UI sync ────────────────────────────────────────────────────
    QList<EventBus::HandlerId> mcp_event_subs_;
    void subscribe_mcp_events();
    void unsubscribe_mcp_events();
    void reload_visible_section(); // re-shows current section to retrigger its showEvent
};

} // namespace fincept::screens
