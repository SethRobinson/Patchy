#include "ui/font_match_line_picker.hpp"

#include "ui/dialog_utils.hpp"
#include "ui/theme_palette.hpp"
#include "ui/ui_text_size.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QGuiApplication>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace patchy::ui {

QRect font_match_line_box(const QSize& image_size, const QPoint& from, const QPoint& to) {
  if (image_size.isEmpty()) {
    return {};
  }
  const auto inside = [](int value, int limit) { return std::clamp(value, 0, limit); };
  const int left = inside(std::min(from.x(), to.x()), image_size.width());
  const int right = inside(std::max(from.x(), to.x()), image_size.width());
  const int top = inside(std::min(from.y(), to.y()), image_size.height());
  const int bottom = inside(std::max(from.y(), to.y()), image_size.height());
  if (right - left < kFontMatchLineMinimum || bottom - top < kFontMatchLineMinimum) {
    return {};
  }
  return QRect(left, top, right - left, bottom - top);
}

namespace {

// The image fitted into the widget, and the box the user drags on it.
class LineCanvas final : public QWidget {
public:
  LineCanvas(const QImage& image, const QRect& box, QWidget* parent)
      : QWidget(parent), image_(image.convertToFormat(QImage::Format_ARGB32)), box_(box) {
    setMouseTracking(false);
    setCursor(Qt::CrossCursor);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(ui_text_length(320), ui_text_length(160));
  }

  std::function<void()> on_change;

  [[nodiscard]] QRect box() const { return box_; }

  QSize sizeHint() const override {
    // Small selections are enlarged (a line a few pixels high is hard to box); large ones fit
    // most of the screen.
    QSizeF room(ui_text_length(900), ui_text_length(560));
    if (const auto* screen = QGuiApplication::primaryScreen(); screen != nullptr) {
      const QSizeF available = QSizeF(screen->availableSize()) * 0.75;
      room = room.boundedTo(available);
    }
    if (image_.isNull()) {
      return room.toSize();
    }
    const double scale = std::min({room.width() / image_.width(), room.height() / image_.height(), 4.0});
    return QSize(std::max(minimumWidth(), static_cast<int>(std::lround(image_.width() * scale))),
                 std::max(minimumHeight(), static_cast<int>(std::lround(image_.height() * scale))));
  }

protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    QPainter painter(this);
    painter.fillRect(rect(), theme().window_bg);
    const auto view = image_rect();
    if (view.isEmpty()) {
      return;
    }
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(view, image_, QRectF(image_.rect()));
    const QRect shown = dragging_ ? font_match_line_box(image_.size(), drag_from_, drag_to_) : box_;
    if (shown.isEmpty()) {
      return;
    }
    const QRectF marked = to_widget(shown);
    QPainterPath outside;
    outside.addRect(view);
    QPainterPath inside;
    inside.addRect(marked);
    painter.fillPath(outside.subtracted(inside), QColor(15, 15, 15, 120));  // color-literal-ok: dims the picture outside the box
    // A black and white pair reads over any picture, like the other selection chrome.
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(255, 255, 255), 1.0));  // color-literal-ok: selection outline over the picture
    painter.drawRect(marked.adjusted(0.5, 0.5, -0.5, -0.5));
    painter.setPen(QPen(QColor(0, 0, 0), 1.0, Qt::DashLine));  // color-literal-ok: selection outline over the picture
    painter.drawRect(marked.adjusted(0.5, 0.5, -0.5, -0.5));
  }

  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() != Qt::LeftButton || image_.isNull()) {
      QWidget::mousePressEvent(event);
      return;
    }
    dragging_ = true;
    drag_from_ = drag_to_ = to_image(event->position());
    update();
  }

  // The move only moves the box that is drawn over the picture, so it needs no coalescing.
  void mouseMoveEvent(QMouseEvent* event) override {
    if (!dragging_) {
      QWidget::mouseMoveEvent(event);
      return;
    }
    drag_to_ = to_image(event->position());
    update();
  }

  void mouseReleaseEvent(QMouseEvent* event) override {
    if (!dragging_ || event->button() != Qt::LeftButton) {
      QWidget::mouseReleaseEvent(event);
      return;
    }
    dragging_ = false;
    drag_to_ = to_image(event->position());
    // A click without a drag leaves the box as it was.
    if (const QRect dragged = font_match_line_box(image_.size(), drag_from_, drag_to_); !dragged.isEmpty()) {
      box_ = dragged;
      if (on_change) {
        on_change();
      }
    }
    update();
  }

private:
  [[nodiscard]] QRectF image_rect() const {
    if (image_.isNull() || width() <= 0 || height() <= 0) {
      return {};
    }
    const double scale = std::min(static_cast<double>(width()) / image_.width(),
                                  static_cast<double>(height()) / image_.height());
    const QSizeF size(image_.width() * scale, image_.height() * scale);
    return QRectF(QPointF((width() - size.width()) / 2.0, (height() - size.height()) / 2.0), size);
  }

  [[nodiscard]] QPoint to_image(const QPointF& position) const {
    const auto view = image_rect();
    if (view.isEmpty()) {
      return {};
    }
    const double scale = view.width() / image_.width();
    return QPoint(static_cast<int>(std::lround((position.x() - view.left()) / scale)),
                  static_cast<int>(std::lround((position.y() - view.top()) / scale)));
  }

  [[nodiscard]] QRectF to_widget(const QRect& box) const {
    const auto view = image_rect();
    const double scale = view.width() / image_.width();
    return QRectF(view.left() + box.left() * scale, view.top() + box.top() * scale, box.width() * scale,
                  box.height() * scale);
  }

  QImage image_;
  QRect box_;
  bool dragging_ = false;
  QPoint drag_from_;
  QPoint drag_to_;
};

}  // namespace

std::optional<QRect> request_font_match_line(QWidget* parent, const QImage& image, const QRect& current) {
  if (image.isNull()) {
    return std::nullopt;
  }
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("findMatchingFontLineDialog"));
  dialog.setWindowTitle(QObject::tr("Pick One Line"));
  auto* layout = new QVBoxLayout(&dialog);
  auto* intro = new QLabel(
      QObject::tr("Drag a box around one line of text. Only that line is compared with the fonts."), &dialog);
  intro->setObjectName(QStringLiteral("findMatchingFontLineIntroLabel"));
  intro->setWordWrap(true);
  layout->addWidget(intro);
  auto* canvas = new LineCanvas(image, current.intersected(image.rect()), &dialog);
  canvas->setObjectName(QStringLiteral("findMatchingFontLineCanvas"));
  layout->addWidget(canvas, 1);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
  auto* use = buttons->addButton(QObject::tr("Use This Line"), QDialogButtonBox::AcceptRole);
  use->setObjectName(QStringLiteral("findMatchingFontLineUseButton"));
  use->setDefault(true);
  use->setEnabled(!canvas->box().isEmpty());
  layout->addWidget(buttons);
  canvas->on_change = [canvas, use] { use->setEnabled(!canvas->box().isEmpty()); };
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&dialog, canvas] {
    if (!canvas->box().isEmpty()) {
      dialog.accept();
    }
  });
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  remember_dialog_position(dialog);
  if (exec_dialog(dialog) != QDialog::Accepted || canvas->box().isEmpty()) {
    return std::nullopt;
  }
  return canvas->box();
}

}  // namespace patchy::ui
