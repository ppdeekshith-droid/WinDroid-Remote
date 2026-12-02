#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

namespace {
constexpr int WINDOW_WIDTH = 960;
constexpr int WINDOW_HEIGHT = 540;
constexpr double TARGET_FPS = 60.0;
constexpr double FRAME_DURATION_SEC = 1.0 / TARGET_FPS;

LARGE_INTEGER g_frequency;
LARGE_INTEGER g_start_time;
std::uint64_t g_frame_count = 0;
double g_measured_fps = 0.0;
double g_last_fps_calc_time = 0.0;
std::uint64_t g_last_fps_frame = 0;

double getTimeSec() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart - g_start_time.QuadPart) / g_frequency.QuadPart;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);

        RECT client;
        GetClientRect(hwnd, &client);
        int w = client.right - client.left;
        int h = client.bottom - client.top;

        HDC memDC = CreateCompatibleDC(hdc);
        HBITMAP memBitmap = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ oldBitmap = SelectObject(memDC, memBitmap);

        // Background
        HBRUSH bgBrush = CreateSolidBrush(RGB(18, 18, 24));
        FillRect(memDC, &client, bgBrush);
        DeleteObject(bgBrush);

        double t = getTimeSec();

        // 1. Moving colored banner across the top
        int bannerHeight = 60;
        int numSegments = 16;
        int segWidth = w / numSegments;
        for (int i = 0; i < numSegments; ++i) {
            double phase = t * 2.0 + (static_cast<double>(i) / numSegments) * 6.2831853;
            int r = static_cast<int>(127.0 + 127.0 * std::sin(phase));
            int g = static_cast<int>(127.0 + 127.0 * std::sin(phase + 2.094));
            int b = static_cast<int>(127.0 + 127.0 * std::sin(phase + 4.188));
            HBRUSH segBrush = CreateSolidBrush(RGB(r, g, b));
            RECT segRect = { i * segWidth, 0, (i + 1) * segWidth, bannerHeight };
            FillRect(memDC, &segRect, segBrush);
            DeleteObject(segBrush);
        }

        // 2. High-speed bouncing ticker box
        double boxPeriodX = 2.0; // 2 seconds per roundtrip
        double boxPeriodY = 1.3;
        double normX = 0.5 - 0.5 * std::cos(t * 6.2831853 / boxPeriodX);
        double normY = 0.5 - 0.5 * std::cos(t * 6.2831853 / boxPeriodY);

        int boxSize = 70;
        int minX = 20, maxX = w - boxSize - 20;
        int minY = bannerHeight + 20, maxY = h - boxSize - 20;
        int boxX = minX + static_cast<int>(normX * (maxX - minX));
        int boxY = minY + static_cast<int>(normY * (maxY - minY));

        HBRUSH boxBrush = CreateSolidBrush(RGB(240, 200, 20));
        RECT boxRect = { boxX, boxY, boxX + boxSize, boxY + boxSize };
        FillRect(memDC, &boxRect, boxBrush);
        DeleteObject(boxBrush);

        // Draw cross inside the moving box
        HPEN boxPen = CreatePen(PS_SOLID, 3, RGB(0, 0, 0));
        HGDIOBJ oldPen = SelectObject(memDC, boxPen);
        MoveToEx(memDC, boxX, boxY, nullptr);
        LineTo(memDC, boxX + boxSize, boxY + boxSize);
        MoveToEx(memDC, boxX + boxSize, boxY, nullptr);
        LineTo(memDC, boxX, boxY + boxSize);
        SelectObject(memDC, oldPen);
        DeleteObject(boxPen);

        // 3. Spinning wheel
        int wheelRadius = 55;
        int wheelCenterX = w - 120;
        int wheelCenterY = h / 2 + 30;
        double angle = t * 6.2831853 * 1.5; // 1.5 revs per second
        HPEN wheelPen = CreatePen(PS_SOLID, 4, RGB(50, 180, 255));
        oldPen = SelectObject(memDC, wheelPen);
        MoveToEx(memDC, wheelCenterX, wheelCenterY, nullptr);
        LineTo(memDC,
               wheelCenterX + static_cast<int>(wheelRadius * std::cos(angle)),
               wheelCenterY + static_cast<int>(wheelRadius * std::sin(angle)));
        SelectObject(memDC, oldPen);
        DeleteObject(wheelPen);

        // Circle outline
        HPEN circlePen = CreatePen(PS_SOLID, 2, RGB(100, 100, 120));
        oldPen = SelectObject(memDC, circlePen);
        HGDIOBJ oldBr = SelectObject(memDC, GetStockObject(NULL_BRUSH));
        Ellipse(memDC, wheelCenterX - wheelRadius, wheelCenterY - wheelRadius,
                wheelCenterX + wheelRadius, wheelCenterY + wheelRadius);
        SelectObject(memDC, oldBr);
        SelectObject(memDC, oldPen);
        DeleteObject(circlePen);

        // 4. Large Text Info (Frame Counter & Timestamps)
        SetBkMode(memDC, TRANSPARENT);
        HFONT hFont = CreateFontW(36, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Consolas");
        HGDIOBJ oldFont = SelectObject(memDC, hFont);

        SetTextColor(memDC, RGB(255, 255, 255));
        wchar_t buf[128];
        swprintf_s(buf, L"FRAME: #%08llu", g_frame_count);
        TextOutW(memDC, 30, bannerHeight + 30, buf, static_cast<int>(wcslen(buf)));

        swprintf_s(buf, L"TIME:  %08.3f s", t);
        TextOutW(memDC, 30, bannerHeight + 75, buf, static_cast<int>(wcslen(buf)));

        SetTextColor(memDC, RGB(74, 222, 128));
        swprintf_s(buf, L"FPS:   %.1f (Target 60.0)", g_measured_fps);
        TextOutW(memDC, 30, bannerHeight + 120, buf, static_cast<int>(wcslen(buf)));

        SetTextColor(memDC, RGB(180, 180, 180));
        HFONT hSmallFont = CreateFontW(22, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        SelectObject(memDC, hSmallFont);
        swprintf_s(buf, L"WinDroid Video Test Generator  |  Continuous 60 FPS Synthetic Motion");
        TextOutW(memDC, 30, h - 45, buf, static_cast<int>(wcslen(buf)));

        SelectObject(memDC, oldFont);
        DeleteObject(hFont);
        DeleteObject(hSmallFont);

        BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, oldBitmap);
        DeleteObject(memBitmap);
        DeleteDC(memDC);

        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1; // Prevent flicker
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}
} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
    QueryPerformanceFrequency(&g_frequency);
    QueryPerformanceCounter(&g_start_time);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"WinDroidVideoTestPatternClass";

    if (!RegisterClassExW(&wc)) return 1;

    HWND hwnd = CreateWindowExW(
        WS_EX_APPWINDOW,
        wc.lpszClassName,
        L"WinDroid 60 FPS Video Test Pattern",
        WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT,
        WINDOW_WIDTH, WINDOW_HEIGHT,
        nullptr, nullptr, hInstance, nullptr);

    if (!hwnd) return 2;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // Frame loop targeting 60 FPS
    double next_frame_time = getTimeSec();
    g_last_fps_calc_time = next_frame_time;

    MSG msg{};
    while (msg.message != WM_QUIT) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        double now = getTimeSec();
        if (now >= next_frame_time) {
            ++g_frame_count;
            if (now - g_last_fps_calc_time >= 1.0) {
                g_measured_fps = static_cast<double>(g_frame_count - g_last_fps_frame) / (now - g_last_fps_calc_time);
                g_last_fps_calc_time = now;
                g_last_fps_frame = g_frame_count;
            }

            InvalidateRect(hwnd, nullptr, FALSE);
            UpdateWindow(hwnd);

            next_frame_time += FRAME_DURATION_SEC;
            if (now > next_frame_time + FRAME_DURATION_SEC) {
                next_frame_time = now + FRAME_DURATION_SEC;
            }
        } else {
            // High-precision sleep
            double remaining_ms = (next_frame_time - now) * 1000.0;
            if (remaining_ms > 2.0) {
                Sleep(static_cast<DWORD>(remaining_ms - 1.0));
            } else {
                YieldProcessor();
            }
        }
    }

    return 0;
}
