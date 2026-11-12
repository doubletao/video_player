#include "core/PlayerCore.h"

#include "core/VideoRenderer.h"

#include <QAudioDeviceInfo>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace media {

namespace {

double framePtsSec(const AVFrame *frame, AVRational tb)
{
    int64_t pts = frame->best_effort_timestamp;
    if (pts == AV_NOPTS_VALUE)
        pts = frame->pts;
    return ptsToSeconds(pts, tb);
}

bool isFlushPacket(const AVPacket *pkt)
{
    return pkt->data == nullptr && pkt->size == 0;
}

AVSampleFormat toAVSampleFmt(QAudioFormat::SampleType type, int size)
{
    if (type == QAudioFormat::Float || size == 32)
        return AV_SAMPLE_FMT_FLT;
    return AV_SAMPLE_FMT_S16;
}

} // namespace

PlayerCore::PlayerCore(QObject *parent)
    : QObject(parent)
{
    posTimer_ = new QTimer(this);
    posTimer_->setInterval(250);
    connect(posTimer_, &QTimer::timeout, this, &PlayerCore::updatePosition);
}

PlayerCore::~PlayerCore()
{
    close();
}

bool PlayerCore::open(const QString &path)
{
    close();

    // FFmpeg Windows 构建内部将 UTF-8 转宽字符，须传 UTF-8
    const QByteArray utf8Path = path.toUtf8();
    AVFormatContext *raw = nullptr;
    const int openRet = avformat_open_input(&raw, utf8Path.constData(), nullptr, nullptr);
    if (openRet < 0) {
        emit errorOccurred(tr("无法打开文件：%1").arg(path));
        return false;
    }
    fmt_.reset(raw);
    if (avformat_find_stream_info(fmt_.get(), nullptr) < 0) {
        emit errorOccurred(tr("无法读取流信息"));
        return false;
    }

    videoStream_ = av_find_best_stream(fmt_.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    audioStream_ = av_find_best_stream(fmt_.get(), AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    hasVideo_ = videoStream_ >= 0;
    hasAudio_ = audioStream_ >= 0;
    if (!hasVideo_ && !hasAudio_) {
        emit errorOccurred(tr("文件中没有可解码的音视频流"));
        return false;
    }

    auto openCodec = [this](int streamIndex, CodecContextPtr &out) -> bool {
        AVStream *st = fmt_->streams[streamIndex];
        const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
        if (!codec)
            return false;
        AVCodecContext *ctx = avcodec_alloc_context3(codec);
        if (!ctx)
            return false;
        out.reset(ctx);
        if (avcodec_parameters_to_context(ctx, st->codecpar) < 0)
            return false;
        ctx->pkt_timebase = st->time_base;
        return avcodec_open2(ctx, codec, nullptr) >= 0;
    };

    if (hasVideo_ && !openCodec(videoStream_, videoCodec_)) {
        emit errorOccurred(tr("视频解码器打开失败"));
        return false;
    }
    if (hasAudio_ && !openCodec(audioStream_, audioCodec_)) {
        emit errorOccurred(tr("音频解码器打开失败"));
        return false;
    }

    durationSec_ = fmt_->duration > 0 ? fmt_->duration / static_cast<double>(AV_TIME_BASE) : 0.0;
    eof_ = false;
    quit_ = false;
    paused_ = true;
    playing_ = false;
    extBasePts_ = 0.0;
    extTimer_.invalidate();

    videoPackets_.start();
    audioPackets_.start();
    startThreads();

    if (hasAudio_)
        audioOut_ = new AudioOutput(this);

    emit durationChanged(durationMs());
    emit positionChanged(0);
    emit stateChanged(false);
    return true;
}

void PlayerCore::close()
{
    stopThreads();

    if (audioOut_) {
        audioOut_->stop();
        audioOut_->deleteLater();
        audioOut_ = nullptr;
    }

    videoPackets_.flush();
    audioPackets_.flush();
    videoCodec_.reset();
    audioCodec_.reset();
    fmt_.reset();

    posTimer_->stop();
    hasAudio_ = false;
    hasVideo_ = false;
    videoStream_ = audioStream_ = -1;
    durationSec_ = 0.0;
    paused_ = true;
    playing_ = false;
    eof_ = false;
}

void PlayerCore::startThreads()
{
    quit_ = false;
    demuxThread_ = std::thread(&PlayerCore::demuxLoop, this);
    if (hasVideo_)
        videoThread_ = std::thread(&PlayerCore::videoLoop, this);
    if (hasAudio_)
        audioThread_ = std::thread(&PlayerCore::audioLoop, this);
}

void PlayerCore::stopThreads()
{
    quit_ = true;
    seekRequested_ = true;
    seekCv_.notify_all();
    videoPackets_.abort();
    audioPackets_.abort();

    if (demuxThread_.joinable())
        demuxThread_.join();
    if (videoThread_.joinable())
        videoThread_.join();
    if (audioThread_.joinable())
        audioThread_.join();

    videoPackets_.start();
    audioPackets_.start();
    seekRequested_ = false;
    eof_ = false;
}

void PlayerCore::play()
{
    if (!fmt_ || !paused_)
        return;
    paused_ = false;
    playing_ = true;
    {
        std::lock_guard<std::mutex> lock(clockMutex_);
        // 音频未就绪前先用外部时钟兜底，避免视频同步卡死在 0
        if (!extTimer_.isValid())
            extTimer_.start();
    }
    if (audioOut_)
        audioOut_->resume();
    if (!posTimer_->isActive())
        posTimer_->start();
    emit stateChanged(true);
    seekCv_.notify_all();
}

void PlayerCore::pause()
{
    if (!fmt_ || paused_)
        return;
    paused_ = true;
    playing_ = false;
    {
        std::lock_guard<std::mutex> lock(clockMutex_);
        // 主时钟为外部时钟，暂停时冻结
        if (extTimer_.isValid()) {
            extBasePts_ += extTimer_.elapsed() / 1000.0;
            extTimer_.invalidate();
        }
    }
    if (audioOut_)
        audioOut_->suspend();
    posTimer_->stop();
    emit stateChanged(false);
    emit positionChanged(positionMs());
}

void PlayerCore::toggle()
{
    if (paused_)
        play();
    else
        pause();
}

void PlayerCore::seek(qint64 ms)
{
    if (!fmt_ || durationMs() <= 0)
        return;
    ms = std::clamp<qint64>(ms, 0, durationMs());
    seekTargetMs_ = ms;
    seekRequested_ = true;
    seekCv_.notify_all();
}

void PlayerCore::doSeek(qint64 ms)
{
    const double sec = ms / 1000.0;
    const int streamIndex = videoStream_ >= 0 ? videoStream_ : audioStream_;
    const int64_t seekTs =
        static_cast<int64_t>(sec / av_q2d(fmt_->streams[streamIndex]->time_base));

    av_seek_frame(fmt_.get(), streamIndex, seekTs, AVSEEK_FLAG_BACKWARD);

    videoPackets_.flush();
    audioPackets_.flush();
    if (videoCodec_)
        avcodec_flush_buffers(videoCodec_.get());
    if (audioCodec_)
        avcodec_flush_buffers(audioCodec_.get());
    eof_ = false; // seek 后可继续读包

    {
        std::lock_guard<std::mutex> lock(clockMutex_);
        extBasePts_ = sec;
        extTimer_.invalidate();
        if (!paused_)
            extTimer_.start();
    }
    if (audioOut_ && hasAudio_) {
        QAudioFormat fmt = audioOut_->format();
        if (fmt.sampleRate() <= 0) {
            fmt = QAudioDeviceInfo::defaultOutputDevice().preferredFormat();
        }
        audioOut_->start(fmt, sec);
    }

    seekRequested_ = false;
    seekCv_.notify_all();
    emit positionChanged(ms);
}

qint64 PlayerCore::positionMs() const
{
    return static_cast<qint64>(masterClock() * 1000.0);
}

qint64 PlayerCore::durationMs() const
{
    return static_cast<qint64>(durationSec_ * 1000.0);
}

double PlayerCore::masterClock() const
{
    // 外部时钟为主：播放中由 extTimer 稳定推进，不依赖音频设备时钟
    // （部分环境 QAudioOutput::processedUSecs 不走，会导致视频死等）
    std::lock_guard<std::mutex> lock(clockMutex_);
    double c = extBasePts_;
    if (!paused_ && extTimer_.isValid())
        c += extTimer_.elapsed() / 1000.0;
    return std::clamp(c, 0.0, durationSec_);
}

void PlayerCore::updatePosition()
{
    emit positionChanged(positionMs());
    if (durationSec_ > 0 && masterClock() >= durationSec_ - 0.05) {
        pause();
        emit endOfMedia();
    }
}

// ---- 线程 ----

void PlayerCore::demuxLoop()
{
    while (!quit_) {
        if (seekRequested_) {
            doSeek(seekTargetMs_);
            continue;
        }
        if (paused_) {
            std::unique_lock<std::mutex> lock(seekMutex_);
            seekCv_.wait_for(lock, std::chrono::milliseconds(50), [this] {
                return quit_ || !paused_ || seekRequested_;
            });
            continue;
        }
        if (eof_) {
            std::unique_lock<std::mutex> lock(seekMutex_);
            seekCv_.wait_for(lock, std::chrono::milliseconds(50), [this] {
                return quit_ || seekRequested_;
            });
            continue;
        }

        AVPacket *pkt = av_packet_alloc();
        if (!pkt)
            break;
        const int ret = av_read_frame(fmt_.get(), pkt);
        if (ret < 0) {
            av_packet_free(&pkt);
            eof_ = true;
            if (hasVideo_) {
                AVPacket *flush = av_packet_alloc();
                videoPackets_.push(flush); // data==size==0 哨兵
            }
            if (hasAudio_) {
                AVPacket *flush = av_packet_alloc();
                audioPackets_.push(flush);
            }
            continue;
        }

        PacketQueue *target = nullptr;
        if (pkt->stream_index == videoStream_)
            target = &videoPackets_;
        else if (pkt->stream_index == audioStream_)
            target = &audioPackets_;

        if (target) {
            // push 接管所有权；失败时已内部 free
            if (!target->push(pkt))
                av_packet_free(&pkt);
        } else {
            av_packet_free(&pkt);
        }
    }
}

void PlayerCore::videoLoop()
{
    FramePtr frame(av_frame_alloc());
    if (!frame)
        return;

    while (!quit_) {
        if (seekRequested_) {
            // 排空队列，否则 demux 可能阻塞在满队列 push，无法执行 doSeek（死锁）
            while (AVPacket *pkt = videoPackets_.tryPop())
                av_packet_free(&pkt);
            QThread::msleep(5);
            continue;
        }
        if (paused_) {
            std::unique_lock<std::mutex> lock(seekMutex_);
            seekCv_.wait_for(lock, std::chrono::milliseconds(30), [this] {
                return quit_ || !paused_ || seekRequested_;
            });
            continue;
        }

        AVPacket *pkt = videoPackets_.pop();
        if (!pkt)
            break;

        const bool flush = isFlushPacket(pkt);
        const int sendRet = avcodec_send_packet(videoCodec_.get(), flush ? nullptr : pkt);
        av_packet_free(&pkt);
        if (sendRet < 0 && sendRet != AVERROR_EOF)
            continue;

        while (!quit_ && !seekRequested_) {
            const int rec = avcodec_receive_frame(videoCodec_.get(), frame.get());
            if (rec == AVERROR(EAGAIN) || rec == AVERROR_EOF)
                break;
            if (rec < 0)
                break;

            const AVRational tb = fmt_->streams[videoStream_]->time_base;
            const double pts = framePtsSec(frame.get(), tb);

            // 同步：音频主时钟 / 外部时钟
            if (!std::isnan(pts)) {
                const auto waitStart = std::chrono::steady_clock::now();
                for (;;) {
                    if (quit_ || seekRequested_)
                        break;
                    if (paused_) {
                        std::unique_lock<std::mutex> lock(seekMutex_);
                        seekCv_.wait_for(lock, std::chrono::milliseconds(20), [this] {
                            return quit_ || !paused_ || seekRequested_;
                        });
                        continue;
                    }
                    const double diff = pts - masterClock();
                    if (diff <= 0.001)
                        break; // 到点或略超前（容差 1ms）
                    // 安全阀：时钟异常时最多等 200ms，避免永久卡死
                    if (std::chrono::steady_clock::now() - waitStart >
                        std::chrono::milliseconds(200))
                        break;
                    if (diff > 0.100)
                        QThread::msleep(static_cast<unsigned>(diff * 1000.0 - 50));
                    else
                        QThread::msleep(2);
                }
                if (quit_ || seekRequested_)
                    break;
                // 落后太多则丢帧
                if (pts < masterClock() - 0.120) {
                    av_frame_unref(frame.get());
                    continue;
                }
            }

            // 统一转 yuv420p 供渲染
            media::SharedFrame out;
            if (frame->format == AV_PIX_FMT_YUV420P || frame->format == AV_PIX_FMT_YUVJ420P) {
                out = cloneFrame(frame.get());
            } else {
                AVFrame *yuv = av_frame_alloc();
                if (yuv) {
                    yuv->format = AV_PIX_FMT_YUV420P;
                    yuv->width = frame->width;
                    yuv->height = frame->height;
                    if (av_frame_get_buffer(yuv, 0) >= 0) {
                        SwsContext *sws = sws_getContext(
                            frame->width, frame->height, static_cast<AVPixelFormat>(frame->format),
                            frame->width, frame->height, AV_PIX_FMT_YUV420P, SWS_BILINEAR,
                            nullptr, nullptr, nullptr);
                        if (sws) {
                            sws_scale(sws, frame->data, frame->linesize, 0, frame->height,
                                      yuv->data, yuv->linesize);
                            sws_freeContext(sws);
                            yuv->pts = frame->pts;
                            yuv->best_effort_timestamp = frame->best_effort_timestamp;
                            out = SharedFrame(yuv, [](AVFrame *f) { av_frame_free(&f); });
                        } else {
                            av_frame_free(&yuv);
                        }
                    } else {
                        av_frame_free(&yuv);
                    }
                }
            }

            if (out && renderer_) {
                QMetaObject::invokeMethod(
                    renderer_,
                    [r = renderer_, out] { r->present(out); },
                    Qt::QueuedConnection);
            }
            av_frame_unref(frame.get());
        }
    }
}

void PlayerCore::audioLoop()
{
    // 首帧时初始化 swr + AudioOutput
    SwrPtr swr;
    FramePtr frame(av_frame_alloc());
    if (!frame)
        return;

    while (!quit_) {
        if (seekRequested_) {
            // 同视频线程：排空避免 demux push 死锁
            while (AVPacket *pkt = audioPackets_.tryPop())
                av_packet_free(&pkt);
            QThread::msleep(5);
            continue;
        }
        if (paused_) {
            std::unique_lock<std::mutex> lock(seekMutex_);
            seekCv_.wait_for(lock, std::chrono::milliseconds(30), [this] {
                return quit_ || !paused_ || seekRequested_;
            });
            continue;
        }

        AVPacket *pkt = audioPackets_.pop();
        if (!pkt)
            break;

        const bool flush = isFlushPacket(pkt);
        const int sendRet = avcodec_send_packet(audioCodec_.get(), flush ? nullptr : pkt);
        av_packet_free(&pkt);
        if (sendRet < 0 && sendRet != AVERROR_EOF)
            continue;

        while (!quit_ && !seekRequested_) {
            const int rec = avcodec_receive_frame(audioCodec_.get(), frame.get());
            if (rec == AVERROR(EAGAIN) || rec == AVERROR_EOF)
                break;
            if (rec < 0)
                break;

            AVCodecContext *ctx = audioCodec_.get();

            // 懒初始化输出与重采样
            if (!audioOut_ || !audioOut_->active()) {
                if (!audioOut_)
                    break;
                QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
                QAudioFormat deviceFmt = info.preferredFormat();
                // 强制常见格式，避免驱动怪癖
                if (deviceFmt.sampleSize() != 16 && deviceFmt.sampleSize() != 32)
                    deviceFmt = QAudioFormat();
                if (deviceFmt.sampleRate() <= 0) {
                    deviceFmt.setSampleRate(ctx->sample_rate > 0 ? ctx->sample_rate : 48000);
                    deviceFmt.setChannelCount(ctx->ch_layout.nb_channels > 0
                                                  ? ctx->ch_layout.nb_channels
                                                  : 2);
                    deviceFmt.setSampleSize(16);
                    deviceFmt.setCodec(QStringLiteral("audio/pcm"));
                    deviceFmt.setByteOrder(QAudioFormat::LittleEndian);
                    deviceFmt.setSampleType(QAudioFormat::SignedInt);
                }
                if (!info.isFormatSupported(deviceFmt))
                    deviceFmt = info.nearestFormat(deviceFmt);

                const double startPts = framePtsSec(frame.get(), ctx->pkt_timebase);
                const double base = std::isnan(startPts) ? masterClock() : startPts;
                if (!audioOut_->start(deviceFmt, base)) {
                    break;
                }

                swr.reset();
                SwrContext *raw = nullptr;
                AVChannelLayout outLayout;
                av_channel_layout_default(&outLayout, deviceFmt.channelCount());
                const AVSampleFormat outFmt =
                    toAVSampleFmt(deviceFmt.sampleType(), deviceFmt.sampleSize());
                const int swrRet = swr_alloc_set_opts2(
                    &raw, &outLayout, outFmt, deviceFmt.sampleRate(), &ctx->ch_layout,
                    static_cast<AVSampleFormat>(ctx->sample_fmt), ctx->sample_rate, 0,
                    nullptr);
                av_channel_layout_uninit(&outLayout);
                if (swrRet >= 0) {
                    if (swr_init(raw) >= 0)
                        swr.reset(raw);
                    else
                        swr_free(&raw);
                }
            }

            if (!swr)
                break;

            // 重采样到设备格式
            const int outRate = audioOut_->format().sampleRate();
            const int outCh = audioOut_->format().channelCount();
            const int maxOut = swr_get_out_samples(swr.get(), frame->nb_samples);
            if (maxOut <= 0) {
                av_frame_unref(frame.get());
                continue;
            }

            const int bytesPerSample = audioOut_->format().sampleSize() / 8;
            QByteArray pcm(maxOut * outCh * bytesPerSample, Qt::Uninitialized);
            uint8_t *outPlane[1] = {reinterpret_cast<uint8_t *>(pcm.data())};
            const int got = swr_convert(swr.get(), outPlane, maxOut,
                                        const_cast<const uint8_t **>(frame->data),
                                        frame->nb_samples);
            if (got > 0)
                audioOut_->writePCM(pcm.constData(), got * outCh * bytesPerSample);

            av_frame_unref(frame.get());
            Q_UNUSED(outRate);
        }
    }
}

} // namespace media
