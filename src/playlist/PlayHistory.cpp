#include "playlist/PlayHistory.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace playlist {

PlayHistory &PlayHistory::instance()
{
    static PlayHistory history;
    return history;
}

QString PlayHistory::normalizeFolder(const QString &path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

QString PlayHistory::historyFilePath() const
{
    // exe 同级 config/ 目录，与 config.json 同处
    return QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("config/history.json"));
}

bool PlayHistory::load()
{
    QFile file(historyFilePath());
    if (!file.exists())
        return true;
    if (!file.open(QIODevice::ReadOnly))
        return false;

    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    entries_.clear();
    const QJsonArray arr = root.value(QStringLiteral("entries")).toArray();
    entries_.reserve(arr.size());
    for (const auto &v : arr) {
        const QJsonObject o = v.toObject();
        HistoryEntry e;
        e.folderPath = o.value(QStringLiteral("folderPath")).toString();
        e.lastFileName = o.value(QStringLiteral("lastFileName")).toString();
        e.positionMs =
            static_cast<qint64>(o.value(QStringLiteral("positionMs")).toDouble());
        e.durationMs =
            static_cast<qint64>(o.value(QStringLiteral("durationMs")).toDouble());
        e.lastPlayedAt = o.value(QStringLiteral("lastPlayedAt")).toString();
        e.watched = o.value(QStringLiteral("watched")).toBool();
        if (!e.folderPath.isEmpty())
            entries_.append(e);
    }
    return true;
}

bool PlayHistory::save() const
{
    const QString path = historyFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonArray arr;
    for (const auto &e : entries_) {
        QJsonObject o;
        o[QStringLiteral("folderPath")] = e.folderPath;
        o[QStringLiteral("lastFileName")] = e.lastFileName;
        o[QStringLiteral("positionMs")] = static_cast<double>(e.positionMs);
        o[QStringLiteral("durationMs")] = static_cast<double>(e.durationMs);
        o[QStringLiteral("lastPlayedAt")] = e.lastPlayedAt;
        o[QStringLiteral("watched")] = e.watched;
        arr.append(o);
    }
    QJsonObject root;
    root[QStringLiteral("version")] = 1;
    root[QStringLiteral("entries")] = arr;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return true;
}

QList<HistoryEntry> PlayHistory::entries() const
{
    return entries_;
}

HistoryEntry PlayHistory::find(const QString &folderPath) const
{
    const QString key = normalizeFolder(folderPath);
    for (const auto &e : entries_) {
        if (e.folderPath == key)
            return e;
    }
    HistoryEntry e;
    e.folderPath = key;
    return e;
}

void PlayHistory::upsert(const HistoryEntry &entry)
{
    HistoryEntry e = entry;
    e.folderPath = normalizeFolder(e.folderPath);
    if (e.folderPath.isEmpty())
        return;

    int existing = -1;
    for (int i = 0; i < entries_.size(); ++i) {
        if (entries_[i].folderPath == e.folderPath) {
            existing = i;
            break;
        }
    }
    if (existing >= 0)
        entries_.removeAt(existing);
    entries_.prepend(e);
    save();
}

bool PlayHistory::remove(const QString &folderPath)
{
    const QString key = normalizeFolder(folderPath);
    bool removed = false;
    for (int i = entries_.size() - 1; i >= 0; --i) {
        if (entries_[i].folderPath == key) {
            entries_.removeAt(i);
            removed = true;
        }
    }
    if (!removed)
        return false;
    return save();
}

} // namespace playlist
