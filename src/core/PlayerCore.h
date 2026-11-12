#pragma once

#include "core/AudioOutput.h"
#include "core/FFmpegUtils.h"
#include "core/PacketQueue.h"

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

signals:
    void positionChanged(qint64 ms);
    void durationChanged(qint64 ms);
    void stateChanged(bool playing);
    void endOfMedia();
    void errorOccurred(const QString &message);
    void speedChanged(double speed);

private:
    void demuxLoop();
    void videoLoop();
    void audioLoop();

    void startThreads();
    void stopThreads();
    void doSeek(qint64 ms);

    double masterClock() const;
    double videoClockBase() const;
    void updatePosition();

    // 打开/关闭
    FormatContextPtr fmt_;
    CodecContextPtr videoCodec_;
    CodecContextPtr audioCodec_;
    SwrPtr swr_;
    int videoStream_ = -1;
    int audioStream_ = -1;
    double durationSec_ = 0.0;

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
