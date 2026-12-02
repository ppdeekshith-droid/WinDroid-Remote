#include "host_window.h"
#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>
#include <cstdio>
#include <exception>
int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("WinDroid Remote"));
    app.setApplicationVersion(QStringLiteral("0.3.0"));
    app.setWindowIcon(QIcon(QStringLiteral(":/host/resources/windroid.png")));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Capture starts only with Start or an explicit diagnostic test."));
    parser.addHelpOption(); parser.addVersionOption();
    parser.addOption({"capture-test-seconds", "Explicitly capture and close after N seconds.", "N"});
    parser.addOption({"monitor-index", "Zero-based monitor index.", "N", "0"});
    parser.addOption({"diagnostics", "Write periodic JSONL metrics.", "path"});
    parser.addOption({"screenshot", "Save Qt preview after a real frame has painted.", "path"});
    parser.addOption({"shutdown-test", "Close automatically without capture."});
    parser.addOption({"exercise-cycles", "Start/stop cycles during capture test.", "N", "1"});
    parser.addOption({"switch-monitor", "Switch monitors between diagnostic cycles."});
    parser.addOption({"signaling-url", "Signaling HTTPS URL.", "url"});
    parser.addOption({"device-id", "Host device identifier (6-digit ID).", "id"});
    parser.addOption({"pin", "Host connection PIN (6-digit PIN).", "pin"});
    parser.addOption({"signaling-secret", "Shared signaling secret.", "secret"});
    parser.process(app);
    windroid::HostOptions options;
    bool valid = true;
    auto number = [&](const char* name, int minimum, int maximum) {
        bool ok = false; const int value = parser.value(name).toInt(&ok);
        valid = valid && ok && value >= minimum && value <= maximum;
        return value;
    };
    options.monitor_index = number("monitor-index", 0, 1024);
    options.exercise_cycles = number("exercise-cycles", 1, 1000);
    if (parser.isSet("capture-test-seconds")) options.capture_test_seconds = number("capture-test-seconds", 1, 86400);
    options.shutdown_test = parser.isSet("shutdown-test");
    options.switch_monitor = parser.isSet("switch-monitor");
    options.signaling_url = parser.isSet("signaling-url") ? parser.value("signaling-url") : qEnvironmentVariable("WD_SIGNALING_URL");
    if (options.signaling_url.isEmpty()) options.signaling_url = QStringLiteral("https://127.0.0.1:8765");
    options.device_id = parser.isSet("device-id") ? parser.value("device-id") : qEnvironmentVariable("WD_DEVICE_ID");
    options.pin = parser.isSet("pin") ? parser.value("pin") : qEnvironmentVariable("WD_PIN");
    options.signaling_secret = parser.isSet("signaling-secret") ? parser.value("signaling-secret") : qEnvironmentVariable("WD_SIGNALING_SECRET");
    options.diagnostics_path = parser.value("diagnostics");
    options.screenshot_path = parser.value("screenshot");
    if (!valid || (options.shutdown_test && options.capture_test_seconds) ||
        (!options.capture_test_seconds && (parser.isSet("exercise-cycles") || options.switch_monitor || !options.screenshot_path.isEmpty()))) {
        std::fprintf(stderr, "Invalid diagnostic options: screenshot/cycles/switch require capture-test-seconds; shutdown-test excludes capture.\n");
        return 2;
    }
    try {
        windroid::HostWindow window(options); window.show();
        const int result = app.exec();
        return result ? result : window.exitCode();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Host failure: %s\n", error.what()); return 2;
    }
}
