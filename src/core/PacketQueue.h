#pragma once

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <condition_variable>
#include <deque>
#include <mutex>

namespace media {

// 线程安全 AVPacket 队列；flushPacket（data==nullptr）用作解码器排空哨兵
class PacketQueue {
public:
    PacketQueue() = default;
    ~PacketQueue() { flush(); }

    PacketQueue(const PacketQueue &) = delete;
    PacketQueue &operator=(const PacketQueue &) = delete;

    // 接管 pkt 所有权；队列满时阻塞，abort 后返回 false
    bool push(AVPacket *pkt)
    {
        std::unique_lock<std::mutex> lock(m_);
        cv_.wait(lock, [this] { return abort_ || q_.size() < maxPackets_; });
        if (abort_) {
            av_packet_free(&pkt);
            return false;
        }
        q_.push_back(pkt);
        cv_.notify_all();
        return true;
    }

    // 阻塞取包；abort 时返回 nullptr
    AVPacket *pop()
    {
        std::unique_lock<std::mutex> lock(m_);
        cv_.wait(lock, [this] { return abort_ || !q_.empty(); });
        if (q_.empty())
            return nullptr;
        AVPacket *pkt = q_.front();
        q_.pop_front();
        cv_.notify_all();
        return pkt;
    }

    // 非阻塞取包；空队列返回 nullptr（seek 排空用，避免 flush 竞态死锁）
    AVPacket *tryPop()
    {
        std::unique_lock<std::mutex> lock(m_);
        if (q_.empty())
            return nullptr;
        AVPacket *pkt = q_.front();
        q_.pop_front();
        cv_.notify_all();
        return pkt;
    }

    void flush()
    {
        std::lock_guard<std::mutex> lock(m_);
        for (AVPacket *pkt : q_)
            av_packet_free(&pkt);
        q_.clear();
        cv_.notify_all();
    }

    void abort()
    {
        std::lock_guard<std::mutex> lock(m_);
        abort_ = true;
        cv_.notify_all();
    }

    void start()
    {
        std::lock_guard<std::mutex> lock(m_);
        abort_ = false;
    }

    bool aborted() const
    {
        std::lock_guard<std::mutex> lock(m_);
        return abort_;
    }

    int size() const
    {
        std::lock_guard<std::mutex> lock(m_);
        return static_cast<int>(q_.size());
    }

private:
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<AVPacket *> q_;
    bool abort_ = false;
    int maxPackets_ = 128;
};

} // namespace media
