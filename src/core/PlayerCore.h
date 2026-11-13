#pragma once

#include "core/AudioOutput.h"
#include "core/FFmpegUtils.h"
#include "core/PacketQueue.h"
#include "core/SubtitleProcessor.h"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

class VideoRenderer;

namespace media {

struct TrackInfo {
    int index = -1;
    QString title;
    QString language;

    QString displayLabel() const
    {
        if (!title.isEmpty())
            return title;
        if (!language.isEmpty())
            return QStringLiteral("%1 (%2)").arg(index).arg(language);
        return QStringLiteral("Track %1").arg(index);
    }
};

// 播放控制中枢：demux / video / audio 三线程 + 音频主时钟
class PlayerCore : public QObject {
    Q_OBJECT
public:
    explicit PlayerCore(QObject *parent = nullptr);
    ~PlayerCore() override;

    bool open(const QString &path);
    void close();

    void play();
    void pause();
    void toggle();
    bool isPaused() const { return paused_; }

    // 毫秒
    void seek(qint64 ms);
    void seekRelative(qint64 deltaMs);
    qint64 positionMs() const;
    qint64 durationMs() const;

    // 倍速 0.25-4.0
    void setSpeed(double speed);
    double speed() const { return speed_.load(); }

    void setRenderer(VideoRenderer *renderer) { renderer_ = renderer; }

    // ---- 音轨 ----
    QList<TrackInfo> audioTracks() const;
    int currentAudioTrack() const { return audioStream_.load(); }
    // streamIndex 须为容器内音频流；异步生效（音频线程切换）
    void setAudioTrack(int streamIndex);

    // ---- 字幕 ----
    QList<TrackInfo> subtitleTracks() const; // 仅内嵌轨
    int currentSubtitleTrack() const { return subtitleStream_.load(); }
    // -1 = 关闭；>=0 内嵌轨索引；异步生效（demux 线程切换）
    void setSubtitleTrack(int streamIndex);
    // 外挂字幕（主线程）；成功返回 true
    bool loadExternalSubtitle(const QString &path);
    void clearExternalSubtitle();
    bool hasExternalSubtitle() const;
    // 按毫秒查询当前字幕文本（测试/调试）
    QString subtitleTextAt(qint64 ms) const;
    QString externalSubtitlePath() const { return externalSubPath_; }

signals:
    void positionChanged(qint64 ms);
    void durationChanged(qint64 ms);
    void stateChanged(bool playing);
    void endOfMedia();
    void errorOccurred(const QString &message);
    void speedChanged(double speed);
    void subtitleTextChanged(const QString &text);
    void tracksChanged();

private:
    void demuxLoop();
    void videoLoop();
    void audioLoop();

    void startThreads();
    void stopThreads();
    void doSeek(qint64 ms);
    bool openCodecContext(int streamIndex, CodecContextPtr &out);
    void decodeEmbeddedSubtitle(AVPacket *pkt);
    void refreshSubtitle();
    void autoLoadExternalSubtitle(const QString &videoPath);

    double masterClock() const;
    double videoClockBase() const;
    void updatePosition();

    // 打开/关闭
    FormatContextPtr fmt_;
    CodecContextPtr videoCodec_;
    CodecContextPtr audioCodec_;
    CodecContextPtr subCodec_;
    SwrPtr swr_;
    int videoStream_ = -1;
    // 线程间共享：demux 读路由，audio/demux 线程写切换
    std::atomic<int> audioStream_{-1};
    std::atomic<int> subtitleStream_{-1};
    double durationSec_ = 0.0;
    QString externalSubPath_;

    // 字幕状态（外挂查询主线程，内嵌 demux 追加，均有锁）
    SubtitleProcessor subtitleProc_;
    QString lastSubText_;

    // 线程
    PacketQueue videoPackets_;
    PacketQueue audioPackets_;
    std::thread demuxThread_;
    std::thread videoThread_;
    std::thread audioThread_;
    std::atomic<bool> quit_{false};
    std::atomic<bool> eof_{false};
    std::atomic<bool> seekRequested_{false};
    std::atomic<qint64> seekTargetMs_{0};
    // seek 代数：doSeek 只清除同代请求，避免覆盖期间新到的 seek
    std::atomic<quint64> seekGen_{0};
    // 音轨切换请求：-1 = 无；由 audioLoop 消费
    std::atomic<int> pendingAudioStream_{-1};
    // 字幕轨切换请求：-2 = 无，-1 = 关闭，>=0 = 流索引；由 demuxLoop 消费
    std::atomic<int> pendingSubtitleStream_{-2};
    std::mutex seekMutex_;
    std::condition_variable seekCv_;

    // 状态
    std::atomic<bool> paused_{true};
    std::atomic<bool> playing_{false};
    std::atomic<double> speed_{1.0};
    // 音频线程待应用的倍速（避免跨线程直接操作 filter）
    std::atomic<double> pendingAudioSpeed_{1.0};

    // 时钟：外部时钟 × 倍速为主
    AudioOutput *audioOut_ = nullptr;
    double extBasePts_ = 0.0; // 外部时钟基准 pts（秒）
    QElapsedTimer extTimer_;  // 播放中累计
    mutable std::mutex clockMutex_;

    // 视频同步用：最近呈现帧的 pts
    std::atomic<bool> rendererReady_{false};
    VideoRenderer *renderer_ = nullptr;

    QTimer *posTimer_ = nullptr;
    bool hasAudio_ = false;
    bool hasVideo_ = false;
};

} // namespace media
