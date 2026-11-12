#pragma once

// Windows 系统主音量控制（IAudioEndpointVolume）
// 惰性初始化：仅在首次调用时访问 COM，避免启动/退出期 COM 竞态
class SystemVolume {
public:
    SystemVolume() = default;
    ~SystemVolume();

    SystemVolume(const SystemVolume &) = delete;
    SystemVolume &operator=(const SystemVolume &) = delete;

    // 相对调整百分点（-100..+100），返回调整后音量 0-100；失败返回 -1
    double adjust(int deltaPercent);
    // 绝对设置 0-100
    bool setLevel(double percent);
    // 当前音量 0-100；失败返回 -1
    double level() const;
    bool muted() const;
    bool setMuted(bool muted);

private:
    bool ensureEndpoint() const;

    mutable void *endpoint_ = nullptr; // IAudioEndpointVolume*
    mutable bool initAttempted_ = false;
};
