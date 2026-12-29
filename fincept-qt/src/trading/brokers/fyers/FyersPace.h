#pragma once
// FyersPace — when the next price question may go to Fyers. It answers only so many a second and a
// minute, and gives an account that goes over the minute's number a few times nothing more for the
// day (https://fyers.in/api-docs/v3/getting-started/plans-and-limits/).
//
// Qt Core only; the time is passed in. Covered by tests/tst_broker_fyers.cpp.

#include <QQueue>
#include <QtGlobal>

#include <algorithm>
#include <optional>

namespace fincept::trading {

class FyersPace {
  public:
    void set_allowance(int a_second, int a_minute) {
        a_second_ = a_second;
        a_minute_ = a_minute;
    }

    /// The moment the next question may go out, which is taken then. Nothing if that is more than
    /// `patience_ms` away.
    std::optional<qint64> take_turn(qint64 now_ms, qint64 patience_ms) {
        while (!turns_.isEmpty() && turns_.head() <= now_ms - kMinuteMs)
            turns_.dequeue();
        qint64 turn = std::max(now_ms, closed_until_);
        if (turns_.size() >= a_second_)
            turn = std::max(turn, turns_.at(turns_.size() - a_second_) + kSecondMs);
        if (turns_.size() >= a_minute_)
            turn = std::max(turn, turns_.at(turns_.size() - a_minute_) + kMinuteMs);
        if (turn - now_ms > patience_ms)
            return std::nullopt;
        turns_.enqueue(turn);
        return turn;
    }

    /// Fyers has turned one away: another program asks with this account too. None goes out for a minute.
    void turned_away(qint64 now_ms) { closed_until_ = now_ms + kMinuteMs; }

  private:
    static constexpr qint64 kSecondMs = 1'050; // a little longer than Fyers', whose clock is another one
    static constexpr qint64 kMinuteMs = 61'000;

    QQueue<qint64> turns_; // of the last minute, and those to come
    qint64 closed_until_ = 0;
    int a_second_ = 5; // what an account has without the paid plan
    int a_minute_ = 50;
};

} // namespace fincept::trading
