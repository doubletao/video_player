#pragma once

#include <QString>
#include <QVector>
#include <mutex>

namespace media {

struct SubtitleCue {
    qint64 startMs = 0;
    qint64 endMs = 0;
    QString text;
};

// 外挂 SRT/ASS/SSA 解析 + 内嵌字幕 cue 存储；按主时钟时间查询
// 线程安全：demux 可能追加内嵌 cue，主线程查询
class SubtitleProcessor {
public:
    // 解析外挂文件（按扩展名分派），成功返回 true
    bool loadFile(const QString &path);
    void clearExternal();
    void clearEmbedded();
    void clearAll();

    // 外挂轨 cue（打开新文件时整体替换）
    void setExternalCues(QVector<SubtitleCue> cues);
    // 内嵌轨 cue（demux 线程解码后追加；seek 时 clearEmbedded）
    void appendEmbeddedCue(const SubtitleCue &cue);

    // 按毫秒时间查询当前应显示文本；无匹配返回空
    QString textAt(qint64 ms) const;

    bool hasExternal() const;
    bool hasEmbedded() const;
    int externalCount() const;
    int embeddedCount() const;

private:
    QString queryList(const QVector<SubtitleCue> &cues, qint64 ms) const;

    mutable std::mutex mutex_;
    QVector<SubtitleCue> external_;
    QVector<SubtitleCue> embedded_;
};

} // namespace media
