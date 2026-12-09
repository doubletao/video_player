#pragma once

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

namespace playlist {

struct HistoryEntry {
    QString folderPath;
    QString lastFileName;  // 相对 folderPath 的路径（含 "/"）；旧数据为纯文件名
    // 相对目录路径（"" 为根）→ 该层子项名顺序；空 = 自然排序
    QMap<QString, QStringList> childOrder;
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
    // 仅更新某一层的手动顺序，不改变历史排序（区别于 upsert 的置顶语义）
    bool setChildOrder(const QString &folderPath, const QString &relDir,
                       const QStringList &order);
    bool remove(const QString &folderPath);

    static QString normalizeFolder(const QString &path);

    QString historyFilePath() const;

private:
    PlayHistory() = default;
    bool save() const;

    QList<HistoryEntry> entries_;
};

} // namespace playlist
