#pragma once

#include "core/FFmpegUtils.h"

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
}

#include <cmath>
#include <cstdio>

namespace media {

// avfilter atempo 链：0.25x-4x 变速不变调（>2 或 <0.5 时级联）
// 非线程安全：仅音频线程使用
class AudioTempo {
public:
    AudioTempo() = default;
    ~AudioTempo() { close(); }

    AudioTempo(const AudioTempo &) = delete;
    AudioTempo &operator=(const AudioTempo &) = delete;

    // speed<=0 或接近 1.0 时 bypass；输入输出均为 planar/interleaved 由 fmt 决定
    bool configure(double speed, int sampleRate, AVSampleFormat fmt,
                   const AVChannelLayout *chLayout)
    {
        close();
        speed_ = speed;
        if (speed <= 0.0 || std::fabs(speed - 1.0) < 1e-3) {
            bypass_ = true;
            return true;
        }
        if (sampleRate <= 0 || !chLayout || chLayout->nb_channels <= 0)
            return false;

        graph_ = avfilter_graph_alloc();
        if (!graph_)
            return false;

        char layoutDesc[128] = {};
        if (av_channel_layout_describe(chLayout, layoutDesc, sizeof(layoutDesc)) < 0)
            return false;
        // abuffer 支持字符串 channel_layout（如 stereo）
        char args[256];
        snprintf(args, sizeof(args),
                 "time_base=%d/%d:sample_rate=%d:sample_fmt=%s:channel_layout=%s",
                 1, sampleRate, sampleRate, av_get_sample_fmt_name(fmt), layoutDesc);
        const AVFilter *src = avfilter_get_by_name("abuffer");
        const AVFilter *sink = avfilter_get_by_name("abuffersink");
        if (!src || !sink)
            return false;
        if (avfilter_graph_create_filter(&srcCtx_, src, "in", args, nullptr, graph_) < 0)
            return false;
        if (avfilter_graph_create_filter(&sinkCtx_, sink, "out", nullptr, nullptr, graph_) < 0)
            return false;

        // atempo 级联（每级限 0.5-2.0）
        double remain = speed;
        AVFilterContext *last = srcCtx_;
        int chain = 0;
        char name[32];
        while (remain > 2.0 + 1e-6 && chain < 4) {
            snprintf(name, sizeof(name), "atempo%d", chain++);
            if (appendAtempo(last, 2.0, name) < 0)
                return false;
            last = tempoCtx_;
            remain /= 2.0;
        }
        while (remain < 0.5 - 1e-6 && chain < 4) {
            snprintf(name, sizeof(name), "atempo%d", chain++);
            if (appendAtempo(last, 0.5, name) < 0)
                return false;
            last = tempoCtx_;
            remain /= 0.5;
        }
        if (std::fabs(remain - 1.0) > 1e-3) {
            snprintf(name, sizeof(name), "atempo%d", chain++);
            if (appendAtempo(last, remain, name) < 0)
                return false;
            last = tempoCtx_;
        }
        // aformat 强制与输入相同格式：atempo 可能协商成非 planar，
        // 下游 swr 按 planar 读 data[1] 会空指针崩溃
        {
            const AVFilter *aformat = avfilter_get_by_name("aformat");
            if (!aformat)
                return false;
            char aArgs[256];
            const char *fmtName = av_get_sample_fmt_name(fmt);
            if (!fmtName)
                return false;
            snprintf(aArgs, sizeof(aArgs), "sample_fmts=%s:sample_rates=%d", fmtName,
                     sampleRate);
            AVFilterContext *fmtCtx = nullptr;
            if (avfilter_graph_create_filter(&fmtCtx, aformat, "aformat", aArgs, nullptr,
                                             graph_) < 0)
                return false;
            if (avfilter_link(last, 0, fmtCtx, 0) < 0)
                return false;
            last = fmtCtx;
        }
        if (avfilter_link(last, 0, sinkCtx_, 0) < 0)
            return false;
        if (avfilter_graph_config(graph_, nullptr) < 0)
            return false;
        bypass_ = false;
        return true;
    }

    bool bypass() const { return bypass_ || !graph_; }
    double speed() const { return speed_; }

    // 喂一帧；返回 false 表示过滤器错误
    // 用 write_frame（KEEP_REF）而非 add_frame：后者会接管并 reset 输入 frame，
    // 与调用方后续 av_frame_unref/复用逻辑叠加易出错
    bool sendFrame(AVFrame *in)
    {
        if (bypass_)
            return true;
        return av_buffersrc_write_frame(srcCtx_, in) >= 0;
    }

    // 拉取一帧输出；返回 nullptr 表示暂无输出（EAGAIN）
    AVFrame *receiveFrame()
    {
        if (bypass_)
            return nullptr;
        AVFrame *out = av_frame_alloc();
        if (!out)
            return nullptr;
        const int ret = av_buffersink_get_frame(sinkCtx_, out);
        if (ret < 0) {
            av_frame_free(&out);
            return nullptr;
        }
        return out;
    }

    // flush 输入端（等待过滤器残余输出）
    void flushInput()
    {
        if (bypass_ || !srcCtx_)
            return;
        av_buffersrc_close(srcCtx_, 0, AV_BUFFERSRC_FLAG_KEEP_REF);
    }

private:
    int appendAtempo(AVFilterContext *prev, double tempo, const char *name)
    {
        const AVFilter *atempo = avfilter_get_by_name("atempo");
        if (!atempo)
            return -1;
        char args[64];
        snprintf(args, sizeof(args), "tempo=%.6f", tempo);
        if (avfilter_graph_create_filter(&tempoCtx_, atempo, name, args, nullptr, graph_) < 0)
            return -1;
        return avfilter_link(prev, 0, tempoCtx_, 0);
    }

    void close()
    {
        if (graph_)
            avfilter_graph_free(&graph_);
        srcCtx_ = nullptr;
        sinkCtx_ = nullptr;
        tempoCtx_ = nullptr;
        bypass_ = false;
        speed_ = 1.0;
    }

    AVFilterGraph *graph_ = nullptr;
    AVFilterContext *srcCtx_ = nullptr;
    AVFilterContext *sinkCtx_ = nullptr;
    AVFilterContext *tempoCtx_ = nullptr;
    double speed_ = 1.0;
    bool bypass_ = true;
};

} // namespace media
