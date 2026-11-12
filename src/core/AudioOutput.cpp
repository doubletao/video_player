#include "core/AudioOutput.h"

#include <QMutexLocker>
#include <cstring>

namespace media {

AudioOutput::AudioOutput(QObject *parent)
    : QObject(parent)
{
    device_ = new RingDevice(this);
}

AudioOutput::~AudioOutput()
{
    stop();
    delete device_;
}

bool AudioOutput::start(const QAudioFormat &format, double startPts)
{
    stop();

    format_ = format;
    startPts_ = startPts;

    QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
    if (!info.isFormatSupported(format)) {
        format_ = info.nearestFormat(format);
    }

    output_ = new QAudioOutput(format_, this);
    output_->setBufferSize(format_.bytesForDuration(200000)); // 200ms
    resetBuffer();
    device_->open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    output_->start(device_);
    running_ = (output_->state() != QAudio::StoppedState);
    return running_;
}

void AudioOutput::stop()
{
    if (output_) {
        output_->stop();
        delete output_;
        output_ = nullptr;
    }
    if (device_ && device_->isOpen())
        device_->close();
    running_ = false;
}

void AudioOutput::seekReset(double newStartPts)
{
    QMutexLocker lock(&mutex_);
    startPts_ = newStartPts;
    readPos_ = 0;
    writePos_ = 0;
}

void AudioOutput::suspend()
{
    if (output_ && output_->state() == QAudio::ActiveState)
        output_->suspend();
}

void AudioOutput::resume()
{
    if (output_ && output_->state() == QAudio::SuspendedState)
        output_->resume();
}

void AudioOutput::writePCM(const void *data, int size)
{
    if (!running_ || size <= 0)
        return;

    QMutexLocker lock(&mutex_);
    const int freeSpace = buffer_.size() - writePos_; // 简化：仅追加，pull 时压缩
    if (writePos_ + size > buffer_.size()) {
        // 压缩已读区域
        const int unread = writePos_ - readPos_;
        if (readPos_ > 0) {
            std::memmove(buffer_.data(), buffer_.data() + readPos_, unread);
            writePos_ = unread;
            readPos_ = 0;
        }
        if (writePos_ + size > buffer_.size()) {
            buffer_.resize(writePos_ + size);
        }
    }
    Q_UNUSED(freeSpace);
    std::memcpy(buffer_.data() + writePos_, data, static_cast<size_t>(size));
    writePos_ += size;
}

double AudioOutput::clock() const
{
    if (!running_ || !output_)
        return startPts_;
    // 设备已消费时长
    const double played = output_->processedUSecs() / 1e6;
    return startPts_ + played;
}

bool AudioOutput::active() const
{
    // 仅 Active 视为可用；Idle/Stopped 时钟不走，避免视频同步死等
    return running_ && output_ && output_->state() == QAudio::ActiveState;
}

void AudioOutput::resetBuffer()
{
    QMutexLocker lock(&mutex_);
    buffer_.resize(1 << 16);
    readPos_ = 0;
    writePos_ = 0;
}

qint64 AudioOutput::pull(char *data, qint64 maxlen)
{
    QMutexLocker lock(&mutex_);
    const int available = writePos_ - readPos_;
    if (available <= 0) {
        // 欠载：填静音，保持设备运转
        const qint64 silence = qMin<qint64>(maxlen, 4096);
        std::memset(data, 0, static_cast<size_t>(silence));
        return silence;
    }
    const qint64 n = qMin<qint64>(maxlen, available);
    std::memcpy(data, buffer_.data() + readPos_, static_cast<size_t>(n));
    readPos_ += static_cast<int>(n);
    return n;
}

qint64 AudioOutput::RingDevice::readData(char *data, qint64 maxlen)
{
    return owner_->pull(data, maxlen);
}

} // namespace media
