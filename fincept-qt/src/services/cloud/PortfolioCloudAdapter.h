#pragma once
#include "network/cloud/CloudClient.h"
#include "services/cloud/CloudDomainAdapter.h"
#include "services/cloud/PortfolioCloudMerge.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

namespace fincept::services::cloud {

/// Cloud adapter for the portfolio domain: portfolios, their ledgers, positions and daily values
/// under `/v1/portfolios`.
///
/// The ledger is what is synced, row by row (rules: PortfolioCloudMerge.h). A device computes its
/// positions from it: those in the cloud are written for other clients and never read back, but
/// for a sector or a broker's symbol. A portfolio that holds units its ledger does not explain is
/// refused, with a text that names them. Daily values are taken for days without one here, when
/// they were computed from the same ledger.
///
///   - pull: reads every portfolio completely and stores what the cloud has and this device has
///     not, one portfolio per database transaction. A failed, cut-off or unreadable answer changes
///     nothing. What this device still has to send stays, and is queued.
///   - push: the same first, so that a device which has been away cannot overwrite newer entries,
///     then sends: the portfolio's fields (PUT), ledger rows (POST; for an edited one the DELETE of
///     its old version follows), positions by symbol (POST *adds* to a quantity on the server, so an
///     existing one is PUT) and the values of past days (the server keeps one per date).
///
/// A portfolio leaves this device only when the API itself says by its id that it is gone, twice,
/// kCloudMissingSecs apart, and it is unchanged here. broker_account_id is device-local and never
/// sent; the benchmark, the lot method, cash tracking and the tax rules are settings of the device
/// too. The /sell and /dividend endpoints are not used: the terminal has already applied that
/// arithmetic.
///
/// What the server must do: return the fields it is sent, of a portfolio (`client_id`), of a
/// transaction (`client_id`, `revision`, `fees`, `taxes`, `currency`, `fx_rate`, `lot_id`,
/// `entered_at`, `in_kind`) and of a daily value (`currency`, `ledger`, `recorded_at`), and page the
/// transactions with `page` (from 1; an empty page ends them). A sync that finds figures or ids
/// missing stops and says so; without pages nothing is ever taken as deleted.
///
/// Links are kept per account (sync_map entity "portfolio@<user id>"): another account that signs
/// in on this device neither sees nor touches them. One request chain runs at a time.
class PortfolioCloudAdapter : public QObject, public CloudDomainAdapter {
    Q_OBJECT
  public:
    static PortfolioCloudAdapter& instance();

    QString entity() const override { return QStringLiteral("portfolio"); }
    void push(const OutboxRow& row, PushDone done) override;
    void pull(PullDone done) override;
    int local_count() const override;
    void remote_count(CountDone done) override;
    void enqueue_all_local() override;

  private:
    PortfolioCloudAdapter() = default;
    Q_DISABLE_COPY(PortfolioCloudAdapter)

    /// One portfolio as the cloud has it.
    struct CloudBook {
        QString id;
        QJsonObject detail;
        QVector<CloudRow> rows; ///< each one once
        QSet<QString> row_ids;
        bool all_rows = false; ///< the pages ended by themselves
        QJsonArray days;
    };
    /// `book` is null when the answer cannot be used; `why` is then the answer that failed.
    using BookDone = std::function<void(std::shared_ptr<CloudBook> book, const fincept::cloud::CloudResponse& why)>;
    /// The portfolios one pull goes through.
    struct PullRun {
        QString account;
        QStringList todo;
        QString error; ///< of the first portfolio that failed
    };
    struct Stored {
        QString portfolio_id; ///< here; empty: left alone (it was deleted here, and the cloud is told soon)
        LedgerMerge ledger;
        bool fields_changed = false; ///< name, currency ... changed here since the last sync
        QString left_out;            ///< why part of it is not stored here, for the user
        bool unsent() const {
            return fields_changed || !ledger.send.isEmpty() || !ledger.drop.isEmpty() || !ledger.surplus.isEmpty();
        }
    };

    /// Runs `job` when no other is running. It ends with job_done().
    void run_alone(std::function<void()> job);
    void next_job();
    void job_done();

    void push_delete(const QString& account, const QString& portfolio_id, PushDone done);
    void push_sync(const QString& account, const QString& portfolio_id, PushDone done);
    void create_in_cloud(const QString& account, const portfolio::Portfolio& p, PushDone done);
    void send_changes(const QString& account, const CloudBook& book, const Stored& stored, PushDone done);
    /// Deletes `path` + id, one after the other. One the API does not know is deleted.
    void delete_each(const QString& path, QStringList cloud_ids, fincept::cloud::CloudClient::Callback done);

    void fetch_book(const QString& cloud_id, BookDone done);
    void fetch_rows(int page, std::shared_ptr<CloudBook> book, BookDone done);
    void pull_next(std::shared_ptr<PullRun> run, PullDone done);

    /// Writes what the cloud has and this device has not, all of it or nothing.
    Result<Stored> store_book(const QString& account, const CloudBook& book);
    /// The API says that a portfolio it had (`cloud_id`) does not exist any more. `others_there`: it has
    /// others of this account; only then may the one here be deleted.
    void cloud_copy_gone(const QString& account, const QString& cloud_id, bool others_there);

    bool busy_ = false;
    QVector<std::function<void()>> waiting_;
};

} // namespace fincept::services::cloud
