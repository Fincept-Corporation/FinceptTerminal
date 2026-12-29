#pragma once
// What a layout puts into its panels: which stored copy of a panel's contents a
// restore uses, and which parts of a screen's state a layout may touch at all.
// Header-only, Qt Core only: tests/tst_panel_contents.cpp covers every rule
// without the application.
//
// Background. A panel's contents (the symbol shown, the filters, the open file …)
// live in two places: the panel's OWN row in cache.db, written while the user
// works, and the copy inside a layout or snapshot, written when that was saved.
// Going on where the user left off wants the first, opening a layout "as saved"
// wants the second.

#include "core/layout/LayoutTypes.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

namespace fincept::layout {

/// Which contents a layout that is applied gives its panels.
enum class Contents {
    AsSaved, ///< the user opens a layout: what it was saved with
    Latest,  ///< the last session goes on: what each panel stored itself last
};

/// The contents a restored panel gets.
struct PanelContents {
    QJsonObject state; ///< empty: nothing known, the panel keeps what it has
    int version = 0;   ///< IStatefulScreen::state_version() of `state`
    /// True: from the layout, shown in place of what the panel stored itself.
    /// False: this IS what the panel stored; the screen finds it on its own, and it is
    /// kept only so a layout saved before the screen is built does not lose it.
    bool from_layout = false;
};

namespace panel_contents {

/// Parts of a screen's state that are work in progress, not part of a set-up: text not
/// sent yet, files attached to it, a form half filled in, the name of a recovery copy.
/// They stay with the panel: a layout neither stores them nor puts old ones back over
/// what the user is writing now.
inline QStringList unfinished_work(const QString& type_id) {
    if (type_id == QLatin1String("ai_chat"))
        return {QStringLiteral("draft"), QStringLiteral("attached_files"), QStringLiteral("attached_file")};
    if (type_id == QLatin1String("algo_trading"))
        return {QStringLiteral("builder_draft")};
    if (type_id == QLatin1String("fno"))
        return {QStringLiteral("builder")}; // the legs of a strategy being put together
    if (type_id == QLatin1String("excel"))
        return {QStringLiteral("recovery")};
    if (type_id == QLatin1String("code_editor"))
        return {QStringLiteral("recovery"), QStringLiteral("recovery_open")};
    if (type_id == QLatin1String("agent_config"))
        return {QStringLiteral("create_draft"), QStringLiteral("agents_draft"), QStringLiteral("workflows_draft")};
    return {};
}

/// Parts of the state whose absence would clear something: the screen gets its own back.
inline QStringList filled_from_screen(const QString& type_id) {
    if (type_id == QLatin1String("agent_config")) // keeps the drafts of pages not built yet in its state only
        return unfinished_work(type_id);
    if (type_id == QLatin1String("code_editor"))
        return {QStringLiteral("recent")};
    return {};
}

/// `state` as a layout stores it.
inline QJsonObject without_unfinished_work(const QString& type_id, QJsonObject state) {
    for (const QString& key : unfinished_work(type_id))
        state.remove(key);
    return state;
}

/// `saved` as a screen that is already built gets it; `now` is the screen's present state.
inline QJsonObject for_built_screen(const QString& type_id, const QJsonObject& saved, const QJsonObject& now) {
    QJsonObject out = without_unfinished_work(type_id, saved);
    for (const QString& key : filled_from_screen(type_id)) {
        if (now.contains(key))
            out.insert(key, now.value(key));
        else
            out.remove(key);
    }
    return out;
}

/// False for a screen whose restore replaces edits the user has not saved: once it is in
/// use, a layout moves its panel but leaves its contents alone.
inline bool can_replace_in_use(const QString& type_id) {
    return type_id != QLatin1String("node_editor");
}

/// A screen's state as it reads after a round trip through a file. Two states are compared
/// in this form: a whole number and a decimal that is one are the same there, not before.
inline QJsonObject to_json(const QVariantMap& state) {
    const QByteArray text = QJsonDocument(QJsonObject::fromVariantMap(state)).toJson(QJsonDocument::Compact);
    return QJsonDocument::fromJson(text).object();
}

/// The state inside a layout's panel entry; empty when there is none or it cannot be read.
inline QJsonObject state_of(const PanelState& saved) {
    return saved.state_blob.isEmpty() ? QJsonObject{} : QJsonDocument::fromJson(saved.state_blob).object();
}

/// Which copy the panel `saved` gets. `own` is what the panel stored itself (empty: nothing
/// that fits this version of the screen) at `own_time`; `layout_time` is when the layout or
/// snapshot was written.
inline PanelContents choose(Contents wanted, const PanelState& saved, const QJsonObject& own, const QDateTime& own_time,
                            const QDateTime& layout_time) {
    const QJsonObject from_layout = state_of(saved);
    bool use_own = wanted == Contents::Latest;
    // The panel had not been opened since a layout gave it these contents: what it stored
    // itself is from before that, unless it was written after the snapshot.
    if (use_own && saved.contents_pending)
        use_own = own_time.isValid() && layout_time.isValid() && own_time > layout_time;
    if (own.isEmpty())
        use_own = false;
    else if (from_layout.isEmpty())
        use_own = true;
    if (use_own)
        return {own, saved.state_version, false};
    if (from_layout.isEmpty())
        return {};
    return {from_layout, saved.state_version, true};
}

} // namespace panel_contents
} // namespace fincept::layout
