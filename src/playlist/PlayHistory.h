#pragma once

#include <QList>
#include <QString>

namespace playlist {

struct HistoryEntry {
    QString folderPath;
    QString lastFileName;
    qint64 positionMs = 0;
    qint64 durationMs = 0;
    QString lastPlayedAt;
    bool watched = false;
};

class PlayHistory {
public:
    static PlayHistory &instance();

    bool load();

    QList<HistoryEntry> entries() const;
    HistoryEntry find(const QString &folderPath) const;

    void upsert(const HistoryEntry &entry);
    bool remove(const QString &folderPath);

    static QString normalizeFolder(const QString &path);

    QString historyFilePath() const;

private:
    PlayHistory() = default;
    bool save() const;

    QList<HistoryEntry> entries_;
};

} // namespace playlist
