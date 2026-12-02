#include "host_window.h"
#include "stream/SignalingClient.h"
#include "ui/CapturePreviewWidget.h"
#include "update/UpdateChecker.h"
#include "capture/MonitorEnumerator.h"
#include "capture/WgcCapture.h"
#include "graphics/D3D11Device.h"
#include "input_protocol.h"
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QElapsedTimer>
#include <QFile>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>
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
    QLabel* id_label{};
    QLabel* pin_label{};
    QPushButton* regen_btn{};
    QPushButton* update_btn{};
    UpdateChecker* update_checker{};
    QLabel* control_status{};
    QPushButton* stop_control{};
    QPushButton* revoke_btn{};
    QTimer* timer{};
    QFile output;
    QElapsedTimer elapsed;
    std::vector<MonitorInfo> monitors;
    bool locked{}, registered{}, closing{}, requested{}, test_started{}, test_cancelled{}, screenshot_saved{};
    bool notified_granted_{false};
    int result{}, test_cycle{-1};
    qint64 last_log{};
    std::uint64_t previous_callbacks{}, previous_published{}, previous_fresh{}, previous_cpu{processTime()}, previous_stream_submitted{};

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
    Clock::time_point last_preview_time{};
    CpuFrame last_sent_cpu{};
    std::uint64_t shown_monitor_revision{};

    Impl(HostWindow* window, HostOptions settings) : owner(window), options(std::move(settings)) {
        if (options.device_id.isEmpty()) {
            options.device_id = QString::number(QRandomGenerator::global()->bounded(100000, 999999));
        }
        if (options.pin.isEmpty()) {
            options.pin = QString::number(QRandomGenerator::global()->bounded(100000, 999999));
        }
        if (options.signaling_url.isEmpty()) {
            options.signaling_url = QStringLiteral("https://127.0.0.1:8765");
        }

        auto* central = new QWidget(owner);
        auto* layout = new QVBoxLayout(central);

        // Connection Code Box (6-Digit User ID and PIN)
        auto* code_frame = new QWidget(central);
        code_frame->setStyleSheet(QStringLiteral(
            "QWidget#codeFrame { background-color: #1e293b; border-radius: 8px; border: 1px solid #334155; padding: 6px; }"
            "QLabel { color: #e2e8f0; font-size: 13px; }"
            "QLabel#codeVal { background-color: #0f172a; color: #38bdf8; font-family: 'Consolas', monospace; font-size: 20px; font-weight: bold; padding: 4px 12px; border-radius: 6px; border: 1px solid #0284c7; }"
            "QLabel#pinVal { background-color: #0f172a; color: #34d399; font-family: 'Consolas', monospace; font-size: 20px; font-weight: bold; padding: 4px 12px; border-radius: 6px; border: 1px solid #059669; }"
            "QPushButton#regenBtn { background-color: #3b82f6; color: white; font-weight: bold; border-radius: 6px; padding: 6px 12px; }"
            "QPushButton#regenBtn:hover { background-color: #2563eb; }"
        ));
        code_frame->setObjectName(QStringLiteral("codeFrame"));
        auto* code_layout = new QHBoxLayout(code_frame);

        auto* id_title = new QLabel(QStringLiteral("Your User ID:"), code_frame);
        id_title->setStyleSheet(QStringLiteral("font-weight: bold; color: #94a3b8; font-size: 13px;"));
        id_label = new QLabel(options.device_id, code_frame);
        id_label->setObjectName(QStringLiteral("codeVal"));

        auto* pin_title = new QLabel(QStringLiteral("Password / PIN:"), code_frame);
        pin_title->setStyleSheet(QStringLiteral("font-weight: bold; color: #94a3b8; font-size: 13px; margin-left: 15px;"));
        pin_label = new QLabel(options.pin, code_frame);
        pin_label->setObjectName(QStringLiteral("pinVal"));

        regen_btn = new QPushButton(QStringLiteral("🔄 Regenerate Codes"), code_frame);
        regen_btn->setObjectName(QStringLiteral("regenBtn"));

        const bool is_internet_mode = options.signaling_url.contains(QLatin1String("trycloudflare.com")) ||
            (!options.signaling_url.contains(QLatin1String("127.0.0.1")) && !options.signaling_url.contains(QLatin1String("localhost")));
        auto* mode_badge = new QLabel(is_internet_mode ? QStringLiteral("🌐 Internet Mode") : QStringLiteral("🏠 Local Network (LAN)"), code_frame);
        mode_badge->setStyleSheet(is_internet_mode ?
            QStringLiteral("background-color: #312e81; color: #c7d2fe; font-weight: bold; font-size: 11px; padding: 4px 8px; border-radius: 4px; border: 1px solid #6366f1;") :
            QStringLiteral("background-color: #064e3b; color: #a7f3d0; font-weight: bold; font-size: 11px; padding: 4px 8px; border-radius: 4px; border: 1px solid #10b981;"));

        std::printf("\n======================================================\n  WinDroid Remote Host Ready\n  PC User ID:  %s\n  PIN / Code:  %s\n  Mode:        %s\n======================================================\n\n",
            options.device_id.toUtf8().constData(),
            options.pin.toUtf8().constData(),
            is_internet_mode ? "Internet (Cloudflare)" : "Local LAN");
        std::fflush(stdout);

        {
            QFile codeFile(QStringLiteral("out/host_codes.txt"));
            if (codeFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
                QTextStream outStream(&codeFile);
                outStream << "USER_ID=" << options.device_id << "\nPIN=" << options.pin << "\n";
            }
        }

        code_layout->addWidget(id_title);
        code_layout->addWidget(id_label);
        code_layout->addWidget(pin_title);
        code_layout->addWidget(pin_label);
        code_layout->addSpacing(15);
        code_layout->addWidget(regen_btn);
        code_layout->addSpacing(10);
        code_layout->addWidget(mode_badge);
        code_layout->addStretch(1);
        update_btn = new QPushButton(QStringLiteral("🔄 Updates"), code_frame);
        update_btn->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: #1f2937; color: #38bdf8; font-weight: bold; padding: 6px 12px; border-radius: 5px; border: 1px solid #374151; }"
            "QPushButton:hover { background-color: #374151; }"));
        code_layout->addWidget(update_btn);

        layout->addWidget(code_frame);

        auto* controls = new QHBoxLayout;
        selector = new QComboBox(central); selector->setMinimumWidth(330);
        refresh = new QPushButton(QStringLiteral("Refresh"), central);
        start = new QPushButton(QStringLiteral("Start"), central);
        stop = new QPushButton(QStringLiteral("Stop"), central);
        start->setEnabled(false); stop->setEnabled(false);
        controls->addWidget(selector, 1); controls->addWidget(refresh); controls->addWidget(start); controls->addWidget(stop);
        layout->addLayout(controls);

        monitors = enumerateMonitors();
        for (const auto& monitor : monitors) {
            const auto name = QString::fromStdWString(monitor.deviceName);
            selector->addItem(QStringLiteral("%1  %2 x %3%4").arg(name).arg(monitor.bounds.right - monitor.bounds.left)
                .arg(monitor.bounds.bottom - monitor.bounds.top).arg(monitor.primary ? QStringLiteral("  (Primary)") : QString()), name);
        }
        if (!monitors.empty()) selector->setCurrentIndex(0);

        auto* control_bar = new QHBoxLayout;
        control_status = new QLabel(QStringLiteral("Remote Control: Inactive (Waiting for mobile)"), central);
        control_status->setStyleSheet(QStringLiteral("QLabel { background-color: #2b2b2b; color: #888888; font-weight: bold; padding: 4px 8px; border-radius: 4px; }"));
        stop_control = new QPushButton(QStringLiteral("Stop Remote Control"), central);
        stop_control->setEnabled(false);
        stop_control->setStyleSheet(QStringLiteral(
            "QPushButton:enabled { background-color: #c9302c; color: white; font-weight: bold; padding: 4px 10px; border-radius: 4px; }"
            "QPushButton:disabled { background-color: #333333; color: #666666; padding: 4px 10px; border-radius: 4px; }"));
        revoke_btn = new QPushButton(QStringLiteral("📱 Revoke Paired Devices"), central);
        revoke_btn->setStyleSheet(QStringLiteral(
            "QPushButton { background-color: #374151; color: #f3f4f6; font-weight: bold; padding: 4px 10px; border-radius: 4px; border: 1px solid #4b5563; }"
            "QPushButton:hover { background-color: #4b5563; }"));
        control_bar->addWidget(control_status, 1);
        control_bar->addWidget(stop_control);
        control_bar->addWidget(revoke_btn);
        layout->addLayout(control_bar);

        preview = new CapturePreviewWidget(central); layout->addWidget(preview, 1);
        diagnostics = new QLabel(QStringLiteral("No capture requested"), central);
        diagnostics->setWordWrap(true); diagnostics->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(diagnostics); owner->setCentralWidget(central);
        owner->setWindowTitle(QStringLiteral("WinDroid Remote - Host Screen Share")); owner->resize(1000, 720);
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
        if (!options.signaling_url.isEmpty()) {
            try {
                signaling = std::make_unique<SignalingClient>(
                    options.signaling_url.toStdString(),
                    options.device_id.toStdString(),
                    options.pin.toStdString(),
                    options.signaling_secret.toStdString());
                if (signaling->inputController()) {
                    signaling->inputController()->setControlCallback([this](const std::string& sid, protocol::ControlAction action) {
                        if (action == protocol::ControlAction::RequestControl) {
                            QMetaObject::invokeMethod(owner, [this, sid]() {
                                handleRemoteControlRequest(sid);
                            }, Qt::QueuedConnection);
                        } else if (action == protocol::ControlAction::ReleaseControl) {
                            QMetaObject::invokeMethod(owner, [this]() {
                                if (signaling && signaling->inputController()) {
                                    signaling->inputController()->sessionManager().revokeInput();
                                    notified_granted_ = false;
                                    owner->statusBar()->showMessage(QStringLiteral("Client released remote control"));
                                    updateControlStatus();
                                }
                            }, Qt::QueuedConnection);
                        }
                    });
                }
                signaling->start();
                owner->statusBar()->showMessage(
                    QStringLiteral("Ready for connection. Enter ID %1 and PIN %2 in mobile app.")
                        .arg(options.device_id, options.pin));
            } catch (const std::exception& error) {
                owner->statusBar()->showMessage(
                    QStringLiteral("Signaling is not available: ") + QString::fromUtf8(error.what()));
            }
        }
        QObject::connect(regen_btn, &QPushButton::clicked, owner, [this] {
            options.device_id = QString::number(QRandomGenerator::global()->bounded(100000, 999999));
            options.pin = QString::number(QRandomGenerator::global()->bounded(100000, 999999));
            if (id_label) id_label->setText(options.device_id);
            if (pin_label) pin_label->setText(options.pin);
            if (signaling) {
                signaling->updatePairing(options.device_id.toStdString(), options.pin.toStdString());
            }
            std::printf("[Codes Regenerated] New User ID: %s | PIN: %s\n",
                options.device_id.toUtf8().constData(), options.pin.toUtf8().constData());
            std::fflush(stdout);
            {
                QFile codeFile(QStringLiteral("out/host_codes.txt"));
                if (codeFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
                    QTextStream outStream(&codeFile);
                    outStream << "USER_ID=" << options.device_id << "\nPIN=" << options.pin << "\n";
                }
            }
            owner->statusBar()->showMessage(
                QStringLiteral("New Codes Registered — ID: %1  PIN: %2").arg(options.device_id, options.pin));
        });
        update_checker = new UpdateChecker(owner);
        QObject::connect(update_checker, &UpdateChecker::updateAvailable, owner,
            [this](const QString& newVersion, const QString& notes, const QString& downloadUrl) {
                QMessageBox box(owner);
                box.setWindowTitle(QStringLiteral("WinDroid Remote Update Available"));
                box.setIcon(QMessageBox::Information);
                box.setText(QStringLiteral("A new version (v%1) is available! (Current: v%2)")
                    .arg(newVersion, QCoreApplication::applicationVersion()));
                if (!notes.isEmpty()) box.setInformativeText(notes);
                auto* downloadBtn = box.addButton(QStringLiteral("Download Update"), QMessageBox::AcceptRole);
                box.addButton(QStringLiteral("Later"), QMessageBox::RejectRole);
                box.exec();
                if (box.clickedButton() == downloadBtn && !downloadUrl.isEmpty()) {
                    QDesktopServices::openUrl(QUrl(downloadUrl));
                }
            });
        QObject::connect(update_checker, &UpdateChecker::upToDate, owner,
            [this](const QString& currentVersion, bool silent) {
                if (!silent) {
                    QMessageBox::information(owner, QStringLiteral("Up to Date"),
                        QStringLiteral("WinDroid Remote v%1 is up to date.").arg(currentVersion));
                }
            });
        QObject::connect(update_checker, &UpdateChecker::checkFailed, owner,
            [this](const QString& errorMessage, bool silent) {
                if (!silent) {
                    QMessageBox::warning(owner, QStringLiteral("Update Check Failed"), errorMessage);
                }
            });
        auto configuredUpdateSource = []() -> QString {
            const QString envUrl = qEnvironmentVariable("WD_UPDATE_URL").trimmed();
            if (!envUrl.isEmpty()) return envUrl;
            QSettings settings(QStringLiteral("WinDroidRemote"), QStringLiteral("Host"));
            return settings.value(QStringLiteral("update_source")).toString().trimmed();
        };
        QObject::connect(update_btn, &QPushButton::clicked, owner, [this, configuredUpdateSource] {
            bool ok = false;
            const QString currentSource = configuredUpdateSource();
            const QString entered = QInputDialog::getText(
                owner,
                QStringLiteral("Check for Updates"),
                QStringLiteral("Enter your GitHub repo (owner/repo or URL) or version.json URL:"),
                QLineEdit::Normal,
                currentSource,
                &ok
            ).trimmed();
            if (!ok || entered.isEmpty()) return;
            QSettings settings(QStringLiteral("WinDroidRemote"), QStringLiteral("Host"));
            settings.setValue(QStringLiteral("update_source"), entered);
            owner->statusBar()->showMessage(QStringLiteral("Checking for updates..."));
            update_checker->checkForUpdates(entered, QCoreApplication::applicationVersion(), false);
        });
        if (!options.shutdown_test && !options.capture_test_seconds) {
            const QString initialSource = configuredUpdateSource();
            if (!initialSource.isEmpty()) {
                QTimer::singleShot(1500, owner, [this, initialSource] {
                    update_checker->checkForUpdates(initialSource, QCoreApplication::applicationVersion(), true);
                });
            }
        }
        QObject::connect(start, &QPushButton::clicked, owner, [this] { command(true); });
        QObject::connect(stop, &QPushButton::clicked, owner, [this] { test_cancelled = true; command(false); });
        QObject::connect(refresh, &QPushButton::clicked, owner, [this] { refreshMonitors(); });
        QObject::connect(selector, &QComboBox::currentIndexChanged, owner, [this](int) { if (requested) command(true); });
        QObject::connect(stop_control, &QPushButton::clicked, owner, [this] {
            if (signaling && signaling->inputController()) {
                const auto sid = signaling->inputController()->sessionManager().activeSessionId();
                signaling->inputController()->sessionManager().revokeInput();
                if (!sid.empty()) {
                    protocol::InputMessage rev;
                    rev.type = protocol::InputEventType::Control;
                    rev.session_id = sid;
                    rev.control.action = protocol::ControlAction::ControlRevoked;
                    signaling->sendReliableInputMessage(protocol::serialize_input_message(rev));
                }
                notified_granted_ = false;
                owner->statusBar()->showMessage(QStringLiteral("Remote control stopped by host user. View-only stream remains active."));
                updateControlStatus();
            }
        });
        QObject::connect(revoke_btn, &QPushButton::clicked, owner, [this] {
            QString dev_id;
            if (signaling && signaling->inputController()) {
                dev_id = QString::fromStdString(signaling->inputController()->sessionManager().deviceId());
            }
            if (dev_id.isEmpty()) {
                QMessageBox::information(owner, QStringLiteral("Revoke Paired Devices"),
                    QStringLiteral("No remote mobile device currently active.\n\nTo invalidate previous temporary pairing PINs immediately, click '🔄 Regenerate Codes'."));
                return;
            }
            auto ret = QMessageBox::warning(owner, QStringLiteral("Revoke Device Access"),
                QStringLiteral("Do you want to immediately disconnect and revoke authorization for device '%1'?").arg(dev_id),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (ret == QMessageBox::Yes) {
                if (signaling) {
                    signaling->revokeDevice(dev_id.toStdString());
                    if (signaling->inputController()) {
                        signaling->inputController()->sessionManager().revokeInput();
                    }
                }
                owner->statusBar()->showMessage(QStringLiteral("Device '%1' revoked and disconnected.").arg(dev_id));
                updateControlStatus();
            }
        });
        elapsed.start();
        worker = std::thread([this] { workerLoop(); });
        timer = new QTimer(owner); timer->setInterval(33);
        QObject::connect(timer, &QTimer::timeout, owner, [this] { tick(); }); timer->start();
        if (options.shutdown_test) QTimer::singleShot(500, owner, [this] { owner->close(); });
        if (options.capture_test_seconds) QTimer::singleShot(options.capture_test_seconds * 1000, owner, [this] { owner->close(); });
    }
    ~Impl() { shutdown(); }

    void updateControlStatus() {
        if (!control_status || !stop_control) return;
        if (!signaling || !signaling->sessionActive()) {
            control_status->setText(QStringLiteral("Remote Control: Inactive (No session)"));
            control_status->setStyleSheet(QStringLiteral("QLabel { background-color: #2b2b2b; color: #888888; font-weight: bold; padding: 4px 8px; border-radius: 4px; }"));
            stop_control->setEnabled(false);
            return;
        }
        auto ic = signaling->inputController();
        if (ic && ic->sessionManager().isAuthorized()) {
            const auto dev = QString::fromStdString(ic->sessionManager().deviceId());
            control_status->setText(QStringLiteral("Remote Control: ACTIVE (%1)").arg(dev.isEmpty() ? QStringLiteral("Connected device") : dev));
            control_status->setStyleSheet(QStringLiteral("QLabel { background-color: #1e4620; color: #4ade80; font-weight: bold; padding: 4px 8px; border-radius: 4px; border: 1px solid #22c55e; }"));
            stop_control->setEnabled(!closing);
        } else {
            control_status->setText(QStringLiteral("Remote Control: Disabled (View Only)"));
            control_status->setStyleSheet(QStringLiteral("QLabel { background-color: #3f3216; color: #fbbf24; font-weight: bold; padding: 4px 8px; border-radius: 4px; }"));
            stop_control->setEnabled(false);
        }
    }

    void handleRemoteControlRequest(const std::string& sid) {
        if (!signaling || !signaling->inputController()) return;
        auto dev_id = QString::fromStdString(signaling->inputController()->sessionManager().deviceId());
        if (dev_id.isEmpty()) dev_id = QStringLiteral("Remote device");

        const bool auto_approve = qEnvironmentVariableIntValue("WD_AUTO_APPROVE") == 1;
        bool allow = false;
        if (auto_approve) {
            allow = true;
        } else {
            QMessageBox box(owner);
            box.setWindowTitle(QStringLiteral("Remote Control Request"));
            box.setText(QStringLiteral("Device “%1” requests mouse and keyboard control.").arg(dev_id));
            box.setInformativeText(QStringLiteral("Allow remote control input?"));
            auto* btnAllow = box.addButton(QStringLiteral("Allow Remote Control"), QMessageBox::AcceptRole);
            auto* btnDeny = box.addButton(QStringLiteral("Keep View Only"), QMessageBox::RejectRole);
            box.setDefaultButton(btnDeny);
            box.exec();
            allow = (box.clickedButton() == btnAllow);
        }

        if (allow) {
            signaling->inputController()->sessionManager().authorizeInput(sid);
            protocol::InputMessage grant;
            grant.type = protocol::InputEventType::Control;
            grant.session_id = sid;
            grant.control.action = protocol::ControlAction::ControlGranted;
            signaling->sendReliableInputMessage(protocol::serialize_input_message(grant));
            owner->statusBar()->showMessage(QStringLiteral("Remote control granted to %1").arg(dev_id));
        } else {
            protocol::InputMessage rev;
            rev.type = protocol::InputEventType::Control;
            rev.session_id = sid;
            rev.control.action = protocol::ControlAction::ControlRevoked;
            signaling->sendReliableInputMessage(protocol::serialize_input_message(rev));
            owner->statusBar()->showMessage(QStringLiteral("Remote control request denied"));
        }
        updateControlStatus();
    }

    void command(bool run) {
        int index = selector ? selector->currentIndex() : -1;
        if (index < 0 && !monitors.empty()) index = 0;
        HMONITOR hMon = (index >= 0 && index < int(monitors.size())) ? monitors[index].handle : MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY);
        run = run && !locked && !closing && hMon != nullptr;
        requested = run;
        { std::lock_guard guard(shared.mutex);
          shared.run = run; shared.monitor = run ? hMon : nullptr;
          ++shared.revision; shared.image = {}; }
        shared.wake.notify_one();
        if (!run) preview->clearFrame();
        updateControls();
    }
    void updateControls() {
        start->setEnabled(!locked && !closing && !requested);
        stop->setEnabled(requested && !closing);
        selector->setEnabled(!locked && !closing); refresh->setEnabled(!closing);
        updateControlStatus();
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
                    if (!target) target = MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY);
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
                const double target_fps = []() {
                    int v = qEnvironmentVariableIntValue("WD_STREAM_FPS");
                    return v > 0 ? static_cast<double>(v) : 60.0;
                }();
                const std::uint32_t stream_max_w = []() {
                    int v = qEnvironmentVariableIntValue("WD_STREAM_WIDTH");
                    return v > 0 ? static_cast<std::uint32_t>(v) : 1280u;
                }();
                const std::uint32_t stream_max_h = []() {
                    int v = qEnvironmentVariableIntValue("WD_STREAM_HEIGHT");
                    return v > 0 ? static_cast<std::uint32_t>(v) : 720u;
                }();
                const auto stream_interval = std::chrono::duration_cast<Clock::duration>(
                    std::chrono::duration<double>(1.0 / target_fps));

                auto frame = capture.pop();
                // Consume the bounded backend queue to its newest frame before readback.
                if (auto newer = capture.pop()) frame = std::move(newer);
                if (!frame) {
                    if (signaling && signaling->streaming() && !last_sent_cpu.bgra.empty() && last_stream_frame != Clock::time_point{}) {
                        const auto now = Clock::now();
                        if (now - last_stream_frame >= stream_interval) {
                            signaling->publish(last_sent_cpu, stream_max_w, stream_max_h);
                            last_stream_frame = now;
                        }
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    continue;
                }
                const auto begin = Clock::now();
                try {
                    auto cpu = frame->device->readback(frame);
                    if (signaling && signaling->streaming()) {
                        const auto now = Clock::now();
                        if (last_stream_frame == Clock::time_point{} || now - last_stream_frame >= stream_interval) {
                            signaling->publish(cpu, stream_max_w, stream_max_h);
                            last_stream_frame = now;
                            last_sent_cpu = cpu;
                        }
                    } else {
                        last_stream_frame = {};
                        last_sent_cpu = {};
                    }
                    const auto now = Clock::now();
                    if (now - last_preview_time >= std::chrono::milliseconds(33)) {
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
                        last_preview_time = now;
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

                const auto req_type = request.value(QStringLiteral("type")).toString();
                if (req_type == QStringLiteral("session.approved")) {
                    if (signaling->inputController()) {
                        signaling->inputController()->sessionManager().authorizePendingSession(session_id.toStdString());
                        signaling->inputController()->sessionManager().authorizeInput(session_id.toStdString());
                    }
                    if (!requested) {
                        remote_capture_pending = true;
                        remote_capture_deadline = Clock::now() + std::chrono::seconds(30);
                    }
                    command(true);
                    owner->statusBar()->showMessage(QStringLiteral("Mobile connected with correct PIN! Screen share and control active."));
                    updateControlStatus();
                    continue;
                }

                const bool auto_approve = true; // PIN matching pre-authenticates the viewer
                bool allow_view = false;
                bool allow_control = false;

                if (auto_approve) {
                    allow_view = true;
                    allow_control = true;
                } else {
                    QMessageBox box(owner);
                    box.setWindowTitle(QStringLiteral("Incoming Session Request"));
                    box.setText(QStringLiteral("Device “%1” is requesting connection.").arg(device_id));
                    box.setInformativeText(QStringLiteral("Select permissions to grant:"));
                    auto* btnViewOnly = box.addButton(QStringLiteral("Allow Screen Viewing Only"), QMessageBox::ActionRole);
                    auto* btnViewAndControl = box.addButton(QStringLiteral("Allow Viewing & Remote Control"), QMessageBox::ActionRole);
                    auto* btnDeny = box.addButton(QStringLiteral("Deny"), QMessageBox::RejectRole);
                    box.setDefaultButton(btnViewOnly);
                    box.exec();

                    if (box.clickedButton() == btnDeny) {
                        allow_view = false;
                    } else {
                        allow_view = true;
                        allow_control = (box.clickedButton() == btnViewAndControl);
                    }
                }

                if (!allow_view) {
                    signaling->approveSession(session_id, false);
                    owner->statusBar()->showMessage(QStringLiteral("Session rejected for %1").arg(device_id));
                } else {
                    if (signaling->approveSession(session_id, true)) {
                        if (allow_control && signaling->inputController()) {
                            signaling->inputController()->sessionManager().authorizePendingSession(session_id.toStdString());
                            signaling->inputController()->sessionManager().authorizeInput(session_id.toStdString());
                        }
                        if (!requested) {
                            remote_capture_pending = true;
                            remote_capture_deadline = Clock::now() + std::chrono::seconds(30);
                        }
                        command(true);
                        owner->statusBar()->showMessage(allow_control ?
                            QStringLiteral("Session approved with Remote Control for %1").arg(device_id) :
                            QStringLiteral("Session approved (View Only) for %1").arg(device_id));
                    } else {
                        owner->statusBar()->showMessage(QStringLiteral("Could not send session decision"));
                    }
                }
            }
            if (signaling->sessionActive() && remote_capture_pending) {
                remote_started_capture = true;
                remote_capture_pending = false;
            }
            if (signaling->sessionActive()) {
                if (signaling->inputController() && signaling->inputController()->sessionManager().isAuthorized() && !notified_granted_) {
                    notified_granted_ = true;
                    protocol::InputMessage grant;
                    grant.type = protocol::InputEventType::Control;
                    grant.session_id = signaling->inputController()->sessionManager().activeSessionId();
                    grant.control.action = protocol::ControlAction::ControlGranted;
                    signaling->sendReliableInputMessage(protocol::serialize_input_message(grant));
                }
            } else {
                notified_granted_ = false;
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
            updateControlStatus();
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
            if (signaling && signaling->inputController()) {
                signaling->inputController()->coordinateMapper().setMonitors(monitors);
            }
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
            const bool is_streaming = signaling && signaling->streaming();
            record.insert(QStringLiteral("streaming"), is_streaming);
            record.insert(QStringLiteral("stream_captured_frames"), qint64(stream_stats.captured));
            record.insert(QStringLiteral("stream_submitted_frames"), qint64(stream_stats.submitted));
            record.insert(QStringLiteral("stream_width"), int(stream_stats.width));
            record.insert(QStringLiteral("stream_height"), int(stream_stats.height));
            record.insert(QStringLiteral("stream_conversion_ms"), stream_stats.conversion_ms);
            if (is_streaming) {
                const double sent_fps = stream_stats.submitted >= previous_stream_submitted
                    ? (stream_stats.submitted - previous_stream_submitted) / seconds : 0.0;
                previous_stream_submitted = stream_stats.submitted;
                char perf_buf[512];
                snprintf(perf_buf, sizeof(perf_buf),
                    "[Windows Host Metrics] capture_fps=%.1f sent_fps=%.1f captured=%llu submitted=%llu queue_depth=%u res=%ux%u errors=%llu\n",
                    captured_fps, sent_fps, static_cast<unsigned long long>(stream_stats.captured),
                    static_cast<unsigned long long>(stream_stats.submitted),
                    shared.queue_high_water, stream_stats.width, stream_stats.height,
                    static_cast<unsigned long long>(shared.device_errors));
                FILE* f = fopen("webrtc_debug.log", "a");
                if (f) { fputs(perf_buf, f); fclose(f); }
                OutputDebugStringA(perf_buf);
            }
            if (signaling && signaling->inputController()) {
                auto in_stats = signaling->inputController()->statistics();
                const bool auth = signaling->inputController()->sessionManager().isAuthorized();
                record.insert(QStringLiteral("input_authorized"), auth);
                record.insert(QStringLiteral("input_events_received"), qint64(in_stats.events_received));
                record.insert(QStringLiteral("input_events_injected"), qint64(in_stats.events_injected));
                record.insert(QStringLiteral("input_events_rejected"), qint64(in_stats.events_rejected));
                record.insert(QStringLiteral("input_mouse_moves"), qint64(in_stats.mouse_moves));
                record.insert(QStringLiteral("input_mouse_clicks"), qint64(in_stats.mouse_clicks));
                record.insert(QStringLiteral("input_key_events"), qint64(in_stats.key_events));
                record.insert(QStringLiteral("input_text_events"), qint64(in_stats.text_events));
                diagnostics->setText(QStringLiteral("%1 | callbacks/s %2 | captured fps %3 | readback %4 ms | CPU %5%\n%6 | %7 x %8 | dropped %9 | preview replaced %10 | device errors %11\nInput: %12 | Injected %13 | Rejected %14")
                    .arg(status).arg(callbacks, 0, 'f', 1).arg(captured_fps, 0, 'f', 1).arg(shared.processing_ms, 0, 'f', 2)
                    .arg(cpu_percent, 0, 'f', 1).arg(adapter).arg(shared.metrics.width).arg(shared.metrics.height)
                    .arg(shared.dropped).arg(shared.replaced).arg(shared.device_errors)
                    .arg(auth ? QStringLiteral("AUTHORIZED") : QStringLiteral("VIEW-ONLY"))
                    .arg(in_stats.events_injected).arg(in_stats.events_rejected));
            } else {
                diagnostics->setText(QStringLiteral("%1 | callbacks/s %2 | captured fps %3 | readback %4 ms | CPU %5%\n%6 | %7 x %8 | dropped %9 | preview replaced %10 | device errors %11")
                    .arg(status).arg(callbacks, 0, 'f', 1).arg(captured_fps, 0, 'f', 1).arg(shared.processing_ms, 0, 'f', 2)
                    .arg(cpu_percent, 0, 'f', 1).arg(adapter).arg(shared.metrics.width).arg(shared.metrics.height)
                    .arg(shared.dropped).arg(shared.replaced).arg(shared.device_errors));
            }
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
        // 1. Terminate capture worker first so no more frames are produced or published into WebRTC
        {
            std::lock_guard guard(shared.mutex);
            shared.quit = true;
            shared.run = false;
            ++shared.revision;
            shared.image = {};
        }
        shared.wake.notify_all();
        if (worker.joinable()) worker.join();

        // 2. Stop WebRTC signaling and network sockets safely
        if (signaling) signaling->stop();

        // 3. Unregister session notification
        if (registered) {
            WTSUnRegisterSessionNotification(reinterpret_cast<HWND>(owner->winId()));
            registered = false;
        }
        if (!shared.clean_stop) result = 4;
        if (options.capture_test_seconds && preview->paintedFrames() == 0) result = 3;
        if (!options.screenshot_path.isEmpty() && !screenshot_saved) result = 3;
        {
            std::lock_guard guard(shared.mutex);
            shared.running = false;
            shared.status = QStringLiteral("Stopped");
            shared.metrics.queueDepth = 0;
        }
        writeMetrics();
        output.close();
    }
};
HostWindow::HostWindow(HostOptions options, QWidget* parent) : QMainWindow(parent) {
    impl_ = std::make_unique<Impl>(this, std::move(options));
}
HostWindow::~HostWindow() = default;
int HostWindow::exitCode() const { return impl_->result; }
void HostWindow::closeEvent(QCloseEvent* event) {
    hide();
    impl_->shutdown();
    event->accept();
}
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
