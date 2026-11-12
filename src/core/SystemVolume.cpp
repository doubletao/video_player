#include "core/SystemVolume.h"

#include <Windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>

#include <algorithm>

namespace {

// RAII：COM 初始化（仅在本调用成功时才 Uninitialize，避免卸掉 Qt/其他组件的 COM）
class ComInit {
public:
    ComInit()
        : hr_(CoInitializeEx(nullptr, COINIT_MULTITHREADED))
    {
    }
    ~ComInit()
    {
        if (SUCCEEDED(hr_))
            CoUninitialize();
    }

private:
    HRESULT hr_;
};

} // namespace

SystemVolume::~SystemVolume()
{
    if (endpoint_) {
        static_cast<IAudioEndpointVolume *>(endpoint_)->Release();
        endpoint_ = nullptr;
    }
}

bool SystemVolume::ensureEndpoint() const
{
    if (initAttempted_)
        return endpoint_ != nullptr;
    initAttempted_ = true;

    static ComInit com;

    IMMDeviceEnumerator *enumerator = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator),
                                  reinterpret_cast<void **>(&enumerator));
    if (FAILED(hr) || !enumerator)
        return false;

    IMMDevice *device = nullptr;
    hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    if (SUCCEEDED(hr) && device) {
        IAudioEndpointVolume *endpoint = nullptr;
        hr = device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void **>(&endpoint));
        if (SUCCEEDED(hr) && endpoint)
            endpoint_ = endpoint;
        device->Release();
    }
    enumerator->Release();
    return endpoint_ != nullptr;
}

double SystemVolume::level() const
{
    if (!ensureEndpoint())
        return -1.0;
    float level = 0.f;
    const HRESULT hr =
        static_cast<IAudioEndpointVolume *>(endpoint_)->GetMasterVolumeLevelScalar(&level);
    if (FAILED(hr))
        return -1.0;
    return level * 100.0;
}

bool SystemVolume::setLevel(double percent)
{
    if (!ensureEndpoint())
        return false;
    percent = std::clamp(percent, 0.0, 100.0);
    const float scalar = static_cast<float>(percent / 100.0);
    return SUCCEEDED(static_cast<IAudioEndpointVolume *>(endpoint_)->SetMasterVolumeLevelScalar(
        scalar, nullptr));
}

double SystemVolume::adjust(int deltaPercent)
{
    const double current = level();
    if (current < 0)
        return -1.0;
    if (!setLevel(current + deltaPercent))
        return -1.0;
    return level();
}

bool SystemVolume::muted() const
{
    if (!ensureEndpoint())
        return false;
    BOOL muted = FALSE;
    static_cast<IAudioEndpointVolume *>(endpoint_)->GetMute(&muted);
    return muted == TRUE;
}

bool SystemVolume::setMuted(bool muted)
{
    if (!ensureEndpoint())
        return false;
    return SUCCEEDED(
        static_cast<IAudioEndpointVolume *>(endpoint_)->SetMute(muted ? TRUE : FALSE, nullptr));
}
