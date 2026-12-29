#pragma once
// PythonRunLanes — which waiting Python run starts next.
//
// PythonRunner allows a few processes at a time, and a training run, a backtest
// or an agent can hold its process for an hour. Such long runs may take every
// slot but one: a screen, an option chain, an order or an alert e-mail never
// waits for them to end. Inside each lane it is first come, first served; between
// the lanes the older request goes first whenever both may start.
//
// QtCore only, no clock and no process: tested by tests/tst_python_run_lanes.cpp.

#include <QLatin1String>
#include <QList>
#include <QQueue>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <utility>

namespace fincept::python {

/// Whether this command of a bundled script is known to compute for minutes. The
/// scripts that train and backtest also answer look-ups in seconds (their list of
/// strategies, a model list, a status, one indicator), and those must not queue
/// behind a training run, so only what is named here counts as long.
inline bool known_long_run(const QString& script, const QStringList& args) {
    const QString command = args.value(0);
    const auto is_one_of = [&command](std::initializer_list<const char*> names) {
        return std::any_of(names.begin(), names.end(),
                           [&command](const char* name) { return command == QLatin1String(name); });
    };
    if (script.startsWith(QLatin1String("Analytics/backtesting/")))
        return is_one_of({"run_backtest", "execute_fincept_strategy", "optimize", "walk_forward", "monte_carlo",
                          "indicator_param_sweep"});
    if (script.startsWith(QLatin1String("ai_quant_lab/"))) {
        // Its "train" learns from one new observation; everybody else's trains a model.
        if (script.endsWith(QLatin1String("/qlib_online_learning.py")))
            return false;
        return is_one_of({"train", "train_model", "retrain", "run_backtest", "run_selection", "create_ensemble",
                          "tune_hyperparameters", "build_dataset", "update_dataset", "download_data"});
    }
    if (script.startsWith(QLatin1String("vision_quant/")))
        return is_one_of({"build", "backtest"});
    if (script.startsWith(QLatin1String("agents/"))) // a chain of model calls, unless it only looks something up
        return !command.startsWith(QLatin1String("check_")) && !command.startsWith(QLatin1String("list_")) &&
               !command.startsWith(QLatin1String("get_")) && !command.startsWith(QLatin1String("start_")) &&
               !command.endsWith(QLatin1String("_status"));
    return false;
}

/// The waiting requests of a process pool, in two lanes.
template <typename Request>
class RunLanes {
  public:
    void add(Request request, bool long_run) {
        (long_run ? long_ : short_).enqueue(Entry{std::move(request), ++last_order_});
    }

    /// The request that starts now, or none. `running` processes are there already,
    /// `running_long` of them long ones, and there may be `max_running` in all.
    std::optional<Request> take(int running, int running_long, int max_running) {
        if (running >= max_running)
            return std::nullopt;
        // A pool of one slot has none to spare.
        const bool long_may_start = running_long < std::max(1, max_running - 1);
        const bool long_goes =
            long_may_start && !long_.isEmpty() && (short_.isEmpty() || long_.head().order < short_.head().order);
        QQueue<Entry>& lane = long_goes ? long_ : short_;
        if (lane.isEmpty())
            return std::nullopt;
        return lane.dequeue().request;
    }

    /// Take out the requests `drop` says yes to, in the order they were added.
    template <typename Predicate>
    QList<Request> take_if(Predicate drop) {
        QList<Entry> out;
        for (QQueue<Entry>* lane : {&short_, &long_}) {
            for (qsizetype i = 0; i < lane->size();) {
                if (drop(std::as_const(*lane).at(i).request))
                    out.append(lane->takeAt(i));
                else
                    ++i;
            }
        }
        std::sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) { return a.order < b.order; });
        QList<Request> requests;
        for (Entry& e : out)
            requests.append(std::move(e.request));
        return requests;
    }

    int waiting() const { return static_cast<int>(short_.size() + long_.size()); }
    int waiting_long() const { return static_cast<int>(long_.size()); }
    bool is_empty() const { return short_.isEmpty() && long_.isEmpty(); }
    void clear() {
        short_.clear();
        long_.clear();
    }

  private:
    struct Entry {
        Request request;
        quint64 order = 0; ///< across both lanes
    };
    QQueue<Entry> short_;
    QQueue<Entry> long_;
    quint64 last_order_ = 0;
};

} // namespace fincept::python
