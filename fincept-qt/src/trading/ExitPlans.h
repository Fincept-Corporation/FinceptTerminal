#pragma once
// ExitPlans — keeps the stops and targets of orders and positions and carries them out (the rules:
// ExitPlan.h). They are stored before anything goes out, so a restart changes nothing: a plan whose
// entry filled meanwhile is caught up from the broker's order book, and trigger orders live at the
// broker anyway.
//
//   ExitPlans.cpp         the plans, and what the broker's lists say about them (GUI thread)
//   ExitPlans_Broker.cpp  the requests to the broker, one at a time for a plan, on a thread of the
//                         account. Each writes its outcome down itself: quitting loses nothing.
//   ExitPlans_Paper.cpp   paper portfolios, on whichever thread their engine runs
//
// What the user must know becomes a notification: that a position is protected and how, that it could
// not be (critical), that a stop is gone.

#include "trading/ExitPlan.h"
#include "trading/OrderEvents.h"

#include <QDateTime>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <QWaitCondition>

#include <functional>
#include <optional>

namespace fincept::trading {

class ExitPlans : public QObject {
    Q_OBJECT
  public:
    static ExitPlans& instance();
    ~ExitPlans() override;

    /// Once at startup, after OrderWatch::start().
    void start();
    /// At quit: lets the requests that are at a broker end. Nothing new goes out.
    void stop();

    /// How this account protects a position of `product` ("MIS", "CNC", …).
    static ExitMeans means_for(const QString& account_id, const QString& product);
    /// The same in a sentence, for an entry order with these levels (0 = none) or, `held`, for a
    /// position.
    static QString means_text(const QString& account_id, ProductType product, double stop, double target,
                              double trail = 0, bool held = false);

    /// Keep a plan. For an entry order that has just been accepted `held` is 0; for a position that
    /// is held already it is its size, and it is protected at once. Any thread.
    void add(ExitPlan plan, double held = 0);

    /// The stop and target of a paper order that has just been placed, filled or not. Any thread.
    void add_paper(const QString& portfolio_id, const QString& order_id, double stop, double target, double trail = 0);

    // An entry order at a broker. Its plan is stored before the order goes out: whatever happens then,
    // the position is not forgotten. Any thread.
    /// The plan's id; 0 when it could not be stored, and then the order must not go out.
    qint64 expect(ExitPlan plan);
    void entry_accepted(qint64 plan_id, const QString& order_id);
    /// No answer came: an order like it is looked for in the order book.
    void entry_unanswered(qint64 plan_id);
    void entry_refused(qint64 plan_id);
    /// A change gave the order another number.
    void order_replaced(const QString& account_id, const QString& order_id, const QString& new_order_id);

    /// Move the stop and target of a plan (0 = none), and say whether the stop follows the price.
    /// Its orders are changed in place where the broker can. GUI thread. False while an earlier
    /// request of the plan is under way, or its position is being closed.
    bool change(qint64 plan_id, double stop, double target, double trail);

    /// Drop a plan and take its exit orders back. GUI thread.
    void cancel(qint64 plan_id);

    // This position is about to be closed by another order: its exits are taken back first, they would
    // be sold twice. They go in again unless that order fills. Any thread.
    /// BLOCKING (broker round-trips). The plans concerned, for one of the three below. Afterwards the
    /// position has to be read again: one of its exits may have filled at the last moment.
    QVector<ExitPlan> make_way(const QString& account_id, const QString& symbol, const QString& exchange,
                               const QString& product);
    enum class Closes {
        All,
        Part,       ///< something is left when they have filled, and that is covered again
        Unanswered, ///< one more may have gone out: nobody confirmed it
    };
    /// These orders were taken to close it.
    void closing_by(const QVector<ExitPlan>& plans, const QStringList& order_ids, Closes what = Closes::All);
    /// The close was refused.
    void put_back(const QVector<ExitPlan>& plans, const QString& why);
    /// There was nothing left to close.
    void closed_already(const QVector<ExitPlan>& plans);

    /// Open plans of an account (`account_id`) or a paper portfolio. Not those of the account's other
    /// mode: while it is on PAPER its live stops rest. Any thread.
    QVector<ExitPlan> plans_of(const QString& account_or_portfolio) const;
    /// Their orders at the broker. Any thread.
    QSet<QString> exit_orders_of(const QString& account_id) const;
    /// Is a request for one of its exits on the way? The account must keep its mode until then. GUI thread.
    bool at_broker(const QString& account_id) const;
    /// What the terminal has to be running for, a line each: a stop that has not gone in yet, a target
    /// that is watched, a stop that follows the price. Of one account, or of all.
    QStringList needs_terminal(const QString& account_id = {}) const;

    // From the paper engine, on whichever thread it runs:
    /// A fill of the order opened `quantity` (what it closed of an older position does not count).
    void paper_opened(const QString& portfolio_id, const QString& order_id, double quantity);
    void paper_order_gone(const QString& portfolio_id, const QString& order_id);
    void paper_order_replaced(const QString& portfolio_id, const QString& order_id, const QString& new_order_id);
    void paper_price(const QString& portfolio_id, const QString& symbol, double price);
    /// The position is flat: what was to protect it must not touch the next one.
    void paper_flat(const QString& portfolio_id, const QString& symbol, const QString& product);
    void paper_converted(const QString& portfolio_id, const QString& symbol, const QString& product,
                         const QString& new_product);
    void paper_portfolio_gone(const QString& portfolio_id);

  signals:
    void changed();

  private:
    friend class TstExitPlans;
    ExitPlans();

    /// Why the orders of a plan are changed.
    enum class Move { ByUser, Trail, ToTarget, BackToStop };
    /// What a request came to.
    struct Outcome {
        ExitPlan plan{};           // as it is from now on
        QString problem{};         // the position is not (fully) protected: why
        QString unsure{};          // no answer came: its exit may be there or not
        QString unchanged{};       // why its stop and target stay as they were
        QString lost{};            // its exits are gone without having worked: why
        QString why{};             // why its exits went in again
        Move move = Move::ByUser;  // what was to be changed
        bool unread = false;       // the position could not be read, nothing was done
        bool nothing_held = false; // the broker lists no such position
        bool stuck = false;        // the price is beyond the stop, and the position is still there
    };
    using Work = std::function<Outcome(const ExitPlan& now)>;
    struct Step {
        quint64 number = 0;
        bool running = false; // at the broker; until then it waits for its turn
    };
    enum class Found { Yes, No, Unknown };
    struct TakenBack {
        QStringList left{};    // could not be cancelled, and still wait
        double covers = 0;     // what those cover
        bool was_gone = false; // one was not there any more, or had filled in part: the position tells
    };

    // ── The plans. Any thread.
    std::optional<ExitPlan> plan(qint64 plan_id) const;
    /// Does its account trade in the mode the plan was made in?
    static bool awake(const ExitPlan& plan);
    bool busy(qint64 plan_id) const;
    qint64 now_ms() const { return clock_().toMSecsSinceEpoch(); }
    bool insert(ExitPlan& plan);
    /// Writes a changed plan down. False when it has changed since `plan` was read, or a request for it
    /// is under way: the next look will do then.
    bool store(ExitPlan& plan);
    /// Changes the plan as it is now, whatever is under way. False when it is gone.
    bool update(qint64 plan_id, const std::function<void(ExitPlan&)>& change);
    /// The outcome of a request. False when the plan was dropped meanwhile.
    bool keep(ExitPlan& plan, quint64 step);
    /// Takes the plan away; as it was, or nothing if it is gone.
    std::optional<ExitPlan> drop(qint64 plan_id, const QString& note);
    void finish(ExitPlan plan, const QString& note, bool lost);
    void put(const ExitPlan& plan);   // mutex_ held
    void write(const ExitPlan& plan); // writing_ held
    void noticed(qint64 plan_id);
    void later(std::function<void()> what); // on the GUI thread; at once when this is it

    // ── What the broker's lists say. GUI thread.
    void on_book(const QString& account_id, const QVector<BrokerOrderInfo>& book);
    void look_again(const QString& account_id);
    void look_for_entry(const ExitPlan& plan, const QVector<BrokerOrderInfo>& book);
    void follow(ExitPlan plan, const ExitNews& news);
    void follow_close(ExitPlan plan, const QVector<BrokerOrderInfo>& book);
    void on_order_event(const QString& account_id, const OrderEvent& event);
    void check_triggers(const QString& account_id);
    void on_triggers(const QString& account_id, const QVector<GttOrder>& list);
    void review_quantities(const QString& account_id);
    void look_for_closed(const QString& account_id);
    static std::optional<double> listed_quantity(const ExitPlan& plan);
    void upkeep();
    void rest_overnight(ExitPlan plan);
    void chase(qint64 plan_id);
    void watch_price(const ExitPlan& plan);
    void on_price(qint64 plan_id, double price);
    void forget(qint64 plan_id);
    bool paused(qint64 plan_id) const { return now_ms() < pause_until_.value(plan_id); }
    bool first_time(qint64 plan_id, const char* notice);

    // ── Requests: started and concluded on the GUI thread…
    bool run(const ExitPlan& before, Work work);
    void apply(const ExitPlan& before, const Outcome& outcome);
    void not_found(const ExitPlan& plan);
    void not_changed(const Outcome& outcome);
    void cover_rest(const ExitPlan& plan);
    void again(const ExitPlan& plan, const QString& why);
    void amend(const ExitPlan& now, const ExitPlan& wanted, Move move, double price = 0);
    void explain(const ExitPlan& plan, double gone, const QStringList& waiting, const QString& why);
    void shrink(const ExitPlan& plan, double left);
    void withdraw(const ExitPlan& plan);
    QThreadPool& pool_of(const QString& account_id);
    // …carried out on a worker, blocking:
    Outcome cover(ExitPlan plan);
    Outcome cover_what_is_left(ExitPlan plan);
    Outcome sell_now(ExitPlan plan, double quantity, const ExitRules& rules);
    Outcome resize(ExitPlan plan, double quantity);
    Outcome move_orders(const ExitPlan& now, ExitPlan wanted, Move move, double price);
    Outcome follow_down(ExitPlan plan);
    QString place(ExitPlan& plan, double quantity, const std::function<UnifiedOrderResponse()>& send);
    bool asking(ExitPlan& plan, double quantity);
    Found find_lost(ExitPlan& plan) const;
    bool known(const ExitPlan& plan, const QString& order_id) const;
    TakenBack take_back(const ExitPlan& plan) const;
    TakenBack give_back(ExitPlan plan) const;
    std::optional<double> still_held(const ExitPlan& plan) const;
    static double last_price(const ExitPlan& plan); // 0 = the broker does not say
    void released(const QVector<ExitPlan>& plans, const std::function<void(ExitPlan&)>& change);

    mutable QMutex mutex_; // plans_, under_way_, steps_, stopping_
    QMutex writing_;       // the plans and their table change together; taken before mutex_
    QWaitCondition step_done_;
    QHash<qint64, ExitPlan> plans_;
    QHash<qint64, Step> under_way_; // one request at a time for a plan
    quint64 steps_ = 0;
    bool stopping_ = false;

    // GUI thread:
    QHash<QString, QVector<BrokerOrderInfo>> books_;      // last order book by account
    QHash<QString, QHash<QString, double>> sold_;         // account → position → closed by other orders
    QHash<qint64, QSet<QString>> listed_before_;          // the order book when an entry went out
    QSet<qint64> unanswered_;                             // entries nobody has confirmed
    QHash<qint64, QString> watched_;                      // plans with an open price feed → account
    QSet<qint64> suspects_;                               // their exits wait no longer: did they work?
    QHash<qint64, QSet<QString>> told_;                   // notices that are given once
    QHash<qint64, qint64> pause_until_;                   // no request before
    QHash<qint64, qint64> missing_since_;                 // their exit order is not in the book
    QHash<qint64, int> tries_, unread_, unseen_, beyond_; // looks in a row, by what they found
    QHash<QString, qint64> looked_ms_;                    // account → when its positions were last checked
    QHash<QString, QThreadPool*> pools_;                  // by account: a slow broker keeps no other waiting
    QTimer upkeep_;                                       // while there are plans to look after
    std::function<QDateTime()> clock_ = [] { return QDateTime::currentDateTimeUtc(); };
    struct {
        unsigned long lost_look = 2'000; // between two looks for an order nobody confirmed
        int review[2] = {4'000, 20'000}; // after a trade: the broker's positions may lag behind the order
        int suspect = 15'000;            // for the order a trigger has placed to show up
        int chase = 10'000;              // a stop that has triggered has filled by then
    } delays_;                           // ms
    bool started_ = false;
};

} // namespace fincept::trading
