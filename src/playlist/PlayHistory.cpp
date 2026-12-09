#include "playlist/PlayHistory.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>

namespace playlist {

namespace {
// PlayHistory 非 QObject，统一在此处拼接错误文案
QString msgReadFailed(const QString &reason)
{
    return QStringLiteral("无法读取历史文件：%1").arg(reason);
}

QString msgCorrupted(const QString &reason, const QString &backup)
{
    return QStringLiteral("历史文件已损坏（%1），原文件已备份到：\n%2")
        .arg(reason, backup);
}
} // namespace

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

QString PlayHistory::load()
{
    QFile file(historyFilePath());
    if (!file.exists())
        return {};
    if (!file.open(QIODevice::ReadOnly))
        return msgReadFailed(file.errorString());

    const QByteArray data = file.readAll();
    file.close();

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        // 先备份再返回，避免后续保存把原文件覆盖成不可恢复状态
        const QString backup =
            historyFilePath() + QStringLiteral(".bad-") +
            QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
        QFile::copy(historyFilePath(), backup);
        return msgCorrupted(err.errorString(), backup);
    }

    const QJsonObject root = doc.object();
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
        // 新格式：childOrder 为 {相对目录: [子项名...]}
        const QJsonObject childOrder =
            o.value(QStringLiteral("childOrder")).toObject();
        for (auto it = childOrder.constBegin(); it != childOrder.constEnd(); ++it) {
            QStringList names;
            const QJsonArray arr2 = it.value().toArray();
            for (const auto &v2 : arr2)
                names << v2.toString();
            if (!names.isEmpty())
                e.childOrder.insert(it.key(), names);
        }
        // 兼容旧格式：fileOrder 为根目录一层的手动顺序
        const QJsonArray legacyOrder = o.value(QStringLiteral("fileOrder")).toArray();
        if (!legacyOrder.isEmpty() && !e.childOrder.contains(QString())) {
            QStringList names;
            for (const auto &v2 : legacyOrder)
                names << v2.toString();
            e.childOrder.insert(QString(), names);
        }
        if (!e.folderPath.isEmpty())
            entries_.append(e);
    }
    return {};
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
        if (!e.childOrder.isEmpty()) {
            QJsonObject order;
            for (auto it = e.childOrder.constBegin(); it != e.childOrder.constEnd();
                 ++it) {
                QJsonArray names;
                for (const auto &name : it.value())
                    names.append(name);
                if (!names.isEmpty())
                    order.insert(it.key(), names);
            }
            o[QStringLiteral("childOrder")] = order;
        }
        arr.append(o);
    }
    QJsonObject root;
    root[QStringLiteral("version")] = 1;
    root[QStringLiteral("entries")] = arr;

    // QSaveFile：写临时文件后原子替换，避免写到一半崩溃损坏历史
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return file.commit();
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

bool PlayHistory::setChildOrder(const QString &folderPath, const QString &relDir,
                                const QStringList &order)
{
    const QString key = normalizeFolder(folderPath);
    for (auto &e : entries_) {
        if (e.folderPath != key)
            continue;
        e.childOrder.insert(relDir, order);
        return save();
    }
    return false;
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
