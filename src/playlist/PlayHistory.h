#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace playlist {

struct HistoryEntry {
    QString folderPath;
    QString lastFileName;
    QStringList fileOrder; // 手动调整后的播放顺序（文件名）；空 = 自然排序
    qint64 positionMs = 0;
    qint64 durationMs = 0;
    QString lastPlayedAt;
    bool watched = false;
};

class PlayHistory {
public:
    static PlayHistory &instance();

    // 成功（含文件不存在）返回空串，失败返回错误说明；
    // 历史文件损坏时会先备份原文件，避免后续保存覆盖
    QString load();

    QList<HistoryEntry> entries() const;
    HistoryEntry find(const QString &folderPath) const;

    void upsert(const HistoryEntry &entry);
    // 仅更新手动顺序，不改变历史排序（区别于 upsert 的置顶语义）
    bool setFileOrder(const QString &folderPath, const QStringList &order);
    bool remove(const QString &folderPath);

    static QString normalizeFolder(const QString &path);

    QString historyFilePath() const;

private:
    PlayHistory() = default;
    bool save() const;

    QList<HistoryEntry> entries_;
};

} // namespace playlist
