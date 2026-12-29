#pragma once
// InstrumentDownload — blocking HTTP helpers for instrument-master downloads.
//
// Master files are large (5–30 MB) and fetched on the InstrumentService worker
// thread. We use a dedicated QNetworkAccessManager per call (heap-allocated with
// a DeferredDelete drain) rather than the shared BrokerHttp client, so a slow
// multi-second download does not hold BrokerHttp's mutex and starve concurrent
// quote/order calls. Refused on the GUI thread, which they would freeze.

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QVector>

namespace fincept::trading {

/// Blocking GET. Returns the raw body, or {} on error. Gives up when nothing arrives for
/// `stall_ms`: a slow connection may take minutes over a list, so time alone is no failure.
QByteArray http_get_blocking(const QString& url, const QMap<QString, QString>& headers = {}, int stall_ms = 60000);

/// Blocking POST with a raw body + content type (used by XTS instrument master
/// and login). Returns the raw body, or {} on error.
QByteArray http_post_blocking(const QString& url, const QByteArray& body, const QString& content_type,
                              const QMap<QString, QString>& headers = {}, int stall_ms = 60000);

/// One file of a list that comes in several.
struct ListFile {
    QString marker; ///< line put in front of its content; none when empty
    QString url;
    /// Without the shares, equity derivatives and commodities there is no list worth keeping.
    /// The other files only leave a gap.
    bool required = true;
};

/// Blocking GET of all of them as one payload, or {} when a required one is missing.
inline QByteArray http_get_files_blocking(const QVector<ListFile>& files) {
    QByteArray all;
    for (const ListFile& file : files) {
        const QByteArray body = http_get_blocking(file.url);
        if (body.isEmpty()) {
            if (file.required)
                return {};
            continue;
        }
        if (!file.marker.isEmpty())
            all += file.marker.toUtf8() + '\n';
        all += body;
        if (!body.endsWith('\n'))
            all += '\n';
    }
    return all;
}

} // namespace fincept::trading
