#include "host_window.h"
#include "stream/SignalingClient.h"
#include "ui/CapturePreviewWidget.h"
#include "capture/MonitorEnumerator.h"
#include "capture/WgcCapture.h"
#include "graphics/D3D11Device.h"
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <wtsapi32.h>
#include <dxgi.h>
#include <psapi.h>
#include <stdexcept>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>
#pragma comment(lib, "wtsapi32.lib")

namespace windroid {
namespace {
using Clock = std::chrono::steady_clock;
QString errorText(HRESULT error) { return QStringLiteral("0x%1").arg(static_cast<quint32>(error), 8, 16, QLatin1Char('0')); }
std::uint64_t processTime() {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
    auto value = [](FILETIME t) { return (std::uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return value(kernel) + value(user);
}
QString adapterName(const FramePtr& frame) {
    winrt::com_ptr<IDXGIDevice> device;
    if (FAILED(frame->device->native()->QueryInterface(__uuidof(IDXGIDevice), device.put_void()))) return {};
    winrt::com_ptr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(device->GetAdapter(adapter.put())) || FAILED(adapter->GetDesc(&desc))) return {};
    return QString::fromWCharArray(desc.Description);
}
}

struct HostWindow::Impl {
    HostWindow* owner;
    HostOptions options;
    CapturePreviewWidget* preview{};
    QComboBox* selector{};
    QPushButton *start{}, *stop{}, *refresh{};
    QLabel* diagnostics{};
    QTimer* timer{};
    QFile output;
    QElapsedTimer elapsed;
    std::vector<MonitorInfo> monitors;
    bool locked{}, registered{}, closing{}, requested{}, test_started{}, test_cancelled{}, screenshot_saved{};
    int result{}, test_cycle{-1};
    qint64 last_log{};
    std::uint64_t previous_callbacks{}, previous_published{}, previous_fresh{}, previous_cpu{processTime()};

    struct Shared {
        std::mutex mutex;
        std::condition_variable wake;
        bool quit{}, run{}, refresh{true};
        HMONITOR monitor{};
        std::uint64_t revision{}, monitor_revision{}, image_revision{}, sequence{};
        QImage image;
        std::vector<MonitorInfo> monitors;
        FrameMetrics metrics;
        QString status{QStringLiteral("Capture stopped")}, adapter;
        std::uint64_t callbacks{}, published{}, dropped{}, backend_replaced{}, resizes{}, fresh{}, replaced{}, device_errors{}, input_sequence{};
        double processing_ms{};
        unsigned retries{};
        bool running{}, clean_stop{};
        std::uint32_t queue_high_water{};
    } shared;
    std::thread worker;
    std::unique_ptr<SignalingClient> signaling;
    bool remote_started_capture{};
    bool remote_capture_pending{};
    Clock::time_point remote_capture_deadline{};
    Clock::time_point last_stream_frame{};
    std::uint64_t shown_monitor_revision{};

    Impl(HostWindow* window, HostOptions settings) : owner(window), options(std::move(settings)) {
        auto* central = new QWidget(owner);
        auto* layout = new QVBoxLayout(central);
        auto* controls = new QHBoxLayout;
        selector = new QComboBox(central); selector->setMinimumWidth(330);
        refresh = new QPushButton(QStringLiteral("Refresh"), central);
        start = new QPushButton(QStringLiteral("Start"), central);
        stop = new QPushButton(QStringLiteral("Stop"), central);
        start->setEnabled(false); stop->setEnabled(false);
        controls->addWidget(selector, 1); controls->addWidget(refresh); controls->addWidget(start); controls->addWidget(stop);
        layout->addLayout(controls);
        preview = new CapturePreviewWidget(central); layout->addWidget(preview, 1);
        diagnostics = new QLabel(QStringLiteral("No capture requested"), central);
        diagnostics->setWordWrap(true); diagnostics->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(diagnostics); owner->setCentralWidget(central);
        owner->setWindowTitle(QStringLiteral("WinDroid Remote - Capture preview")); owner->resize(1000, 680);
        registered = WTSRegisterSessionNotification(reinterpret_cast<HWND>(owner->winId()), NOTIFY_FOR_THIS_SESSION) != FALSE;
        // Check an already locked session too: registration reports subsequent changes only.
        LPWSTR info = nullptr; DWORD bytes = 0;
        if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, &info, &bytes)) {
            auto* session = reinterpret_cast<WTSINFOEXW*>(info);
            if (bytes >= sizeof(WTSINFOEXW) && session->Level == 1)
                locked = session->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
            WTSFreeMemory(info);
        }
        if (!options.diagnostics_path.isEmpty()) {
            output.setFileName(options.diagnostics_path);
            if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                result = 2; owner->statusBar()->showMessage(QStringLiteral("Cannot open diagnostics: ") + output.errorString());
            }
        }
        if (!options.signaling_url.isEmpty() || !options.device_id.isEmpty() || !options.signaling_secret.isEmpty()) {
            try {
                signaling = std::make_unique<SignalingClient>(
                    options.signaling_url.toStdString(),
                    options.device_id.toStdString(),
                    options.signaling_secret.toStdString());
                signaling->start();
                owner->statusBar()->showMessage(
                    QStringLiteral("Authenticated Wi-Fi signaling started; waiting for session requests"));
            } catch (const std::exception& error) {
                owner->statusBar()->showMessage(
                    QStringLiteral("Signaling is not available: ") + QString::fromUtf8(error.what()));
            }
        }
        QObject::connect(start, &QPushButton::clicked, owner, [this] { command(true); });
        QObject::connect(stop, &QPushButton::clicked, owner, [this] { test_cancelled = true; command(false); });
        QObject::connect(refresh, &QPushButton::clicked, owner, [this] { refreshMonitors(); });
        QObject::connect(selector, &QComboBox::currentIndexChanged, owner, [this](int) { if (requested) command(true); });
        elapsed.start();
        worker = std::thread([this] { workerLoop(); });
        timer = new QTimer(owner); timer->setInterval(33);
        QObject::connect(timer, &QTimer::timeout, owner, [this] { tick(); }); timer->start();
        if (options.shutdown_test) QTimer::singleShot(500, owner, [this] { owner->close(); });
        if (options.capture_test_seconds) QTimer::singleShot(options.capture_test_seconds * 1000, owner, [this] { owner->close(); });
    }
    ~Impl() { shutdown(); }

    void command(bool run) {
        const int index = selector->currentIndex();
        run = run && registered && !locked && !closing && index >= 0 && index < int(monitors.size());
        requested = run;
        { std::lock_guard guard(shared.mutex);
          shared.run = run; shared.monitor = run ? monitors[index].handle : nullptr;
          ++shared.revision; shared.image = {}; }
        shared.wake.notify_one();
        if (!run) preview->clearFrame();
        updateControls();
    }
    void updateControls() {
        start->setEnabled(registered && !locked && !closing && !requested && !monitors.empty());
        stop->setEnabled(requested && !closing);
        selector->setEnabled(!locked && !closing); refresh->setEnabled(!closing);
    }
    void refreshMonitors() {
        command(false);
        { std::lock_guard guard(shared.mutex); shared.refresh = true; }
        shared.wake.notify_one();
    }
    void sessionLock(bool value) {
        locked = value;
        test_cancelled = true;
        command(false);
        owner->statusBar()->showMessage(value ? QStringLiteral("Session locked: capture stopped") : QStringLiteral("Session unlocked: press Start to resume"));
    }
    void workerLoop() noexcept {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
            WgcCapture capture;
            std::uint64_t applied = ~std::uint64_t{}, seen_received = 0;
            FrameMetrics previous_metrics;
            bool active = false, desired = false;
            HMONITOR target{};
            unsigned retries = 0;
            auto retry_at = Clock::now();
            for (;;) {
                bool refresh_needed = false, changed = false;
                {
                    std::unique_lock guard(shared.mutex);
                    shared.wake.wait_for(guard, std::chrono::milliseconds(16), [&] { return shared.quit || shared.refresh || shared.revision != applied; });
                    if (shared.quit) break;
                    refresh_needed = std::exchange(shared.refresh, false);
                    if (shared.revision != applied) {
                        applied = shared.revision; desired = shared.run; target = shared.monitor; changed = true;
                    }
                }
                if (changed) {
                    capture.stop(); active = false; retries = 0; seen_received = 0; previous_metrics = {}; retry_at = Clock::now();
                    std::lock_guard guard(shared.mutex); shared.running = false;
                    shared.status = desired ? QStringLiteral("Starting capture") : QStringLiteral("Capture stopped");
                }
                if (refresh_needed) {
                    auto list = enumerateMonitors();
                    std::lock_guard guard(shared.mutex); shared.monitors = std::move(list); ++shared.monitor_revision;
                }
                if (desired && !active && retries <= 3 && Clock::now() >= retry_at) {
                    const HRESULT hr = capture.start(target);
                    active = SUCCEEDED(hr); seen_received = 0; previous_metrics = {};
                    if (!active) { ++retries; retry_at = Clock::now() + std::chrono::milliseconds(400 * retries); }
                    std::lock_guard guard(shared.mutex);
                    shared.running = active; shared.retries = retries;
                    shared.status = active ? QStringLiteral("Capturing") : QStringLiteral("Start failed: ") + errorText(hr);
                    if (!active) ++shared.device_errors;
                }
                if (!active) continue;
                auto metrics = capture.stats();
                {
                    std::lock_guard guard(shared.mutex);
                    shared.callbacks += metrics.received >= seen_received ? metrics.received - seen_received : metrics.received;
                    seen_received = metrics.received; shared.metrics = metrics;
                    shared.queue_high_water = std::max(shared.queue_high_water, metrics.queueHighWater);
                    auto delta = [](std::uint64_t current, std::uint64_t previous) { return current >= previous ? current - previous : current; };
                    shared.published += delta(metrics.published, previous_metrics.published);
                    shared.dropped += delta(metrics.dropped, previous_metrics.dropped);
                    shared.backend_replaced += delta(metrics.replaced, previous_metrics.replaced);
                    shared.resizes += delta(metrics.resizes, previous_metrics.resizes);
                    previous_metrics = metrics;
                }
                if (metrics.status != CaptureStatus::Running) {
                    capture.stop(); active = false; ++retries;
                    retry_at = Clock::now() + std::chrono::milliseconds(400 * retries);
                    std::lock_guard guard(shared.mutex); shared.running = false; shared.retries = retries;
                    ++shared.device_errors;
                    shared.status = retries > 3 ? QStringLiteral("Capture failed; press Stop then Start to retry") : QStringLiteral("Recovering capture");
                    continue;
                }
                auto frame = capture.pop();
                // Consume the bounded backend queue to its newest frame before readback.
                if (auto newer = capture.pop()) frame = std::move(newer);
                if (!frame) continue;
                const auto begin = Clock::now();
                try {
                    auto cpu = frame->device->readback(frame);
                    if (signaling && signaling->streaming()) {
                        const auto now = Clock::now();
                        const auto interval = std::chrono::duration_cast<Clock::duration>(
                            std::chrono::duration<double>(1.0 / 30.0));
                        if (last_stream_frame == Clock::time_point{} || now - last_stream_frame >= interval) {
                            signaling->publish(cpu);
                            last_stream_frame = now;
                        }
                    } else {
                        last_stream_frame = {};
                    }
                    QImage image(cpu.bgra.data(), int(cpu.width), int(cpu.height), int(cpu.stride), QImage::Format_RGB32);
                    image = image.copy();
                    if (image.isNull()) throw std::runtime_error("CPU preview allocation failed");
                    const auto adapter = adapterName(frame);
                    const double duration = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
                    std::lock_guard guard(shared.mutex);
                    if (shared.revision == applied && shared.run && !shared.quit) {
                        if (!shared.image.isNull()) ++shared.replaced;
                        shared.image = std::move(image); shared.image_revision = applied; ++shared.sequence;
                        ++shared.fresh; shared.input_sequence = frame->sequence; shared.processing_ms = duration; shared.adapter = adapter;
                    }
                } catch (...) {
                    frame.reset(); capture.stop(); active = false; ++retries;
                    retry_at = Clock::now() + std::chrono::milliseconds(400 * retries);
                    std::lock_guard guard(shared.mutex); ++shared.device_errors; shared.running = false; shared.retries = retries;
                    shared.status = QStringLiteral("Readback failed; bounded capture recovery");
                }
            }
            capture.stop();
            { std::lock_guard guard(shared.mutex); shared.clean_stop = true; shared.running = false; }
        } catch (...) {
            std::lock_guard guard(shared.mutex);
            shared.running = false; ++shared.device_errors;
            shared.status = QStringLiteral("Capture worker failed; restart application");
        }
    }

    void tick() {
        if (closing) return;
        if (signaling) {
            for (const auto& request : signaling->takeRequests()) {
                const auto session_id = request.value(QStringLiteral("session_id")).toString();
                const auto device_id = request.value(QStringLiteral("device_id")).toString();
                if (session_id.isEmpty() || device_id.isEmpty()) continue;
                const auto decision = QMessageBox::question(
                    owner, QStringLiteral("Allow screen streaming?"),
                    QStringLiteral("Device “%1” requests a live view of this Windows screen. Allow this session?")
                        .arg(device_id),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                const bool approved = decision == QMessageBox::Yes;
                if (!signaling->approveSession(session_id, approved)) {
                    owner->statusBar()->showMessage(QStringLiteral("Could not send the session decision"));
                    continue;
                }
                if (approved) {
                    if (!requested) {
                        remote_capture_pending = true;
                        remote_capture_deadline = Clock::now() + std::chrono::seconds(30);
                    }
                    command(true);
                }
            }
            if (signaling->sessionActive() && remote_capture_pending) {
                remote_started_capture = true;
                remote_capture_pending = false;
            }
            if (remote_capture_pending && Clock::now() >= remote_capture_deadline) {
                remote_capture_pending = false;
                if (requested) command(false);
                owner->statusBar()->showMessage(QStringLiteral("Streaming session failed to start; capture stopped"));
            }
            if (remote_started_capture && !signaling->sessionActive()) {
                remote_started_capture = false;
                if (requested) command(false);
            }
            const auto signaling_error = signaling->error();
            if (!signaling_error.isEmpty())
                owner->statusBar()->showMessage(QStringLiteral("Signaling: ") + signaling_error);
        }
        QImage image;
        std::uint64_t sequence = 0;
        bool changed = false;
        {
            std::lock_guard guard(shared.mutex);
            if (shared.monitor_revision != shown_monitor_revision) {
                shown_monitor_revision = shared.monitor_revision; monitors = shared.monitors; changed = true;
            }
            if (shared.image_revision == shared.revision && requested) {
                image = std::move(shared.image); sequence = shared.sequence;
            }
        }
        if (changed) {
            const QString old_name = selector->currentData().toString();
            selector->blockSignals(true); selector->clear();
            int selected = -1;
            for (const auto& monitor : monitors) {
                const auto name = QString::fromStdWString(monitor.deviceName);
                selector->addItem(QStringLiteral("%1  %2 x %3%4").arg(name).arg(monitor.bounds.right - monitor.bounds.left)
                    .arg(monitor.bounds.bottom - monitor.bounds.top).arg(monitor.primary ? QStringLiteral("  (Primary)") : QString()), name);
                if (old_name == name) selected = selector->count() - 1;
            }
            if (!test_started && options.capture_test_seconds) selected = options.monitor_index;
            else if (selected < 0 && !monitors.empty()) selected = 0;
            selector->setCurrentIndex(selected < selector->count() ? selected : -1);
            selector->blockSignals(false); updateControls();
        }
        if (!image.isNull()) preview->setFrame(std::move(image), sequence);
        if (options.capture_test_seconds && !test_cancelled && !locked) {
            if (!test_started && shown_monitor_revision) {
                test_started = true; test_cycle = 0; command(true);
            }
            const int cycle = std::min(options.exercise_cycles - 1, int(elapsed.elapsed() * options.exercise_cycles / (options.capture_test_seconds * 1000LL)));
            if (test_started && cycle > test_cycle) {
                test_cycle = cycle; command(false);
                QTimer::singleShot(150, owner, [this] {
                    if (closing || locked || test_cancelled) return;
                    if (options.switch_monitor && selector->count() > 1) selector->setCurrentIndex((selector->currentIndex() + 1) % selector->count());
                    command(true);
                });
            }
        }
        if (!options.screenshot_path.isEmpty() && !screenshot_saved && preview->paintedFrames() > 0 && elapsed.elapsed() >= std::min(5000, options.capture_test_seconds * 1000 - 200)) {
            screenshot_saved = true;
            if (!preview->grab().save(options.screenshot_path)) { result = 2; owner->statusBar()->showMessage(QStringLiteral("Screenshot could not be saved")); }
        }
        if (elapsed.elapsed() - last_log >= 1000) writeMetrics();
    }
    void writeMetrics() {
        const qint64 now = elapsed.elapsed();
        const double seconds = std::max(0.001, (now - last_log) / 1000.0);
        const auto cpu = processTime();
        SYSTEM_INFO system{}; GetSystemInfo(&system);
        const double cpu_percent = 100.0 * double(cpu - previous_cpu) / (seconds * 1e7 * std::max(1UL, system.dwNumberOfProcessors));
        previous_cpu = cpu;
        PROCESS_MEMORY_COUNTERS_EX memory{};
        memory.cb = sizeof(memory);
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
        QJsonObject record;
        QString status, adapter;
        {
            std::lock_guard guard(shared.mutex);
            const double callbacks = (shared.callbacks - previous_callbacks) / seconds;
            const double fps = (shared.fresh - previous_fresh) / seconds;
            const double captured_fps = (shared.published - previous_published) / seconds;
            previous_published = shared.published;
            previous_callbacks = shared.callbacks; previous_fresh = shared.fresh;
            status = shared.status; adapter = shared.adapter;
            record = {{"timestamp", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                {"elapsed_ms", now}, {"running", shared.running}, {"clean_stop", shared.clean_stop}, {"exit_code", result}, {"callbacks_per_second", callbacks},
                {"fresh_fps", captured_fps}, {"captured_fps", captured_fps}, {"preview_fps", fps}, {"processing_ms", shared.metrics.processingMs}, {"readback_processing_ms", shared.processing_ms}, {"cpu_percent", cpu_percent},
                {"received", qint64(shared.callbacks)}, {"fresh_frames", qint64(shared.published)}, {"preview_frames", qint64(shared.fresh)},
                {"published", qint64(shared.published)}, {"input_sequence", qint64(shared.input_sequence)},
                {"dropped", qint64(shared.dropped)}, {"replaced", qint64(shared.backend_replaced)},
                {"resizes", qint64(shared.resizes)}, {"queue_depth", int(shared.metrics.queueDepth)},
                {"queue_high_water", int(shared.queue_high_water)}, {"capture_processing_ms", shared.metrics.processingMs},
                {"working_set_bytes", qint64(memory.WorkingSetSize)}, {"private_bytes", qint64(memory.PrivateUsage)}, {"preview_replaced", qint64(shared.replaced)},
                {"preview_queue_depth", shared.image.isNull() ? 0 : 1}, {"backend_queue_capacity", 2},
                {"device_errors", qint64(shared.device_errors)}, {"recovery_attempts", int(shared.retries)},
                {"width", int(shared.metrics.width)}, {"height", int(shared.metrics.height)},
                {"adapter", adapter}, {"error", errorText(shared.metrics.error)}, {"status", status},
                {"painted_frames", qint64(preview->paintedFrames())}, {"locked", locked}};
            const auto stream_stats = signaling ? signaling->statistics() : StreamStatistics::Snapshot{};
            record.insert(QStringLiteral("streaming"), signaling && signaling->streaming());
            record.insert(QStringLiteral("stream_captured_frames"), qint64(stream_stats.captured));
            record.insert(QStringLiteral("stream_submitted_frames"), qint64(stream_stats.submitted));
            record.insert(QStringLiteral("stream_width"), int(stream_stats.width));
            record.insert(QStringLiteral("stream_height"), int(stream_stats.height));
            record.insert(QStringLiteral("stream_conversion_ms"), stream_stats.conversion_ms);
            diagnostics->setText(QStringLiteral("%1 | callbacks/s %2 | captured fps %3 | readback %4 ms | CPU %5%\n%6 | %7 x %8 | dropped %9 | preview replaced %10 | device errors %11")
                .arg(status).arg(callbacks, 0, 'f', 1).arg(captured_fps, 0, 'f', 1).arg(shared.processing_ms, 0, 'f', 2)
                .arg(cpu_percent, 0, 'f', 1).arg(adapter).arg(shared.metrics.width).arg(shared.metrics.height)
                .arg(shared.dropped).arg(shared.replaced).arg(shared.device_errors));
        }
        if (!registered && !closing) owner->statusBar()->showMessage(QStringLiteral("Session notification registration failed: capture disabled"));
        if (output.isOpen()) {
            auto line = QJsonDocument(record).toJson(QJsonDocument::Compact) + '\n';
            if (output.write(line) != line.size() || !output.flush()) result = 2;
        }
        last_log = now;
    }
    void shutdown() {
        if (closing) return;
        closing = true;
        if (timer) timer->stop();
        if (signaling) signaling->stop();
        { std::lock_guard guard(shared.mutex); shared.quit = true; shared.run = false; ++shared.revision; shared.image = {}; }
        shared.wake.notify_one();
        // No GUI dependency or shared lock is held while waiting for capture teardown.
        if (worker.joinable()) worker.join();
        if (registered) { WTSUnRegisterSessionNotification(reinterpret_cast<HWND>(owner->winId())); registered = false; }
        if (!shared.clean_stop) result = 4;
        if (options.capture_test_seconds && preview->paintedFrames() == 0) result = 3;
        if (!options.screenshot_path.isEmpty() && !screenshot_saved) result = 3;
        { std::lock_guard guard(shared.mutex); shared.running = false; shared.status = QStringLiteral("Stopped"); shared.metrics.queueDepth = 0; }
        writeMetrics(); output.close();
    }
};
HostWindow::HostWindow(HostOptions options, QWidget* parent) : QMainWindow(parent) {
    impl_ = std::make_unique<Impl>(this, std::move(options));
}
HostWindow::~HostWindow() = default;
int HostWindow::exitCode() const { return impl_->result; }
void HostWindow::closeEvent(QCloseEvent* event) { impl_->shutdown(); event->accept(); }
bool HostWindow::nativeEvent(const QByteArray& type, void* message, qintptr* result) {
    const auto* msg = static_cast<MSG*>(message);
    if (impl_) {
        if (msg->message == WM_WTSSESSION_CHANGE) {
            if (msg->wParam == WTS_SESSION_LOCK) impl_->sessionLock(true);
            else if (msg->wParam == WTS_SESSION_UNLOCK) impl_->sessionLock(false);
        } else if (msg->message == WM_DISPLAYCHANGE) {
            impl_->test_cancelled = true; impl_->refreshMonitors();
        }
    }
    return QMainWindow::nativeEvent(type, message, result);
}
}
