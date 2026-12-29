#pragma once
// PopupQueue — which pop-up messages are on screen, which wait for a place and where they go:
// the rules of DesktopNotifier without its windows (tests/tst_popup_queue.cpp).
//
//  - A message on screen is never replaced. When there is no room the next one waits, and
//    the oldest then makes room after 6 seconds instead of 20.
//  - At most ten wait. What comes on top of that is counted, and the count is told last: a
//    scan with a hundred matches must not keep pop-ups coming for minutes.
//  - One event is told once, although an alert can arrive twice: as a desktop message and as
//    a notification of the bell.
//  - The message under the pointer stays, and no message moves while it is on screen.
//
// Times are milliseconds of a clock that never goes back.

#include <QList>
#include <QPoint>
#include <QRect>
#include <QSize>
#include <QString>

#include <algorithm>
#include <optional>
#include <utility>

namespace fincept::ui {

struct PopupMessage {
    int severity = 0; ///< ToastService::Severity
    QString title{};
    QString text{};
    /// The notification of the bell it shows. 0 = a desktop message, whose title is only the
    /// name of the terminal.
    int record_id = 0;
    /// Not a message, but this many that came while the line was full.
    int left_out = 0;
};

class PopupQueue {
  public:
    static constexpr qint64 kShowMs = 20'000;
    static constexpr qint64 kShowWhileOthersWaitMs = 6'000;
    static constexpr qint64 kAfterPointerMs = 2'000;
    static constexpr qint64 kSameEventMs = 5'000;
    static constexpr int kMaxWaiting = 10;

    /// Whether the two tell the same event. Two notifications of the bell never do: two
    /// orders filled alike are two fills.
    static bool same_event(const PopupMessage& a, const PopupMessage& b) {
        if (a.record_id != 0 && b.record_id != 0)
            return a.record_id == b.record_id;
        if (a.record_id == 0 && b.record_id == 0)
            return a.title == b.title && a.text == b.text;
        const PopupMessage& bell = a.record_id != 0 ? a : b;
        const PopupMessage& desktop = a.record_id != 0 ? b : a;
        return desktop.text == bell.text || desktop.text == bell.title + QLatin1Char('\n') + bell.text;
    }

    /// False, and nothing happens, when the event was told a moment ago.
    bool add(const PopupMessage& message, qint64 now) {
        told_.removeIf([now](const Told& t) { return now - t.at > kSameEventMs; });
        for (const Told& t : std::as_const(told_)) {
            if (same_event(t.message, message))
                return false;
        }
        told_.append({message, now});
        if (waiting_.size() < kMaxWaiting) {
            waiting_.append(message);
            return true;
        }
        if (waiting_.constLast().left_out == 0)
            waiting_.append(PopupMessage{});
        PopupMessage& rest = waiting_.last();
        ++rest.left_out;
        rest.severity = std::max(rest.severity, message.severity);
        return true;
    }

    bool has_waiting() const { return !waiting_.isEmpty(); }
    /// The message that shows next. Only while has_waiting().
    const PopupMessage& next() const { return waiting_.constFirst(); }
    /// next() is on screen now; returns its id.
    int show_next(qint64 now) {
        waiting_.removeFirst();
        shown_.append({++last_id_, now, 0, false});
        return last_id_;
    }

    void remove(int id) {
        shown_.removeIf([id](const Shown& s) { return s.id == id; });
    }

    /// The pointer came over the message, or left it.
    void hold(int id, bool held, qint64 now) {
        for (Shown& s : shown_) {
            if (s.id != id)
                continue;
            s.held = held;
            s.not_before = held ? 0 : now + kAfterPointerMs;
        }
    }

    /// Messages whose time is up.
    QList<int> expired(qint64 now) const {
        QList<int> out;
        for (const Shown& s : shown_) {
            if (!s.held && now >= leaves_at(s, kShowMs))
                out.append(s.id);
        }
        return out;
    }

    /// The oldest ones that may make room for those that wait, as many as wait.
    QList<int> giving_way(qint64 now) const {
        QList<int> out;
        for (const Shown& s : shown_) {
            if (out.size() >= waiting_.size())
                break;
            if (!s.held && now >= leaves_at(s, kShowWhileOthersWaitMs))
                out.append(s.id);
        }
        return out;
    }

    /// Milliseconds until something has to leave; -1 when nothing will by itself.
    qint64 next_change(qint64 now) const {
        qint64 at = -1;
        for (const Shown& s : shown_) {
            if (s.held)
                continue;
            const qint64 leaves = leaves_at(s, waiting_.isEmpty() ? kShowMs : kShowWhileOthersWaitMs);
            at = at < 0 ? leaves : std::min(at, leaves);
        }
        return at < 0 ? -1 : std::max<qint64>(0, at - now);
    }

  private:
    struct Shown {
        int id = 0;
        qint64 since = 0;
        qint64 not_before = 0; ///< the pointer just left it
        bool held = false;
    };
    struct Told {
        PopupMessage message;
        qint64 at = 0;
    };

    static qint64 leaves_at(const Shown& s, qint64 show_ms) { return std::max(s.since + show_ms, s.not_before); }

    QList<PopupMessage> waiting_;
    QList<Shown> shown_; ///< oldest first
    QList<Told> told_;
    int last_id_ = 0;
};

/// `text` as a pop-up shows it: at most `max_lines` lines and `max_chars` characters, cut at
/// a word, with "…" where something is missing.
inline QString popup_excerpt(const QString& text, int max_lines, int max_chars) {
    const QString whole = text.trimmed();
    QString out = whole;
    qsizetype end = -1;
    for (int line = 0; line < max_lines; ++line) {
        end = out.indexOf(QLatin1Char('\n'), end + 1);
        if (end < 0)
            break;
    }
    if (end >= 0)
        out.truncate(end);
    if (out.size() > max_chars) {
        const qsizetype space = out.lastIndexOf(QLatin1Char(' '), max_chars);
        out.truncate(space > max_chars / 2 ? space : max_chars);
        if (out.back().isHighSurrogate())
            out.chop(1);
    }
    return out.size() == whole.size() ? out : out.trimmed() + QChar(0x2026);
}

/// The rectangle pop-ups are laid out in, top right corner first: `window` (what is free of a
/// terminal window, empty when there is none) as far as it is on `screen`, or all of `screen`
/// when that leaves too little.
inline QRect popup_area(const QRect& window, const QRect& screen, const QSize& smallest) {
    const QRect visible = window.intersected(screen);
    return visible.width() >= smallest.width() && visible.height() >= smallest.height() ? visible : screen;
}

/// Where a pop-up of `size` goes: at the right edge of `area`, as high as those already on
/// screen (`taken`) leave room. Nothing when there is no room. In an area without any it
/// always gets a place, if need be in the corner.
inline std::optional<QPoint> popup_place(const QRect& area, const QSize& size, const QList<QRect>& taken, int margin) {
    const int x = std::max(area.left(), area.right() + 1 - margin - size.width());
    const int top = area.top() + margin;
    const bool empty =
        std::none_of(taken.cbegin(), taken.cend(), [&area](const QRect& r) { return r.intersects(area); });
    if (empty)
        return QPoint(x, std::max(area.top(), std::min(top, area.bottom() + 1 - size.height())));

    QList<int> tops{top};
    for (const QRect& r : taken)
        tops.append(r.bottom() + 1 + margin);
    std::sort(tops.begin(), tops.end());
    for (const int y : std::as_const(tops)) {
        const QRect place(QPoint(x, y), size);
        if (y < top || place.bottom() > area.bottom())
            continue;
        const QRect with_gap = place.adjusted(0, 1 - margin, 0, margin - 1);
        if (std::none_of(taken.cbegin(), taken.cend(), [&with_gap](const QRect& r) { return r.intersects(with_gap); }))
            return place.topLeft();
    }
    return std::nullopt;
}

} // namespace fincept::ui
