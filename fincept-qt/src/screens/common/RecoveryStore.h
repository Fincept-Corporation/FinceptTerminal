// src/screens/common/RecoveryStore.h
// Copies of documents with unsaved changes, one folder each. A copy stays until its document
// is saved or the user gives the changes up. The spreadsheet and the notebook each keep their
// own store. QtCore only.
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QMutex>
#include <QString>
#include <QVector>

#include <utility>

namespace fincept::screens {

class RecoveryStore {
  public:
    struct Copy {
        QString id;
        QString title; ///< what the user knows the document as
        QString path;  ///< the file it came from, empty = it never had one
        QDateTime saved_at;
    };
    using Files = QVector<std::pair<QString, QByteArray>>; ///< file name, contents

    explicit RecoveryStore(const QString& folder);

    static QString new_id();

    /// Complete copies, newest first.
    QVector<Copy> copies() const;
    bool find(const QString& id, Copy* copy) const;
    QByteArray read(const QString& id, const QString& name) const;
    /// Writes the files, each replaced as a whole, and then marks the copy complete.
    bool write(const Copy& copy, const Files& files) const;
    bool remove(const QString& id) const;

    // The panel that works on a copy holds it, so that no two panels open or write the same one.
    // GUI thread only.
    bool hold(const QString& id) const; ///< false when another panel has it, or there is no such id
    void let_go(const QString& id) const;
    bool is_held(const QString& id) const;

  private:
    QString path_of(const QString& id, const QString& name = {}) const; // empty for an id that is none
    QString folder_;
};

/// Writes one document's copy from any thread: an older state never replaces a newer one, and
/// nothing is written once the copy has been removed.
class RecoveryWriter {
  public:
    RecoveryWriter(const RecoveryStore& store, const QString& id) : store_(store), id_(id) {}

    const QString& id() const { return id_; }
    bool write(quint64 revision, const QString& title, const QString& path, const RecoveryStore::Files& files);
    void remove();

  private:
    const RecoveryStore store_;
    const QString id_;
    QMutex mutex_;
    quint64 newest_ = 0;
    bool removed_ = false;
};

} // namespace fincept::screens
