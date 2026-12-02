#pragma once
#include <QMainWindow>
#include <QString>
#include <memory>
namespace windroid {
struct HostOptions {
    int capture_test_seconds{};
    int monitor_index{};
    int exercise_cycles{1};
    bool switch_monitor{};
    bool shutdown_test{};
    QString signaling_url;
    QString device_id;
    QString pin;
    QString signaling_secret;
    QString diagnostics_path;
    QString screenshot_path;
};
class HostWindow final : public QMainWindow {
public:
    explicit HostWindow(HostOptions options = {}, QWidget* parent = nullptr);
    ~HostWindow() override;
    int exitCode() const;
protected:
    bool nativeEvent(const QByteArray&, void*, qintptr*) override;
    void closeEvent(QCloseEvent*) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
