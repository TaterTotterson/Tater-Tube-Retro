#include "OfflineSyncBackend.h"
#include "modules/retro/GameServer.h"
#include "modules/retro/RomCache.h"

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSaveFile>
#include <QRegularExpression>
#include <QSet>
#include <QStorageInfo>
#include <QThread>
#include <QTimer>
#include <QUrlQuery>
#include <QVector>
#include <QtConcurrent>
#include <algorithm>
#include <functional>

namespace {
constexpr qint64 kReserve = 128LL * 1024 * 1024;
constexpr qint64 kMaxManifest = 4LL * 1024 * 1024;

struct Connection {
    QUrl base;
    QByteArray token;
    bool valid() const { return base.isValid() && !base.host().isEmpty() && !token.isEmpty(); }
};

Connection connectionFor(const QString &dataRoot) {
    QFile file(dataRoot + "/config.json");
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxManifest) return {};
    const auto modules = QJsonDocument::fromJson(file.readAll()).object().value("modules").toObject();
    const auto cfg = modules.value("com.240mp.usenet").toObject();
    QString text = cfg.value("tater_server_url").toString().trimmed();
    if (!text.contains("://")) text.prepend("http://");
    QUrl url(text);
    if (url.path().endsWith("/api")) url.setPath(url.path().left(url.path().size() - 4));
    url.setQuery(QString());
    return {url, cfg.value("tater_server_token").toString().trimmed().toUtf8()};
}

QUrl route(const Connection &connection, const QString &path) {
    return connection.base.resolved(QUrl(path));
}

struct Reply {
    int status = 0;
    QByteArray bytes;
    QString error;
};

Reply jsonRequest(QNetworkAccessManager &manager, const Connection &connection,
                  const QString &path, const QJsonObject *body = nullptr) {
    QNetworkRequest req(route(connection, path));
    req.setRawHeader("Authorization", "Bearer " + connection.token);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setTransferTimeout(20'000);
    QNetworkReply *reply = nullptr;
    if (body) {
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        reply = manager.post(req, QJsonDocument(*body).toJson(QJsonDocument::Compact));
    } else reply = manager.get(req);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    Reply result;
    result.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    result.bytes = reply->readAll();
    if (reply->error() != QNetworkReply::NoError || result.status < 200 || result.status >= 300)
        result.error = QStringLiteral("Server request failed (%1).").arg(result.status);
    reply->deleteLater();
    return result;
}

QJsonObject responseData(const Reply &reply) {
    if (!reply.error.isEmpty() || reply.bytes.size() > kMaxManifest) return {};
    const auto doc = QJsonDocument::fromJson(reply.bytes);
    if (!doc.isObject() || !doc.object().value("success").toBool()) return {};
    return doc.object().value("data").toObject();
}

bool download(QNetworkAccessManager &manager, const Connection &connection,
              const QString &path, const QString &destination, qint64 expected,
              const std::shared_ptr<std::atomic_bool> &cancel,
              const std::function<void(qint64, qint64)> &progress, QString &error) {
    QDir().mkpath(QFileInfo(destination).absolutePath());
    QSaveFile file(destination);
    if (!file.open(QIODevice::WriteOnly)) { error = "Could not write offline video."; return false; }
    QNetworkRequest req(route(connection, path));
    req.setRawHeader("Authorization", "Bearer " + connection.token);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setTransferTimeout(45'000);
    QNetworkReply *reply = manager.get(req);
    qint64 received = 0;
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [&] {
        const QByteArray block = reply->readAll();
        if (received + block.size() > expected || file.write(block) != block.size()) {
            error = "Offline transfer was incomplete or storage is full.";
            reply->abort();
            return;
        }
        received += block.size();
        if (progress) progress(received, expected);
    });
    QTimer cancelTimer;
    cancelTimer.setInterval(150);
    QObject::connect(&cancelTimer, &QTimer::timeout, reply, [reply, cancel] {
        if (cancel->load()) reply->abort();
    });
    cancelTimer.start();
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    cancelTimer.stop();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const qint64 length = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
    if (cancel->load()) error = "Offline sync canceled.";
    else if (error.isEmpty() && (reply->error() != QNetworkReply::NoError || status != 200 ||
                                  received != expected || length != expected))
        error = "Offline video transfer did not match the prepared file.";
    reply->deleteLater();
    if (!error.isEmpty()) { file.cancelWriting(); return false; }
    if (!file.commit()) { error = "Could not save the offline video."; return false; }
    return true;
}

} // namespace

OfflineSyncBackend::OfflineSyncBackend(const QString &dataRoot, QObject *parent)
    : QObject(parent), m_dataRoot(dataRoot) {}

OfflineSyncBackend::~OfflineSyncBackend() {
    cancel();
    m_watcher.waitForFinished();
    m_gamesWatcher.waitForFinished();
}

QString OfflineSyncBackend::selectionPath() const { return m_dataRoot + "/offline/selections.json"; }

QString OfflineSyncBackend::itemKey(const QVariantMap &item) const {
    const QString category = item.value("categoryId").toString();
    const QString path = item.value("path").toString();
    if (category.startsWith("local:") && !path.isEmpty())
        return "M:" + category + ':' + QString::number(item.value("sourceIndex").toInt()) + ':' + path;
    const QString system = item.value("system").toString();
    const QString id = item.value("id").toString();
    if (!system.isEmpty() && GameServer::validId(id)) return "G:" + system + ':' + id;
    return {};
}

QString OfflineSyncBackend::mediaPath(const QVariantMap &item) const {
    const QString key = itemKey(item);
    if (!key.startsWith("M:")) return {};
    const QByteArray digest = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex();
    return m_dataRoot + "/offline/media/" + QString::fromLatin1(digest) + ".mp4";
}

QVariantList OfflineSyncBackend::selections() const {
    QFile file(selectionPath());
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxManifest) return {};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    return doc.isObject() ? doc.object().value("items").toArray().toVariantList() : QVariantList{};
}

bool OfflineSyncBackend::save(const QVariantList &items) const {
    QDir().mkpath(QFileInfo(selectionPath()).absolutePath());
    QSaveFile file(selectionPath());
    if (!file.open(QIODevice::WriteOnly)) return false;
    const QByteArray data = QJsonDocument(QJsonObject{{"version", 1},
        {"items", QJsonArray::fromVariantList(items)}}).toJson(QJsonDocument::Compact);
    return data.size() <= kMaxManifest && file.write(data) == data.size() && file.commit();
}

bool OfflineSyncBackend::selected(const QVariantMap &item) const {
    const QString key = itemKey(item);
    if (key.isEmpty()) return false;
    for (const auto &value : selections())
        if (!value.toMap().value("retained").toBool() && itemKey(value.toMap()) == key) return true;
    return false;
}

bool OfflineSyncBackend::toggle(const QVariantMap &item) {
    if (m_syncing) return false;
    const QString key = itemKey(item);
    const QString mediaType = item.value("mediaType").toString();
    if (key.isEmpty() || (key.startsWith("M:") &&
        (mediaType != "movie" && mediaType != "episode" || item.value("streamUrl").toString().isEmpty())))
        return false;
    QVariantList items = selections();
    bool removed = false;
    for (auto it = items.begin(); it != items.end(); ++it) {
        if (itemKey(it->toMap()) == key) {
            QVariantMap stored = it->toMap();
            if (stored.value("retained").toBool()) {
                stored.remove("retained");
                *it = stored;
            } else if (!key.startsWith("M:") && stored.value("complete").toBool()) {
                stored["retained"] = true;
                *it = stored;
            } else items.erase(it);
            removed = true;
            break;
        }
    }
    if (!removed) {
        if (items.size() >= 512) return false;
        QVariantMap saved = item;
        saved.remove("children");
        saved["complete"] = false;
        saved.remove("localPath");
        items.append(saved);
    }
    if (!save(items)) return false;
    emit selectionsChanged();
    return true;
}

QVariantList OfflineSyncBackend::library() const {
    QVariantList ready;
    QSet<QString> games;
    for (const auto &value : selections()) {
        QVariantMap item = value.toMap();
        if (!item.value("complete").toBool()) continue;
        const QString path = item.value("categoryId").toString().startsWith("local:") ?
            mediaPath(item) : item.value("localPath").toString();
        if (!QFileInfo(path).isFile()) continue;
        if (item.value("categoryId").toString().startsWith("local:")) {
            if (QFileInfo(path).size() != item.value("offlineBytes").toLongLong()) continue;
            item["streamUrl"] = QUrl::fromLocalFile(path).toString();
            item["offline"] = true;
            item["viewOffset"] = 0;
            item["viewOffsetSeconds"] = 0;
        } else games.insert(itemKey(item));
        ready.append(item);
    }
    // Game Center and Sync Offline share the same download cache. Build this
    // part from files on disk so games remain visible after selections clear.
    for (const auto &value : GameServer(m_dataRoot).installedGames()) {
        const QVariantMap item = value.toMap();
        if (games.contains(itemKey(item))) continue;
        games.insert(itemKey(item));
        ready.append(item);
    }
    return ready;
}

void OfflineSyncBackend::loadGames(const QString &system) {
    if (m_gamesWatcher.isRunning()) return;
    const QString root = m_dataRoot;
    m_gamesWatcher.setFuture(QtConcurrent::run([this, root, system] {
        GameServer server(root);
        const QVariantMap catalog = server.catalog(true);
        const QVariantMap labels = catalog.value("labels").toMap();
        QVariantList rows;
        if (system.isEmpty()) {
            QSet<QString> systems;
            for (const auto &value : catalog.value("games").toList()) {
                const QString name = value.toMap().value("system").toString();
                if (name.isEmpty() || systems.contains(name)) continue;
                systems.insert(name);
                const QString title = labels.value(name).toString().trimmed();
                rows.append(QVariantMap{{"title", title.isEmpty() ? name.toUpper() : title},
                                        {"system", name}, {"folder", true}});
            }
        } else {
            for (const auto &value : catalog.value("games").toList()) {
                const QVariantMap item = value.toMap();
                if (item.value("system").toString() == system) rows.append(item);
            }
        }
        QMetaObject::invokeMethod(this, [this, rows] { emit gamesLoaded(rows); }, Qt::QueuedConnection);
    }));
}

void OfflineSyncBackend::cancel() {
    if (m_cancel) m_cancel->store(true);
}

bool OfflineSyncBackend::clearAll() {
    if (m_syncing) return false;
    const QDir media(m_dataRoot + "/offline/media");
    const QRegularExpression generatedName("^[0-9a-f]{64}\\.mp4$");
    for (const QFileInfo &file : media.entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) {
        if (generatedName.match(file.fileName()).hasMatch() && !QFile::remove(file.absoluteFilePath()))
            return false;
    }
    QVariantList retained;
    for (const auto &value : selections()) {
        QVariantMap item = value.toMap();
        if (!itemKey(item).startsWith("G:") || !item.value("complete").toBool() ||
            !QFileInfo(item.value("localPath").toString()).isFile()) continue;
        item["retained"] = true;
        retained.append(item);
    }
    if (!save(retained)) return false;
    emit selectionsChanged();
    return true;
}

void OfflineSyncBackend::sync() {
    if (m_syncing) return;
    QVariantList chosen;
    for (const auto &value : selections())
        if (!value.toMap().value("retained").toBool()) chosen.append(value);
    if (chosen.isEmpty()) { emit syncFinished("Select movies, episodes, or games first."); return; }
    const Connection connection = connectionFor(m_dataRoot);
    if (!connection.valid()) { emit syncFinished("Pair with Tater Tube Server before syncing."); return; }
    m_syncing = true;
    emit syncingChanged();
    m_cancel = std::make_shared<std::atomic_bool>(false);
    const auto cancelFlag = m_cancel;
    const QString root = m_dataRoot;
    m_watcher.setFuture(QtConcurrent::run([this, chosen, connection, cancelFlag, root] {
        QNetworkAccessManager manager;
        GameServer gameServer(root);
        const QVariantMap catalog = gameServer.catalog(true);
        const QVariantList games = catalog.value("games").toList();
        QVariantList updated = selections();
        struct MediaJob { QString id; qint64 size = 0; };
        QVector<MediaJob> jobs(chosen.size());
        qint64 needed = 0;
        QString error;
        auto progress = [this, &chosen](int index, const QString &phase, qint64 done, qint64 total) {
            const QString title = chosen[index].toMap().value("title").toString();
            QMetaObject::invokeMethod(this, [=] {
                emit syncProgress(title, phase, done, total, index + 1, chosen.size());
            }, Qt::QueuedConnection);
        };
        for (int i = 0; i < chosen.size() && error.isEmpty() && !cancelFlag->load(); ++i) {
            const QVariantMap item = chosen[i].toMap();
            if (item.value("complete").toBool()) {
                const QString path = item.value("categoryId").toString().startsWith("local:") ?
                    mediaPath(item) : item.value("localPath").toString();
                if (QFileInfo(path).isFile()) continue;
            }
            if (item.value("categoryId").toString().startsWith("local:")) {
                progress(i, "Preparing offline video", 0, 0);
                const QJsonObject body{{"categoryId", item.value("categoryId").toString()},
                    {"source", item.value("sourceIndex").toInt()}, {"path", item.value("path").toString()},
                    {"profile", "desktop"}};
                QJsonObject data = responseData(jsonRequest(manager, connection,
                    "/api/v1/player/offline/media", &body));
                const QString id = data.value("id").toString();
                if (id.size() != 64) { error = "Server could not prepare the offline video."; break; }
                for (int attempt = 0; attempt < 28'800 && !cancelFlag->load(); ++attempt) {
                    if (data.value("state").toString() == "ready") break;
                    if (data.value("state").toString() == "failed") {
                        error = data.value("error").toString("Video conversion failed."); break;
                    }
                    progress(i, "Transcoding on server", data.value("bytes").toInteger(), 0);
                    QThread::msleep(500);
                    data = responseData(jsonRequest(manager, connection,
                        "/api/v1/player/offline/media/" + id));
                    if (data.isEmpty()) { error = "Lost the server during video preparation."; break; }
                }
                if (!error.isEmpty()) break;
                if (data.value("state").toString() != "ready") { error = "Video preparation timed out."; break; }
                const qint64 size = data.value("size").toInteger();
                if (size <= 0) { error = "Server did not report the video size."; break; }
                jobs[i] = {id, size};
                needed += size;
            } else {
                QVariantMap match;
                for (const auto &value : games) if (value.toMap().value("id") == item.value("id")) {
                    match = value.toMap(); break;
                }
                if (match.isEmpty()) { error = "A selected game is missing from the server."; break; }
                const QVariantList files = match.value("files").toList();
                const QByteArray fingerprint = QCryptographicHash::hash(gameServer.base.toUtf8() +
                    QJsonDocument::fromVariant(files).toJson(QJsonDocument::Compact),
                    QCryptographicHash::Sha256).toHex();
                const QString gameRoot = root + "/rom-cache/files/server/" + QString::fromLatin1(fingerprint);
                for (const auto &value : files) {
                    const QVariantMap file = value.toMap();
                    const QString name = file.value("name").toString();
                    const qint64 size = file.value("size").toLongLong();
                    if (size < 0 || !GameServer::safePath(name)) {
                        error = "A selected game has invalid file details."; break;
                    }
                    const QFileInfo cached(gameRoot + '/' + name);
                    if (!cached.isFile() || cached.size() != size) needed += size;
                }
            }
        }
        if (cancelFlag->load()) error = "Offline sync canceled.";
        if (error.isEmpty()) {
            QStorageInfo disk(root);
            RomCache cache(root);
            const qint64 free = disk.bytesAvailable();
            const qint64 managed = cache.summary().value("used").toLongLong();
            qint64 pinned = 0;
            for (const auto &value : chosen) {
                const QVariantMap item = value.toMap();
                if (item.value("categoryId").toString().startsWith("local:")) continue;
                QVariantMap match;
                for (const auto &game : games) if (game.toMap().value("id") == item.value("id")) {
                    match = game.toMap(); break;
                }
                const QVariantList files = match.value("files").toList();
                const QByteArray fingerprint = QCryptographicHash::hash(gameServer.base.toUtf8() +
                    QJsonDocument::fromVariant(files).toJson(QJsonDocument::Compact),
                    QCryptographicHash::Sha256).toHex();
                const QString gameRoot = root + "/rom-cache/files/server/" + QString::fromLatin1(fingerprint);
                for (const auto &entry : files) {
                    const QVariantMap file = entry.toMap();
                    const QString name = file.value("name").toString();
                    const QFileInfo cached(gameRoot + '/' + name);
                    if (GameServer::safePath(name) && cached.isFile() &&
                        cached.size() == file.value("size").toLongLong()) pinned += cached.size();
                }
            }
            if (!disk.isValid() || free < 0 || needed > free + qMax(qint64(0), managed-pinned) - kReserve)
                error = "Not enough space for these selections, even after removing older Retro downloads.";
        }
        for (int i = 0; i < chosen.size() && error.isEmpty() && !cancelFlag->load(); ++i) {
            QVariantMap item = chosen[i].toMap();
            if (item.value("complete").toBool()) {
                const QString path = item.value("categoryId").toString().startsWith("local:") ?
                    mediaPath(item) : item.value("localPath").toString();
                if (QFileInfo(path).isFile()) continue;
            }
            if (!jobs[i].id.isEmpty()) {
                RomCache cache(root);
                QString spaceError;
                QStringList pinned;
                for (const auto &value : chosen) {
                    const QString path = value.toMap().value("localPath").toString();
                    if (!path.isEmpty()) pinned.append(path);
                }
                if (!cache.makeRoom(jobs[i].size, pinned, &spaceError)) {
                    error = spaceError; break;
                }
                progress(i, "Downloading offline video", 0, jobs[i].size);
                if (!download(manager, connection, "/api/v1/player/offline/media/" + jobs[i].id + "/file",
                              mediaPath(item), jobs[i].size, cancelFlag,
                              [&](qint64 done, qint64 total) { progress(i, "Downloading offline video", done, total); }, error))
                    break;
                item["offlineBytes"] = jobs[i].size;
            } else {
                QVariantMap match;
                for (const auto &value : games) if (value.toMap().value("id") == item.value("id")) {
                    match = value.toMap(); break;
                }
                progress(i, "Downloading game", 0, 0);
                match["offline"] = true;
                const QVariantMap prepared = gameServer.prepare(match, {}, {}, {},
                    [cancelFlag] { return cancelFlag->load(); },
                    [&](qint64 done, qint64 total) { progress(i, "Downloading game", done, total); });
                if (prepared.contains("error")) { error = prepared.value("error").toString(); break; }
                item["localPath"] = prepared.value("path").toString();
            }
            item["complete"] = true;
            for (auto &entry : updated) {
                if (itemKey(entry.toMap()) == itemKey(item)) { entry = item; break; }
            }
            if (!save(updated)) { error = "Could not save the offline library."; break; }
        }
        if (cancelFlag->load()) error = "Offline sync canceled.";
        const QString message = error.isEmpty() ?
            QStringLiteral("Offline sync complete: %1 items ready.").arg(chosen.size()) : error;
        QMetaObject::invokeMethod(this, [this, message] {
            m_syncing = false;
            emit syncingChanged();
            emit selectionsChanged();
            emit syncFinished(message);
        }, Qt::QueuedConnection);
    }));
}
