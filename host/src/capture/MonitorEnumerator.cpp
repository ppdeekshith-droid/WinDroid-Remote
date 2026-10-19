#include "MonitorEnumerator.h"
#include <exception>
#include <winrt/base.h>
namespace windroid {
std::vector<MonitorInfo> enumerateMonitors() {
    struct Context { std::vector<MonitorInfo> monitors; std::exception_ptr error; } context;
    const auto callback = [](HMONITOR handle, HDC, LPRECT, LPARAM data) -> BOOL {
        auto& ctx = *reinterpret_cast<Context*>(data);
        try {
            MONITORINFOEXW info{}; info.cbSize = sizeof(info);
            if (!GetMonitorInfoW(handle, &info)) winrt::throw_last_error();
            ctx.monitors.push_back({handle, info.rcMonitor, info.rcWork,
                (info.dwFlags & MONITORINFOF_PRIMARY) != 0, info.szDevice});
            return TRUE;
        } catch (...) { ctx.error = std::current_exception(); return FALSE; }
    };
    const BOOL ok = EnumDisplayMonitors(nullptr, nullptr, callback, reinterpret_cast<LPARAM>(&context));
    if (context.error) std::rethrow_exception(context.error);
    if (!ok) winrt::throw_last_error();
    return context.monitors;
}
} // namespace windroid
