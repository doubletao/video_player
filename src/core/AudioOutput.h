#pragma once

#include <QAudioOutput>
#include <QByteArray>
#include <QIODevice>
#include <QMutex>
#include <QObject>
#include <QAudioFormat>

namespace media {

// 推模式 PCM 环形缓冲 + QAudioOutput；音频线程 writePCM，设备线程消费
class AudioOutput : public QObject {
    Q_OBJECT
public:
    explicit AudioOutput(QObject *parent = nullptr);
    ~AudioOutput() override;

    bool start(const QAudioFormat &format, double startPts);
    void stop();
    void suspend();
    void resume();
    // seek 轻量重置：清空 PCM 缓冲并更新起始 pts，不重建设备（避免阻塞主线程）
    void seekReset(double newStartPts);

    // 将解码后的 PCM 追加到缓冲（音频线程调用）
    void writePCM(const void *data, int size);

    // 主时钟（秒）：起始 pts + 设备已播放时长
    double clock() const;
    double startPts() const { return startPts_; }

    QAudioFormat format() const { return format_; }
    bool active() const;

private:
    class RingDevice : public QIODevice {
    public:
        explicit RingDevice(AudioOutput *owner)
            : owner_(owner)
        {
        }
        qint64 readData(char *data, qint64 maxlen) override;
        qint64 writeData(const char *, qint64) override { return -1; }

    private:
        AudioOutput *owner_;
    };

    qint64 pull(char *data, qint64 maxlen);
    void resetBuffer();

    QAudioFormat format_;
    QAudioOutput *output_ = nullptr;
    RingDevice *device_ = nullptr;
    QByteArray buffer_;
    int readPos_ = 0;
    int writePos_ = 0;
    mutable QMutex mutex_;
    double startPts_ = 0.0;
    bool running_ = false;
};

} // namespace media
