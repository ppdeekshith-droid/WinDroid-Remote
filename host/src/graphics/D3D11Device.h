#pragma once
#include <d3d11.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <memory>
#include <mutex>
#include <vector>
#include <string>
#include "CapturedFrame.h"

namespace windroid {
struct CpuFrame {
    std::uint32_t width{}, height{}, stride{};
    std::vector<std::uint8_t> bgra;
};
class D3D11Device final {
public:
    static std::shared_ptr<D3D11Device> create();
    ID3D11Device* native() const noexcept { return device_.get(); }
    const winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice& winrtDevice() const noexcept { return projected_; }
    HRESULT removedReason() const noexcept { return device_->GetDeviceRemovedReason(); }
    const std::wstring& adapterDescription() const noexcept { return adapterDescription_; }
    // Blocking GPU completion/CPU readback. Call only from a preview worker.
    // One cached staging texture per device, serialized and replaced on resize.
    CpuFrame readback(const FramePtr& frame);
private:
    D3D11Device() = default;
    winrt::com_ptr<ID3D11Device> device_;
    winrt::com_ptr<ID3D11DeviceContext> context_;
    winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice projected_{nullptr};
    std::mutex readbackMutex_;
    winrt::com_ptr<ID3D11Texture2D> staging_;
    std::wstring adapterDescription_;
};
} // namespace windroid
