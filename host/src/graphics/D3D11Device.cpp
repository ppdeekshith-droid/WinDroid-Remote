#include "D3D11Device.h"
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <cstring>
#include <stdexcept>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "windowsapp.lib")

namespace windroid {
std::shared_ptr<D3D11Device> D3D11Device::create() {
    auto result = std::shared_ptr<D3D11Device>(new D3D11Device);
    winrt::check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
        result->device_.put(), nullptr, result->context_.put()));
    auto multithread = result->context_.as<ID3D11Multithread>();
    multithread->SetMultithreadProtected(TRUE);
    auto dxgi = result->device_.as<IDXGIDevice>();
    winrt::com_ptr<IDXGIAdapter> adapter;
    winrt::check_hresult(dxgi->GetAdapter(adapter.put()));
    DXGI_ADAPTER_DESC1 adapterDesc{};
    winrt::check_hresult(adapter.as<IDXGIAdapter1>()->GetDesc1(&adapterDesc));
    if (adapterDesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) winrt::throw_hresult(DXGI_ERROR_UNSUPPORTED);
    result->adapterDescription_ = adapterDesc.Description;
    winrt::com_ptr<IInspectable> inspectable;
    winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(), inspectable.put()));
    result->projected_ = inspectable.as<winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice>();
    return result;
}
CpuFrame D3D11Device::readback(const FramePtr& frame) {
    if (!frame || frame->device.get() != this) throw std::invalid_argument("Frame belongs to a different device");
    std::lock_guard lock(readbackMutex_);
    winrt::check_hresult(removedReason());
    D3D11_TEXTURE2D_DESC desc{}; frame->texture->GetDesc(&desc);
    desc.Width = frame->width; desc.Height = frame->height;
    desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ; desc.MiscFlags = 0;
    D3D11_TEXTURE2D_DESC cached{};
    if (staging_) staging_->GetDesc(&cached);
    if (!staging_ || cached.Width != desc.Width || cached.Height != desc.Height || cached.Format != desc.Format) {
        staging_ = nullptr;
        winrt::check_hresult(device_->CreateTexture2D(&desc, nullptr, staging_.put()));
    }
    const D3D11_BOX box{0, 0, 0, desc.Width, desc.Height, 1};
    context_->CopySubresourceRegion(staging_.get(), 0, 0, 0, 0, frame->texture.get(), 0, &box);
    CpuFrame cpu{desc.Width, desc.Height, desc.Width * 4, {}};
    cpu.bgra.resize(static_cast<std::size_t>(cpu.stride) * cpu.height);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    winrt::check_hresult(context_->Map(staging_.get(), 0, D3D11_MAP_READ, 0, &mapped));
    for (std::uint32_t y = 0; y < cpu.height; ++y)
        std::memcpy(cpu.bgra.data() + static_cast<std::size_t>(y) * cpu.stride,
            static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch, cpu.stride);
    context_->Unmap(staging_.get(), 0);
    return cpu;
}
} // namespace windroid
