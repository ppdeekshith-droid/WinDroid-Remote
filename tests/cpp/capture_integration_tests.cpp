#include "capture/MonitorEnumerator.h"
#include "capture/WgcCapture.h"
#include "graphics/D3D11Device.h"
#include <winrt/Windows.Graphics.Capture.h>
#include <chrono>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
bool unavailable(HRESULT hr) {
    return hr == E_NOTIMPL || hr == E_ACCESSDENIED || hr == REGDB_E_CLASSNOTREG ||
           hr == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) ||
           hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DISABLED_BY_POLICY) ||
           hr == DXGI_ERROR_UNSUPPORTED || hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE ||
           hr == E_INVALIDARG || hr == HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
}
struct TestWindow {
    HWND handle{};
    unsigned tick{};
    static LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wp, LPARAM lp) {
        if (message == WM_PAINT) {
            PAINTSTRUCT paint{};
            const auto dc = BeginPaint(window, &paint);
            RECT rect{}; GetClientRect(window, &rect);
            const auto color = static_cast<unsigned>(GetWindowLongPtrW(window, GWLP_USERDATA));
            const auto brush = CreateSolidBrush(RGB(color % 255, 80, 160));
            FillRect(dc, &rect, brush);
            DeleteObject(brush);
            EndPaint(window, &paint);
            return 0;
        }
        return DefWindowProcW(window, message, wp, lp);
    }
    TestWindow() {
        WNDCLASSW cls{};
        cls.lpfnWndProc = procedure;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"WinDroidCaptureIntegrationFixture";
        check(RegisterClassW(&cls) != 0, "register test window failed");
        handle = CreateWindowExW(0, cls.lpszClassName, L"WinDroid capture integration fixture",
                                 WS_POPUP | WS_VISIBLE, 40, 40, 320, 240,
                                 nullptr, nullptr, cls.hInstance, nullptr);
        check(handle != nullptr, "create test window failed");
    }
    void pump() {
        SetWindowLongPtrW(handle, GWLP_USERDATA, ++tick);
        InvalidateRect(handle, nullptr, FALSE);
        UpdateWindow(handle);
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message); DispatchMessageW(&message);
        }
    }
    ~TestWindow() { if (handle) DestroyWindow(handle); }
};
void observe(windroid::WgcCapture& capture, const windroid::MonitorInfo& monitor,
             const char* scenario, unsigned iteration, TestWindow& stimulus) {
    auto deadline = std::chrono::steady_clock::now() + 10s;
    std::uint64_t previous = 0;
    unsigned observed = 0;
    while (observed < 3 && std::chrono::steady_clock::now() < deadline) {
        stimulus.pump();
        auto frame = capture.pop();
        if (!frame) {
            const auto stats = capture.stats();
            check(stats.status == windroid::CaptureStatus::Running, "capture left Running while awaiting frame");
            std::this_thread::sleep_for(10ms);
            continue;
        }
        check(frame->texture != nullptr && frame->device != nullptr, "real frame must own GPU texture/device");
        check(frame->sequence > previous, "captured sequence must increase");
        previous = frame->sequence;
        const auto width = static_cast<unsigned>(monitor.bounds.right - monitor.bounds.left);
        const auto height = static_cast<unsigned>(monitor.bounds.bottom - monitor.bounds.top);
        check(frame->width == width && frame->height == height, "frame dimensions differ from enumerated monitor");
        D3D11_TEXTURE2D_DESC desc{};
        frame->texture->GetDesc(&desc);
        check(desc.Width >= width && desc.Height >= height, "texture smaller than reported content");
        check(desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM, "unexpected capture texture format");
        const auto stats = capture.stats();
        check(stats.width == width && stats.height == height, "metrics dimensions differ from monitor");
        check(stats.published > 0 && stats.received >= stats.published, "invalid frame metrics");
        ++observed;
        std::cout << "OBSERVED " << scenario << " iteration=" << iteration
                  << " monitor=" << monitor.handle << " frame=" << frame->sequence
                  << " resolution=" << frame->width << 'x' << frame->height
                  << " texture=" << desc.Width << 'x' << desc.Height
                  << " timestamp100ns=" << frame->timestamp100ns << std::endl;
        // Each required frame has its own bounded ten-second deadline.
        deadline = std::chrono::steady_clock::now() + 10s;
    }
    check(observed == 3, "timed out after ten seconds waiting for a real desktop frame");
}
void windowResize(windroid::WgcCapture& capture, TestWindow& window) {
    const auto hr = capture.startWindow(window.handle);
    if (unavailable(hr)) {
        std::cout << "SKIP real_owned_window_resize_policy: window capture unavailable HRESULT=0x"
                  << std::hex << static_cast<unsigned long>(hr) << std::dec << '\n';
        return;
    }
    check(SUCCEEDED(hr), "test window capture start failed");
    bool checkedReadbackArguments = false;
    auto waitSize = [&](unsigned width, unsigned height) {
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (std::chrono::steady_clock::now() < deadline) {
            window.pump();
            auto frame = capture.pop();
            if (frame && frame->width == width && frame->height == height) {
                check(frame->texture != nullptr, "resized window frame has no texture");
                D3D11_TEXTURE2D_DESC desc{}; frame->texture->GetDesc(&desc);
                check(desc.Width >= width && desc.Height >= height, "resize texture too small");
                if (!checkedReadbackArguments) {
                    bool rejectedNull = false, rejectedOwner = false;
                    try { (void)frame->device->readback({}); }
                    catch (const std::invalid_argument&) { rejectedNull = true; }
                    const auto other = windroid::D3D11Device::create();
                    try { (void)other->readback(frame); }
                    catch (const std::invalid_argument&) { rejectedOwner = true; }
                    check(rejectedNull && rejectedOwner, "readback must reject null and foreign-device frames");
                    checkedReadbackArguments = true;
                    std::cout << "PASS real_device_readback_invalid_arguments\n";
                }
                std::cout << "OBSERVED owned_window frame=" << frame->sequence << " resolution="
                          << frame->width << 'x' << frame->height << std::endl;
                return;
            }
            check(capture.stats().status == windroid::CaptureStatus::Running, "window capture left Running");
            std::this_thread::sleep_for(10ms);
        }
        throw std::runtime_error("ten-second timeout awaiting owned-window dimensions");
    };
    waitSize(320, 240);
    const auto resizes = capture.stats().resizes;
    check(SetWindowPos(window.handle, nullptr, 0, 0, 480, 300, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
          "resize test-owned window failed");
    waitSize(480, 300);
    check(capture.stats().resizes > resizes, "real window resize did not increment resize metric");
    capture.stop();
    std::cout << "PASS real_owned_window_resize_policy\n";
}
void retainedLeases(windroid::WgcCapture& capture, TestWindow& window) {
    const auto hr = capture.startWindow(window.handle);
    if (unavailable(hr)) {
        std::cout << "SKIP real_outstanding_lease_bound_readback_after_stop_and_restart: window capture unavailable HRESULT=0x"
                  << std::hex << static_cast<unsigned long>(hr) << std::dec << '\n';
        return;
    }
    check(SUCCEEDED(hr), "lease test capture start failed");
    auto nextFrame = [&] {
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        while (std::chrono::steady_clock::now() < deadline) {
            window.pump();
            if (auto frame = capture.pop()) return frame;
            check(capture.stats().status == windroid::CaptureStatus::Running, "lease test left Running");
            std::this_thread::sleep_for(10ms);
        }
        throw std::runtime_error("ten-second timeout awaiting retained frame");
    };
    auto first = nextFrame();
    auto second = nextFrame();
    check(first->sequence < second->sequence, "retained leases must be distinct frames");
    const auto before = first->device->readback(first);
    const auto published = capture.stats().published;
    const auto deadline = std::chrono::steady_clock::now() + 200ms;
    while (std::chrono::steady_clock::now() < deadline) {
        window.pump();
        std::this_thread::sleep_for(10ms);
    }
    check(capture.stats().published == published, "capture exceeded two outstanding leases");
    check(!capture.pop(), "capture queued a third frame while two leases were pinned");
    capture.stop();
    check(capture.stats().status == windroid::CaptureStatus::Stopped, "stop with pinned leases failed");
    check(!capture.latest(), "stop with pinned leases left queue populated");
    check(capture.startWindow(window.handle) == HRESULT_FROM_WIN32(ERROR_BUSY),
          "restart must reject outstanding old-generation leases");
    // These are actual GPU reads after stop; equality proves the held frame stayed stable.
    // A stuck driver read is bounded by the outer CTest process timeout.
    const auto after = first->device->readback(first);
    const auto other = second->device->readback(second);
    check(after.width == first->width && after.height == first->height &&
          after.stride == first->width * 4 &&
          after.bgra.size() == static_cast<std::size_t>(after.stride) * after.height,
          "retained frame readback dimensions/size invalid");
    check(before.bgra == after.bgra, "retained GPU frame changed across stop/restart rejection");
    check(other.width == second->width && other.height == second->height && !other.bgra.empty(),
          "second retained lease readback failed");
    std::cout << "OBSERVED retained_after_stop frames=" << first->sequence << ',' << second->sequence
              << " resolution=" << after.width << 'x' << after.height
              << " bytes=" << after.bgra.size() << std::endl;
    first.reset();
    second.reset();
    check(SUCCEEDED(capture.startWindow(window.handle)), "restart after releasing leases failed");
    auto recovered = nextFrame();
    check(recovered->texture != nullptr, "restart did not produce a real frame");
    recovered.reset();
    capture.stop();
    std::cout << "PASS real_outstanding_lease_bound_readback_after_stop_and_restart\n";
}
void excludedWindow(windroid::WgcCapture& capture, TestWindow& window) {
    if (!SetWindowDisplayAffinity(window.handle, WDA_EXCLUDEFROMCAPTURE)) {
        std::cout << "SKIP owned_window_capture_exclusion: affinity error=" << GetLastError() << '\n';
        return;
    }
    const auto hr = capture.startWindow(window.handle);
    if (unavailable(hr)) {
        std::cout << "SKIP owned_window_capture_exclusion: window capture unavailable HRESULT=0x"
                  << std::hex << static_cast<unsigned long>(hr) << std::dec << '\n';
        SetWindowDisplayAffinity(window.handle, WDA_NONE);
        return;
    }
    const bool noFrame = !capture.latest();
    capture.stop();
    check(SetWindowDisplayAffinity(window.handle, WDA_NONE) != FALSE, "restore owned window affinity failed");
    if (hr == E_ACCESSDENIED) {
        check(noFrame, "denied capture published a frame");
        std::cout << "PASS real_owned_window_access_denied HRESULT=0x80070005\n";
    } else {
        std::cout << "SKIP real_permission_denial: exclusion returned HRESULT=0x"
                  << std::hex << static_cast<unsigned long>(hr) << std::dec
                  << "; success or black frames do not prove denial handling\n";
    }
}
void stopped(windroid::WgcCapture& capture) {
    capture.stop();
    capture.stop();
    check(capture.stats().status == windroid::CaptureStatus::Stopped, "stop did not reach Stopped");
    check(!capture.latest() && !capture.pop(), "stop did not clear queued frames");
    const auto received = capture.stats().received;
    std::this_thread::sleep_for(100ms);
    check(capture.stats().received == received && !capture.latest(), "frames arrived after stop returned");
}
}
int main() {
    bool observedEnvironment = false;
    try {
        // Monitor rectangles and WGC content are compared in physical pixels.
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct ApartmentCleanup { ~ApartmentCleanup() { winrt::uninit_apartment(); } } cleanup;
        if (!winrt::Windows::Graphics::Capture::GraphicsCaptureSession::IsSupported()) {
            std::cout << "SKIP integration: Windows Graphics Capture is unavailable\n";
            return 77;
        }
        const auto desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
        if (!desktop) {
            std::cout << "SKIP integration: no accessible interactive input desktop, error=" << GetLastError() << '\n';
            return 77;
        }
        CloseDesktop(desktop);
        const auto monitors = windroid::enumerateMonitors();
        if (monitors.empty()) {
            std::cout << "SKIP integration: no connected desktop monitors\n";
            return 77;
        }
        std::set<HMONITOR> unique;
        unsigned primary = 0;
        for (const auto& monitor : monitors) {
            check(monitor.handle && unique.insert(monitor.handle).second, "duplicate/null enumerated handle");
            MONITORINFOEXW native{}; native.cbSize = sizeof(native);
            check(GetMonitorInfoW(monitor.handle, &native) != FALSE, "enumerated monitor is invalid");
            check(EqualRect(&monitor.bounds, &native.rcMonitor) != FALSE, "monitor bounds mismatch Win32");
            check(EqualRect(&monitor.workArea, &native.rcWork) != FALSE, "monitor work area mismatch Win32");
            check(monitor.deviceName == native.szDevice, "monitor device name mismatch Win32");
            check(monitor.primary == ((native.dwFlags & MONITORINFOF_PRIMARY) != 0), "primary flag mismatch");
            check(monitor.bounds.right > monitor.bounds.left && monitor.bounds.bottom > monitor.bounds.top,
                  "monitor has invalid dimensions");
            primary += monitor.primary ? 1 : 0;
            std::wcout << L"MONITOR " << monitor.deviceName << L" resolution="
                       << monitor.bounds.right - monitor.bounds.left << L'x'
                       << monitor.bounds.bottom - monitor.bounds.top << std::endl;
        }
        check(primary == 1, "expected exactly one primary monitor");
        std::cout << "PASS real_monitor_enumeration count=" << monitors.size() << std::endl;
        TestWindow stimulus;
        windroid::WgcCapture capture;
        for (unsigned cycle = 1; cycle <= 3; ++cycle) {
            const auto hr = capture.start(monitors.front().handle);
            if (cycle == 1 && unavailable(hr)) {
                std::cout << "SKIP integration: initial WGC start unavailable HRESULT=0x"
                          << std::hex << static_cast<unsigned long>(hr) << std::dec << '\n';
                return 77;
            }
            if (FAILED(hr)) {
                std::cerr << "start HRESULT=0x" << std::hex << static_cast<unsigned long>(hr) << std::dec << '\n';
                throw std::runtime_error("real capture start failed");
            }
            observedEnvironment = true;
            observe(capture, monitors.front(), "start_stop", cycle, stimulus);
            stopped(capture);
        }
        std::cout << "PASS real_start_stop_three_cycles\n";
        unsigned index = 0;
        for (const auto& monitor : monitors) {
            check(SetWindowPos(stimulus.handle, nullptr, monitor.bounds.left + 40, monitor.bounds.top + 40,
                               0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
                  "move test-owned stimulus to monitor failed");
            check(SUCCEEDED(capture.start(monitor.handle)), "monitor switch start failed");
            observe(capture, monitor, "monitor_switch", ++index, stimulus);
            // Deliberately leave capture running: next start must switch safely.
        }
        if (monitors.size() > 1) {
            check(SUCCEEDED(capture.start(monitors.front().handle)), "switch back failed");
            check(SetWindowPos(stimulus.handle, nullptr, monitors.front().bounds.left + 40,
                               monitors.front().bounds.top + 40, 0, 0,
                               SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE, "move stimulus back failed");
            observe(capture, monitors.front(), "switch_back", ++index, stimulus);
            std::cout << "PASS switch_all_available_monitors count=" << monitors.size() << '\n';
        } else {
            std::cout << "SKIP physical_multi_monitor_switch: only one monitor connected\n";
        }
        stopped(capture);
        windowResize(capture, stimulus);
        stopped(capture);
        retainedLeases(capture, stimulus);
        excludedWindow(capture, stimulus);
        std::cout << "SKIP physical_resolution_change: no destructive display reconfiguration\n"
                     "SKIP physical_device_loss: no adapter removal or reset\n"
                     "SKIP lock_unlock: no system locking\n";
        return 0;
    } catch (const winrt::hresult_error& e) {
        if (!observedEnvironment && unavailable(e.code())) {
            std::cout << "SKIP integration: unavailable WinRT environment HRESULT=0x"
                      << std::hex << static_cast<unsigned long>(e.code()) << '\n';
            return 77;
        }
        std::cerr << "FAIL integration HRESULT=0x" << std::hex << static_cast<unsigned long>(e.code()) << '\n';
    } catch (const std::exception& e) {
        std::cerr << "FAIL integration: " << e.what() << '\n';
    } catch (...) {
        std::cerr << "FAIL integration: unknown exception\n";
    }
    return 1;
}
