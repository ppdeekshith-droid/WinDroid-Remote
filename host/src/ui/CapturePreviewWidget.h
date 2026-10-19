#pragma once
#include <QImage>
#include <QWidget>
#include <cstdint>
namespace windroid {
class CapturePreviewWidget final : public QWidget {
public:
    explicit CapturePreviewWidget(QWidget* parent = nullptr);
    void setFrame(QImage image, std::uint64_t sequence);
    void clearFrame();
    std::uint64_t paintedFrames() const { return painted_frames_; }
protected:
    void paintEvent(QPaintEvent*) override;
private:
    QImage image_;
    std::uint64_t sequence_{}, painted_sequence_{}, painted_frames_{};
};
}
