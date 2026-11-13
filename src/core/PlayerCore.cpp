#include "core/PlayerCore.h"

#include "core/AudioTempo.h"
#include "core/VideoRenderer.h"

#include <QAudioDeviceInfo>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QThread>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

extern "C" {
#include <libavutil/avutil.h>
}

namespace media {

namespace {

// M2 临时诊断（VIDEO_PLAYER_TEST_M2 时写入）；demux/主线程可能并发调用，须加锁
void diagLog(const char *msg)
{
    if (!qEnvironmentVariableIsSet("VIDEO_PLAYER_TEST_M2"))
        return;
    static QMutex logMutex;
    QMutexLocker lock(&logMutex);
    QFile f(QDir::temp().filePath(QStringLiteral("video_player_m2_diag.txt")));
    f.open(QIODevice::Append);
    f.write(msg);
    f.write("\n");
}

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

QString streamMeta(AVStream *st, const char *key)
{
    AVDictionaryEntry *e = av_dict_get(st->metadata, key, nullptr, 0);
    return e && e->value ? QString::fromUtf8(e->value) : QString();
}

// AVSubtitle 矩形 → 纯文本；bitmap 跳过
QString rectText(const AVSubtitleRect *r)
{
    if (!r)
        return QString();
    if (r->type == SUBTITLE_TEXT && r->text)
        return QString::fromUtf8(r->text).trimmed();
    if (r->type == SUBTITLE_ASS && r->ass) {
        // ass 字段常为完整 Dialogue 或含覆盖标签的正文
        QString s = QString::fromUtf8(r->ass);
        static const QRegularExpression tagRe(QStringLiteral(R"(\{[^}]*\})"));
        s.replace(tagRe, QString());
        s.replace(QStringLiteral("\\N"), QStringLiteral("\n"));
        s.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
        s.replace(QStringLiteral("\\h"), QStringLiteral(" "));
        // 若含 ASS 头字段（>=8 个逗号），取最后一列文本
        const int commas = s.count(QLatin1Char(','));
        if (commas >= 8) {
            const int idx = s.indexOf(QStringLiteral(",,"), 0);
            Q_UNUSED(idx);
            // 从右数第 8 个逗号之后为 Text（Layer..Effect 共 8 列含起始）
            int pos = s.size();
            for (int n = 0; n < 8; ++n) {
                pos = s.lastIndexOf(QLatin1Char(','), pos - 1);
                if (pos < 0)
                    break;
            }
            if (pos >= 0)
                s = s.mid(pos + 1);
        }
        return s.trimmed();
    }
    return QString();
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

bool PlayerCore::openCodecContext(int streamIndex, CodecContextPtr &out)
{
    if (!fmt_ || streamIndex < 0 || streamIndex >= static_cast<int>(fmt_->nb_streams))
        return false;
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

    if (hasVideo_ && !openCodecContext(videoStream_, videoCodec_)) {
        emit errorOccurred(tr("视频解码器打开失败"));
        return false;
    }
    if (hasAudio_ && !openCodecContext(audioStream_, audioCodec_)) {
        emit errorOccurred(tr("音频解码器打开失败"));
        return false;
    }

    // 内嵌字幕默认关闭；有轨时 tracksChanged 让 UI 可选
    subtitleStream_ = -1;
    subCodec_.reset();
    pendingSubtitleStream_ = -2;
    pendingAudioStream_ = -1;
    subtitleProc_.clearAll();
    lastSubText_.clear();
    externalSubPath_.clear();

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

    autoLoadExternalSubtitle(path);

    emit durationChanged(durationMs());
    emit positionChanged(0);
    emit stateChanged(false);
    emit tracksChanged();
    return true;
}

void PlayerCore::autoLoadExternalSubtitle(const QString &videoPath)
{
    const QFileInfo fi(videoPath);
    const QString base = fi.dir().filePath(fi.completeBaseName());
    static const char *exts[] = {".srt", ".ass", ".ssa"};
    for (const char *ext : exts) {
        const QString cand = base + QLatin1String(ext);
        if (QFile::exists(cand)) {
            if (loadExternalSubtitle(cand))
                break;
        }
    }
}

void PlayerCore::close()
{
    diagLog("close: begin");
    stopThreads();
    diagLog("close: threads joined");

    if (audioOut_) {
        // 线程已停止，主线程直接删除；deleteLater 在事件循环退出时可能来不及处理
        audioOut_->stop();
        delete audioOut_;
        audioOut_ = nullptr;
    }
    diagLog("close: audioOut deleted");

    videoPackets_.flush();
    audioPackets_.flush();
    videoCodec_.reset();
    audioCodec_.reset();
    subCodec_.reset();
    fmt_.reset();
    diagLog("close: codecs reset");

    subtitleProc_.clearAll();
    lastSubText_.clear();
    externalSubPath_.clear();
    pendingSubtitleStream_ = -2;
    pendingAudioStream_ = -1;

    posTimer_->stop();
    hasAudio_ = false;
    hasVideo_ = false;
    videoStream_ = -1;
    audioStream_ = -1;
    subtitleStream_ = -1;
    durationSec_ = 0.0;
    paused_ = true;
    playing_ = false;
    eof_ = false;
    diagLog("close: end");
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
    diagLog("stopThreads: begin");
    quit_ = true;
    // 不设 seekRequested_：会触发 demuxLoop 在关闭期间执行 doSeek，
    // 与退出中的 audio/video 线程竞争 avcodec_flush_buffers 导致堆损坏
    seekCv_.notify_all();
    videoPackets_.abort();
    audioPackets_.abort();
    diagLog("stopThreads: queues aborted");

    if (demuxThread_.joinable()) {
        demuxThread_.join();
        diagLog("stopThreads: demux joined");
    }
    if (videoThread_.joinable()) {
        videoThread_.join();
        diagLog("stopThreads: video joined");
    }
    if (audioThread_.joinable()) {
        audioThread_.join();
        diagLog("stopThreads: audio joined");
    }

    videoPackets_.start();
    audioPackets_.start();
    seekRequested_ = false;
    eof_ = false;
    diagLog("stopThreads: end");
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
    refreshSubtitle();
}

void PlayerCore::pause()
{
    if (!fmt_ || paused_)
        return;
    paused_ = true;
    playing_ = false;
    {
        std::lock_guard<std::mutex> lock(clockMutex_);
        // 主时钟为外部时钟，暂停时冻结（含倍速）
        if (extTimer_.isValid()) {
            extBasePts_ += extTimer_.elapsed() / 1000.0 * speed_.load();
            extTimer_.invalidate();
        }
    }
    if (audioOut_)
        audioOut_->suspend();
    posTimer_->stop();
    emit stateChanged(false);
    emit positionChanged(positionMs());
    refreshSubtitle();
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
    seekGen_.fetch_add(1, std::memory_order_acq_rel);
    seekRequested_ = true;
    seekCv_.notify_all();
}

void PlayerCore::seekRelative(qint64 deltaMs)
{
    seek(positionMs() + deltaMs);
}

void PlayerCore::setSpeed(double speed)
{
    speed = std::clamp(speed, 0.25, 4.0);
    const double prev = speed_.load();
    if (std::fabs(speed - prev) < 1e-6)
        return;

    {
        std::lock_guard<std::mutex> lock(clockMutex_);
        // 以当前时钟位置为基准重启，避免变速瞬间跳变
        double cur = extBasePts_;
        qint64 elapsedMs = 0;
        if (!paused_ && extTimer_.isValid()) {
            elapsedMs = extTimer_.elapsed();
            cur += elapsedMs / 1000.0 * prev;
        }
        char buf[160];
        snprintf(buf, sizeof(buf),
                 "setSpeed prev=%.3f new=%.3f base_before=%.3f elapsed_ms=%lld base_after=%.3f paused=%d",
                 prev, speed, extBasePts_, static_cast<long long>(elapsedMs), cur,
                 paused_ ? 1 : 0);
        diagLog(buf);
        extBasePts_ = cur;
        // 先改 speed_ 再重启计时，保证 masterClock 读到一致状态
        speed_ = speed;
        extTimer_.invalidate();
        if (!paused_)
            extTimer_.start();
    }
    pendingAudioSpeed_ = speed;
    emit speedChanged(speed);
}

void PlayerCore::doSeek(qint64 ms)
{
    {
        char buf[120];
        snprintf(buf, sizeof(buf), "doSeek ms=%lld gen=%llu", static_cast<long long>(ms),
                 static_cast<unsigned long long>(seekGen_.load()));
        diagLog(buf);
    }
    const double sec = ms / 1000.0;
    const int streamIndex = videoStream_ >= 0 ? videoStream_ : audioStream_.load();
    const int64_t seekTs =
        static_cast<int64_t>(sec / av_q2d(fmt_->streams[streamIndex]->time_base));

    av_seek_frame(fmt_.get(), streamIndex, seekTs, AVSEEK_FLAG_BACKWARD);

    videoPackets_.flush();
    audioPackets_.flush();
    if (videoCodec_)
        avcodec_flush_buffers(videoCodec_.get());
    if (audioCodec_)
        avcodec_flush_buffers(audioCodec_.get());
    if (subCodec_)
        avcodec_flush_buffers(subCodec_.get());
    // 内嵌字幕 cue 按时间到达，seek 后重建
    subtitleProc_.clearEmbedded();
    eof_ = false; // seek 后可继续读包

    {
        std::lock_guard<std::mutex> lock(clockMutex_);
        extBasePts_ = sec;
        extTimer_.invalidate();
        if (!paused_)
            extTimer_.start();
    }
    if (audioOut_ && hasAudio_) {
        // seek 轻量重置（任意线程，mutex 保护）；设备已在跑则不重建 QAudioOutput
        // 全量 start 会阻塞主线程数百 ms~数秒，导致 QTimer 迟到、测试误判
        if (audioOut_->active()) {
            audioOut_->seekReset(sec);
        } else {
            QAudioFormat fmt = audioOut_->format();
            if (fmt.sampleRate() <= 0)
                fmt = QAudioDeviceInfo::defaultOutputDevice().preferredFormat();
            QMetaObject::invokeMethod(
                audioOut_, [ao = audioOut_, fmt, sec] { ao->start(fmt, sec); },
                Qt::QueuedConnection);
        }
    }

    // seekRequested_ 的清除由 demuxLoop 按 seekGen 决定，避免覆盖新请求
    emit positionChanged(ms);
    refreshSubtitle();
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
    // 外部时钟 × 倍速：不依赖音频设备时钟（processedUSecs 部分环境不走）
    std::lock_guard<std::mutex> lock(clockMutex_);
    double c = extBasePts_;
    if (!paused_ && extTimer_.isValid())
        c += extTimer_.elapsed() / 1000.0 * speed_.load();
    return std::clamp(c, 0.0, durationSec_);
}

void PlayerCore::updatePosition()
{
    emit positionChanged(positionMs());
    refreshSubtitle();
    if (durationSec_ > 0 && masterClock() >= durationSec_ - 0.05) {
        pause();
        emit endOfMedia();
    }
}

// ---- 音轨 / 字幕 ----

QList<TrackInfo> PlayerCore::audioTracks() const
{
    QList<TrackInfo> list;
    if (!fmt_)
        return list;
    for (unsigned i = 0; i < fmt_->nb_streams; ++i) {
        AVStream *st = fmt_->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
            continue;
        TrackInfo t;
        t.index = static_cast<int>(i);
        t.language = streamMeta(st, "language");
        if (t.language.isEmpty())
            t.language = streamMeta(st, "lang");
        t.title = streamMeta(st, "title");
        if (t.title.isEmpty()) {
            // 常见：台配/日语等默认名
            if (!t.language.isEmpty()) {
                if (t.language.compare(QStringLiteral("chi"), Qt::CaseInsensitive) == 0
                    || t.language.compare(QStringLiteral("zho"), Qt::CaseInsensitive) == 0)
                    t.title = QStringLiteral("中文");
                else if (t.language.compare(QStringLiteral("jpn"), Qt::CaseInsensitive) == 0)
                    t.title = QStringLiteral("日本語");
            }
        }
        list.append(t);
    }
    return list;
}

QList<TrackInfo> PlayerCore::subtitleTracks() const
{
    QList<TrackInfo> list;
    if (!fmt_)
        return list;
    for (unsigned i = 0; i < fmt_->nb_streams; ++i) {
        AVStream *st = fmt_->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE)
            continue;
        // 位图字幕（pgs/dvd）暂不支持显示
        const AVCodecID id = st->codecpar->codec_id;
        if (id != AV_CODEC_ID_SUBRIP && id != AV_CODEC_ID_ASS && id != AV_CODEC_ID_SSA
            && id != AV_CODEC_ID_MOV_TEXT && id != AV_CODEC_ID_WEBVTT)
            continue;
        TrackInfo t;
        t.index = static_cast<int>(i);
        t.language = streamMeta(st, "language");
        if (t.language.isEmpty())
            t.language = streamMeta(st, "lang");
        t.title = streamMeta(st, "title");
        list.append(t);
    }
    return list;
}

void PlayerCore::setAudioTrack(int streamIndex)
{
    if (!fmt_ || streamIndex < 0)
        return;
    if (streamIndex >= static_cast<int>(fmt_->nb_streams))
        return;
    if (fmt_->streams[streamIndex]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
        return;
    if (streamIndex == audioStream_.load())
        return;
    pendingAudioStream_ = streamIndex;
    seekCv_.notify_all();
    emit tracksChanged();
}

void PlayerCore::setSubtitleTrack(int streamIndex)
{
    if (!fmt_)
        return;
    if (streamIndex >= 0) {
        if (streamIndex >= static_cast<int>(fmt_->nb_streams))
            return;
        if (fmt_->streams[streamIndex]->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE)
            return;
    }
    if (streamIndex == subtitleStream_.load())
        return;
    pendingSubtitleStream_ = streamIndex;
    seekCv_.notify_all();
    emit tracksChanged();
}

bool PlayerCore::loadExternalSubtitle(const QString &path)
{
    if (!subtitleProc_.loadFile(path))
        return false;
    externalSubPath_ = path;
    refreshSubtitle();
    emit tracksChanged();
    return true;
}

void PlayerCore::clearExternalSubtitle()
{
    subtitleProc_.clearExternal();
    externalSubPath_.clear();
    refreshSubtitle();
    emit tracksChanged();
}

bool PlayerCore::hasExternalSubtitle() const
{
    return subtitleProc_.hasExternal();
}

QString PlayerCore::subtitleTextAt(qint64 ms) const
{
    return subtitleProc_.textAt(ms);
}

void PlayerCore::decodeEmbeddedSubtitle(AVPacket *pkt)
{
    if (!subCodec_ || !pkt)
        return;
    AVSubtitle sub;
    memset(&sub, 0, sizeof(sub));
    int got = 0;
    const int ret = avcodec_decode_subtitle2(subCodec_.get(), &sub, &got, pkt);
    if (ret < 0 || !got) {
        avsubtitle_free(&sub);
        return;
    }

    AVStream *st = fmt_->streams[subtitleStream_.load()];
    double ptsSec = ptsToSeconds(pkt->pts, st->time_base);
    if (pkt->pts == AV_NOPTS_VALUE && sub.pts != AV_NOPTS_VALUE)
        ptsSec = sub.pts / static_cast<double>(AV_TIME_BASE);
    if (std::isnan(ptsSec) || ptsSec < 0)
        ptsSec = masterClock();

    const qint64 baseMs = static_cast<qint64>(ptsSec * 1000.0);
    qint64 startMs = baseMs + static_cast<qint64>(sub.start_display_time);
    qint64 endMs = baseMs + static_cast<qint64>(sub.end_display_time);
    if (endMs <= startMs)
        endMs = startMs + 3000; // 部分解码器不给结束时间，默认 3s

    for (unsigned i = 0; i < sub.num_rects; ++i) {
        const QString text = rectText(sub.rects[i]);
        if (!text.isEmpty())
            subtitleProc_.appendEmbeddedCue({startMs, endMs, text});
    }
    avsubtitle_free(&sub);
}

void PlayerCore::refreshSubtitle()
{
    const QString text = subtitleProc_.textAt(positionMs());
    if (text != lastSubText_) {
        lastSubText_ = text;
        emit subtitleTextChanged(text);
    }
}

// ---- 线程 ----

void PlayerCore::demuxLoop()
{
    diagLog(qPrintable(QStringLiteral("demuxLoop tid=%1")
                           .arg(reinterpret_cast<quintptr>(QThread::currentThreadId()))));
    while (!quit_) {
        // 字幕轨切换：demux 线程独占 subCodec_
        const int subTo = pendingSubtitleStream_.exchange(-2);
        if (subTo != -2 && !quit_) {
            subtitleProc_.clearEmbedded();
            if (subTo >= 0) {
                subCodec_.reset();
                if (openCodecContext(subTo, subCodec_)) {
                    subtitleStream_ = subTo;
                } else {
                    subtitleStream_ = -1;
                    emit errorOccurred(tr("字幕解码器打开失败"));
                }
            } else {
                subCodec_.reset();
                subtitleStream_ = -1;
            }
            emit tracksChanged();
        }

        if (seekRequested_) {
            if (quit_)
                break;
            const quint64 gen = seekGen_.load(std::memory_order_acquire);
            doSeek(seekTargetMs_.load());
            // 仅当期间没有更新的 seek 时才清除标记，否则立即处理新请求
            if (seekGen_.load(std::memory_order_acquire) == gen)
                seekRequested_ = false;
            continue;
        }
        if (paused_) {
            std::unique_lock<std::mutex> lock(seekMutex_);
            seekCv_.wait_for(lock, std::chrono::milliseconds(50), [this] {
                return quit_ || !paused_ || seekRequested_
                       || pendingSubtitleStream_.load() != -2;
            });
            continue;
        }
        if (eof_) {
            std::unique_lock<std::mutex> lock(seekMutex_);
            seekCv_.wait_for(lock, std::chrono::milliseconds(50), [this] {
                return quit_ || seekRequested_
                       || pendingSubtitleStream_.load() != -2;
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

        // 字幕包：本线程解码后存 cue，不入音视频队列
        if (subtitleStream_ >= 0 && pkt->stream_index == subtitleStream_.load()) {
            decodeEmbeddedSubtitle(pkt);
            av_packet_free(&pkt);
            continue;
        }

        PacketQueue *target = nullptr;
        if (pkt->stream_index == videoStream_)
            target = &videoPackets_;
        else if (pkt->stream_index == audioStream_.load())
            target = &audioPackets_;

        if (target) {
            // push 接管所有权：成功入队，abort 失败时内部已 free，勿再释放
            target->push(pkt);
        } else {
            av_packet_free(&pkt);
        }
    }
}

void PlayerCore::videoLoop()
{
    diagLog(qPrintable(QStringLiteral("videoLoop tid=%1")
                           .arg(reinterpret_cast<quintptr>(QThread::currentThreadId()))));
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
    diagLog(qPrintable(QStringLiteral("audioLoop tid=%1")
                           .arg(reinterpret_cast<quintptr>(QThread::currentThreadId()))));
    // 首帧时初始化 swr + AudioOutput + atempo
    SwrPtr swr;
    AudioTempo tempo;
    double appliedSpeed = 1.0;
    FramePtr frame(av_frame_alloc());
    if (!frame)
        return;

    // 处理一帧解码音频到设备 PCM（经可选 atempo + swr）
    auto pump = [&](AVFrame *in) {
        AVCodecContext *ctx = audioCodec_.get();
        if (!audioOut_ || !swr)
            return;

        const int outCh = audioOut_->format().channelCount();
        const int bytesPerSample = audioOut_->format().sampleSize() / 8;
        const int maxOut = swr_get_out_samples(swr.get(), in->nb_samples);
        if (maxOut <= 0)
            return;
        static int pumpLogged = 0;
        if (pumpLogged < 5) {
            char b[120];
            snprintf(b, sizeof(b),
                     "pump nb=%d maxOut=%d fmt=%d ch=%d bps=%d data0=%p", in->nb_samples,
                     maxOut, in->format, in->ch_layout.nb_channels, bytesPerSample,
                     static_cast<const void *>(in->data[0]));
            diagLog(b);
            ++pumpLogged;
        }
        QByteArray pcm(maxOut * outCh * bytesPerSample, Qt::Uninitialized);
        uint8_t *outPlane[1] = {reinterpret_cast<uint8_t *>(pcm.data())};
        if (!in->data[0] && in->nb_samples > 0) {
            char b[120];
            snprintf(b, sizeof(b),
                     "pump NULL data0 nb=%d fmt=%d ext=%d ch=%d", in->nb_samples, in->format,
                     in->extended_data != in->data, in->ch_layout.nb_channels);
            diagLog(b);
            return;
        }
        const int got = swr_convert(swr.get(), outPlane, maxOut,
                                    const_cast<const uint8_t **>(in->data), in->nb_samples);
        if (got < 0) {
            char b[80];
            snprintf(b, sizeof(b), "swr_convert err=%d", got);
            diagLog(b);
        }
        if (got > 0)
            audioOut_->writePCM(pcm.constData(), got * outCh * bytesPerSample);
        Q_UNUSED(ctx);
    };

    while (!quit_) {
        // 音轨切换：本线程独占 audioCodec_，demux 只写 pending
        const int switchTo = pendingAudioStream_.exchange(-1);
        if (switchTo >= 0 && switchTo != audioStream_.load() && !quit_) {
            // 暂停路由，排空旧包
            audioStream_ = -1;
            while (AVPacket *p = audioPackets_.tryPop())
                av_packet_free(&p);
            audioCodec_.reset();
            if (openCodecContext(switchTo, audioCodec_)) {
                audioStream_ = switchTo;
                // 重建输出链：格式可能变化
                swr.reset();
                tempo.configure(1.0, 0, AV_SAMPLE_FMT_NONE, nullptr);
                appliedSpeed = pendingAudioSpeed_.load();
                if (audioOut_) {
                    QMetaObject::invokeMethod(
                        audioOut_, [ao = audioOut_] { ao->stop(); },
                        Qt::BlockingQueuedConnection);
                }
                diagLog("audio track switched");
                emit tracksChanged();
            } else {
                diagLog("audio track switch open failed");
                emit errorOccurred(tr("音轨切换失败：解码器打开失败"));
            }
        }

        if (seekRequested_) {
            while (AVPacket *pkt = audioPackets_.tryPop())
                av_packet_free(&pkt);
            QThread::msleep(5);
            continue;
        }
        if (paused_) {
            std::unique_lock<std::mutex> lock(seekMutex_);
            seekCv_.wait_for(lock, std::chrono::milliseconds(30), [this] {
                return quit_ || !paused_ || seekRequested_ || pendingAudioStream_.load() >= 0;
            });
            continue;
        }

        // 应用待生效倍速
        const double wantSpeed = pendingAudioSpeed_.load();
        if (std::fabs(wantSpeed - appliedSpeed) > 1e-6) {
            appliedSpeed = wantSpeed;
            char buf[80];
            snprintf(buf, sizeof(buf), "audio tempo configure speed=%.3f", appliedSpeed);
            diagLog(buf);
            if (audioCodec_) {
                const bool ok = tempo.configure(
                    appliedSpeed, audioCodec_->sample_rate,
                    static_cast<AVSampleFormat>(audioCodec_->sample_fmt),
                    &audioCodec_->ch_layout);
                snprintf(buf, sizeof(buf), "audio tempo configure ok=%d bypass=%d", ok ? 1 : 0,
                         tempo.bypass() ? 1 : 0);
                diagLog(buf);
                if (!ok)
                    tempo.configure(1.0, 0, AV_SAMPLE_FMT_NONE, nullptr);
            }
        }

        AVPacket *pkt = audioPackets_.pop();
        if (!pkt)
            break;

        const bool flush = isFlushPacket(pkt);
        const int sendRet = avcodec_send_packet(audioCodec_.get(), flush ? nullptr : pkt);
        av_packet_free(&pkt);
        if (sendRet < 0 && sendRet != AVERROR_EOF)
            continue;
        if (flush)
            tempo.flushInput();

        while (!quit_ && !seekRequested_) {
            const int rec = avcodec_receive_frame(audioCodec_.get(), frame.get());
            if (rec == AVERROR(EAGAIN) || rec == AVERROR_EOF)
                break;
            if (rec < 0)
                break;

            AVCodecContext *ctx = audioCodec_.get();

            // 懒初始化输出与重采样（QAudioOutput 创建须回到主线程）
            if (!audioOut_ || !audioOut_->active()) {
                if (!audioOut_)
                    break;
                QAudioDeviceInfo info = QAudioDeviceInfo::defaultOutputDevice();
                QAudioFormat deviceFmt = info.preferredFormat();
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

                // 异步到主线程启动；启动完成前本帧直接丢弃，下一帧再试
                bool started = false;
                QMetaObject::invokeMethod(
                    audioOut_,
                    [ao = audioOut_, deviceFmt, base, &started] {
                        started = ao->start(deviceFmt, base);
                    },
                    Qt::BlockingQueuedConnection);
                if (!started)
                    break;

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
                // 输出格式确定后配置 tempo（在 swr 之前）
                tempo.configure(appliedSpeed, ctx->sample_rate,
                                static_cast<AVSampleFormat>(ctx->sample_fmt),
                                &ctx->ch_layout);
            }

            if (!swr)
                break;

            if (tempo.bypass()) {
                pump(frame.get());
            } else {
                const bool sent = tempo.sendFrame(frame.get());
                if (!sent) {
                    diagLog("audio sendFrame failed");
                    pump(frame.get());
                } else {
                    int n = 0;
                    while (AVFrame *out = tempo.receiveFrame()) {
                        static int outLogged = 0;
                        if (outLogged < 8) {
                            char b[140];
                            snprintf(b, sizeof(b),
                                     "tempo out[%d] nb=%d fmt=%d data0=%p ch=%d", n,
                                     out->nb_samples, out->format,
                                     static_cast<const void *>(out->data[0]),
                                     out->ch_layout.nb_channels);
                            diagLog(b);
                            ++outLogged;
                        }
                        pump(out);
                        av_frame_free(&out);
                        ++n;
                    }
                    static int logged = 0;
                    if (logged < 3) {
                        char b[80];
                        snprintf(b, sizeof(b), "audio tempo out frames=%d nb_samples=%d", n,
                                 frame->nb_samples);
                        diagLog(b);
                        ++logged;
                    }
                }
            }
            av_frame_unref(frame.get());
        }
    }
}

} // namespace media
