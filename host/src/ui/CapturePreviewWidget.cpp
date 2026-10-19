#include "CapturePreviewWidget.h"
#include <QPainter>
#include <utility>
namespace windroid {
CapturePreviewWidget::CapturePreviewWidget(QWidget* parent) : QWidget(parent) { setMinimumSize(480, 270); }
void CapturePreviewWidget::setFrame(QImage image, std::uint64_t sequence) {
    image_ = std::move(image); sequence_ = sequence; update();
}
void CapturePreviewWidget::clearFrame() { image_ = {}; update(); }
void CapturePreviewWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(20, 23, 29));
    if (image_.isNull()) {
        painter.setPen(Qt::lightGray);
        painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("Capture is stopped. Select a monitor and press Start."));
        return;
    }
    const QSize size = image_.size().scaled(this->size(), Qt::KeepAspectRatio);
    const QRect target(QPoint((width() - size.width()) / 2, (height() - size.height()) / 2), size);
    painter.drawImage(target, image_);
    if (sequence_ != painted_sequence_) { painted_sequence_ = sequence_; ++painted_frames_; }
}
}
