// src/screens/excel/FilePlaces.h
// Which row (or column) of its file each row (or column) of a sheet is. A save can only
// put changes back into the file while nothing the file holds has moved. QtCore only.
#pragma once

#include <QVector>

#include <algorithm>
#include <numeric>

namespace fincept::screens {

class FilePlaces {
  public:
    FilePlaces() = default;
    /// The file has content in its first `used` rows, all in place. `more_behind`: and in
    /// later ones, which were not loaded.
    explicit FilePlaces(int used, bool more_behind = false)
        : from_(std::max(used, 0)), used_(std::max(used, 0)), more_behind_(more_behind) {
        std::iota(from_.begin(), from_.end(), 0);
    }

    void insert(int at, int count) {
        if (at >= 0 && at < from_.size() && count > 0)
            from_.insert(at, count, -1);
    }

    /// Returns what the removed ones were, for put_back().
    QVector<int> remove(int at, int count) {
        if (at < 0 || at >= from_.size() || count <= 0)
            return {};
        const QVector<int> removed = from_.mid(at, count);
        from_.remove(at, removed.size());
        return removed;
    }

    void put_back(int at, const QVector<int>& removed) {
        if (at < 0 || at > from_.size())
            return;
        for (qsizetype i = 0; i < removed.size(); ++i)
            from_.insert(at + i, removed[i]);
    }

    /// True when something the file holds is no longer where the file has it. Rows added or
    /// deleted behind everything do not move anything.
    bool moved() const {
        if (more_behind_ && from_.size() != used_)
            return true;
        for (qsizetype i = 0; i < from_.size(); ++i)
            if (from_[i] >= 0 && from_[i] != i)
                return true;
        return false;
    }

    // For the recovery copy.
    const QVector<int>& places() const { return from_; }
    void set_places(const QVector<int>& places) { from_ = places; }

  private:
    QVector<int> from_; // -1 = not in the file
    int used_ = 0;
    bool more_behind_ = false;
};

} // namespace fincept::screens
