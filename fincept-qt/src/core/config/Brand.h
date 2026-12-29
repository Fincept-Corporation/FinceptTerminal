#pragma once
// Brand.h — Fincept's public addresses: the one place for the website and the
// support e-mail. Screens read them from here and never spell them out, so a
// change of domain is a change of this file. Translated texts take the address
// as a placeholder (tr("... contact %1").arg(brand::kSupportEmail)).

#include <QCoreApplication>
#include <QLatin1String>
#include <QString>
#include <QUrl>

namespace fincept::brand {

inline constexpr QLatin1String kSupportEmail("support@finceptterminal.ai");
inline constexpr QLatin1String kWebsiteUrl("https://finceptterminal.ai");
/// The website as shown on a button or link.
inline constexpr QLatin1String kWebsiteName("finceptterminal.ai");

/// "mailto:" link to the support address.
inline QString support_mailto() {
    return QStringLiteral("mailto:") + QString(kSupportEmail);
}

/// "FinceptTerminal/4.5.4": the User-Agent for services that are not ours. The version is the
/// running build's. Requests to the Fincept API carry telemetry::ClientInfo::user_agent().
inline QString user_agent() {
    return QStringLiteral("FinceptTerminal/") + QCoreApplication::applicationVersion();
}

/// A stored API address, or empty when it is on the API host of before 2026-12, which
/// had another domain under the name "fincept": empty means "the address this build
/// uses" to every reader. Older installs have it in their provider and profile rows.
inline QString without_retired_host(const QString& stored_url) {
    return QUrl(stored_url).host().startsWith(QLatin1String("api.fincept.")) ? QString() : stored_url;
}

} // namespace fincept::brand
