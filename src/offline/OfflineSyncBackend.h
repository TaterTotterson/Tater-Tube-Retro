#pragma once

#include <QObject>
#include <QFutureWatcher>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
#include <memory>

class OfflineSyncBackend : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool syncing READ syncing NOTIFY syncingChanged)
public:
    explicit OfflineSyncBackend(const QString &dataRoot, QObject *parent = nullptr);
    ~OfflineSyncBackend() override;
    bool syncing() const { return m_syncing; }
    Q_INVOKABLE QVariantList selections() const;
    Q_INVOKABLE QVariantList library() const;
    Q_INVOKABLE bool selected(const QVariantMap &item) const;
    Q_INVOKABLE bool toggle(const QVariantMap &item);
    Q_INVOKABLE void loadGames(const QString &system = {});
    Q_INVOKABLE void sync();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool clearAll();

signals:
    void selectionsChanged();
    void gamesLoaded(const QVariantList &games);
    void syncProgress(const QString &title, const QString &phase, qint64 done,
                      qint64 total, int item, int count);
    void syncFinished(const QString &message);
    void syncingChanged();

private:
    QString selectionPath() const;
    QString mediaPath(const QVariantMap &item) const;
    QString itemKey(const QVariantMap &item) const;
    bool save(const QVariantList &items) const;
    QString m_dataRoot;
    bool m_syncing = false;
    std::shared_ptr<std::atomic_bool> m_cancel;
    QFutureWatcher<void> m_watcher;
    QFutureWatcher<void> m_gamesWatcher;
};
