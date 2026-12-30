#include "ui/dialog_utils.hpp"
#include "ui/theme_script_host.hpp"

#include "ui/app_settings.hpp"
#include "ui/main_window.hpp"

#include "ui/action_icons.hpp"
#include "ui/icon_theme.hpp"
#include "ui/localization.hpp"
#include "ui/measurement_units.hpp"
#include "ui/opacity_spin_box.hpp"
#include "ui/spin_box_edit_field_fix.hpp"
#include "ui/theme_qss.hpp"
#include "ui/ui_text_size.hpp"
#include "ui/window_effects.hpp"

#ifdef Q_OS_WASM
#include "ui/dialog_utils_wasm.hpp"
#endif

#include <QAbstractButton>
#include <QAbstractItemDelegate>
#include <QAbstractItemView>
#include <QAbstractScrollArea>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QApplicationStateChangeEvent>
#include <QComboBox>
#include <QFontMetrics>
#include <QCursor>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QImage>
#include <QHash>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QLocale>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QResizeEvent>
#include <QToolTip>
#include <QTimer>
#include <QPolygonF>
#include <QProgressDialog>
#include <QPushButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalBlocker>
#include <QSize>
#include <QSlider>
#include <QSplitterHandle>
#include <QSpinBox>
#include <QString>
#include <QStringList>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QStyleOptionFrame>
#include <QStyleOptionMenuItem>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QStylePainter>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QVariant>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <exception>
#include <initializer_list>
#include <limits>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

constexpr auto kDialogPositionMemoryInstalledProperty = "patchy.dialogPositionMemoryInstalled";
constexpr auto kDialogPositionMemoryIdProperty = "patchy.dialogPositionMemoryId";
constexpr auto kDialogAlwaysCenteredProperty = "patchy.dialogAlwaysCentered";

constexpr int kChevronAreaWidth = 14;

// The unit a field is measured and labelled with. An Opacity field drops its percent sign while
// it holds an exact alpha (OpacitySpinBox), but stays a percentage field in size and quick values.
template <typename SpinBox>
QString field_suffix(const SpinBox* spin) {
  return qobject_cast<const OpacitySpinBox*>(spin) != nullptr ? percent_suffix() : spin->suffix();
}

// What the popup slider and its quick values set. A percentage replaces an exact alpha even when
// it is the one the alpha rounds to, which a plain setValue() would take for no change.
void set_field_value(QSpinBox* spin, int value) {
  if (auto* opacity = qobject_cast<OpacitySpinBox*>(spin); opacity != nullptr) {
    opacity->set_opacity(OpacityValue::from_percent(value));
  } else {
    spin->setValue(value);
  }
}

constexpr char kNumericPopupInstalledProperty[] = "patchy.numericPopupInstalled";

QIcon dialog_close_icon() {
  // Ink follows the scheme: this X sits on the dialog's own title bar, which
  // Light turns pale, and a baked near-white cross would vanish there.
  return themed_glyph_icon(QStringLiteral("dialog-close"), 32.0, &ThemePalette::text_bright,
                           [](QPainter& painter, const QColor& ink) {
                             painter.setPen(QPen(ink, 2.0, Qt::SolidLine, Qt::SquareCap,
                                                 Qt::MiterJoin));
                             painter.drawLine(QPointF(10.0, 10.0), QPointF(22.0, 22.0));
                             painter.drawLine(QPointF(22.0, 10.0), QPointF(10.0, 22.0));
                           });
}

QIcon compact_symbol_icon(const QString& symbol) {
  const bool plus = symbol == QStringLiteral("+");
  return themed_glyph_icon(plus ? QStringLiteral("compact-plus") : QStringLiteral("compact-minus"),
                           32.0, &ThemePalette::text_bright,
                           [plus](QPainter& painter, const QColor& ink) {
                             painter.setPen(QPen(ink, 4.0, Qt::SolidLine, Qt::SquareCap,
                                                 Qt::MiterJoin));
                             painter.drawLine(QPointF(8.0, 16.0), QPointF(24.0, 16.0));
                             if (plus) {
                               painter.drawLine(QPointF(16.0, 8.0), QPointF(16.0, 24.0));
                             }
                           });
}

class NumericPopupChevron final : public QWidget {
public:
  NumericPopupChevron(QAction* action, QWidget* parent)
      : QWidget(parent), action_(action) {
    setCursor(Qt::PointingHandCursor);
    setToolTip(action_->text());
  }

protected:
  void paintEvent(QPaintEvent* event) override {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto group = isEnabled() ? QPalette::Active : QPalette::Disabled;
    auto pen = QPen(palette().color(group, QPalette::Text));
    pen.setWidthF(1.4);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    const auto center_x = static_cast<qreal>(width()) / 2.0 - 0.5;
    const auto center_y = static_cast<qreal>(height()) / 2.0;
    painter.drawPolyline(QPolygonF{QPointF(center_x - 3.0, center_y - 1.5),
                                  QPointF(center_x, center_y + 1.5),
                                  QPointF(center_x + 3.0, center_y - 1.5)});
  }

  void changeEvent(QEvent* event) override {
    if (event->type() == QEvent::EnabledChange) {
      setCursor(isEnabled() ? Qt::PointingHandCursor : Qt::ArrowCursor);
    }
    QWidget::changeEvent(event);
  }

  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton) {
      action_->trigger();
      event->accept();
      return;
    }
    QWidget::mousePressEvent(event);
  }

private:
  QAction* action_;
};

template <typename SpinBox>
class NumericPopupController final : public QObject {
public:
  explicit NumericPopupController(SpinBox* spin)
      : QObject(spin), spin_(spin) {
    popup_clock_.start();
    base_name_ = spin_->objectName();
    if (base_name_.endsWith(QStringLiteral("Spin"))) {
      base_name_.chop(4);
    } else {
      base_name_ += QStringLiteral("Value");
    }

    action_ = new QAction(QObject::tr("Open value slider"), spin_);
    action_->setObjectName(base_name_ + QStringLiteral("PopupAction"));
    spin_->addAction(action_);
    QObject::connect(action_, &QAction::triggered, this,
                     [this] { show_popup(); });

    editor_ = spin_->template findChild<QLineEdit*>();
    Q_ASSERT(editor_ != nullptr);
    const auto margins = editor_->textMargins();
    editor_->setTextMargins(margins.left(), margins.top(),
                            margins.right() + kChevronAreaWidth,
                            margins.bottom());
    chevron_ = new NumericPopupChevron(action_, editor_);
    chevron_->setObjectName(base_name_ + QStringLiteral("PopupButton"));
    spin_->installEventFilter(this);
    editor_->installEventFilter(this);
    update_chevron_geometry();
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == popup_ && event->type() == QEvent::MouseButtonPress) {
      const auto* mouse_event = static_cast<QMouseEvent*>(event);
      if (!popup_->rect().contains(mouse_event->position().toPoint())) {
        replay_press_outside_popup(*mouse_event);
      }
      return false;
    }
    if (watched == spin_) {
      if (event->type() == QEvent::EnabledChange && !spin_->isEnabled() && popup_ != nullptr) {
        popup_->close();
      } else if (event->type() == QEvent::MouseButtonPress) {
        const auto* mouse_event = static_cast<QMouseEvent*>(event);
        if (mouse_event->button() == Qt::LeftButton && popup_allowed() &&
            mouse_event->position().x() >= spin_->width() - kChevronAreaWidth) {
          action_->trigger();
          return true;
        }
      } else if (event->type() == QEvent::LanguageChange) {
        action_->setText(QObject::tr("Open value slider"));
        action_->setToolTip(action_->text());
        chevron_->setToolTip(action_->text());
      }
    }
    if (watched == editor_) {
      if (event->type() == QEvent::Resize || event->type() == QEvent::Show) {
        update_chevron_geometry();
      } else if (event->type() == QEvent::MouseButtonPress) {
        const auto* mouse_event = static_cast<QMouseEvent*>(event);
        if (mouse_event->button() == Qt::LeftButton && popup_allowed() &&
            mouse_event->position().x() >=
                editor_->width() - kChevronAreaWidth) {
          action_->trigger();
          return true;
        }
      }
    }
    return QObject::eventFilter(watched, event);
  }

private:
  // Posted while the press is still being delivered to the popup; the popup closes
  // during that delivery, so the replay arrives with no popup open and ahead of the
  // release. A window a modal dialog blocks never gets it.
  static void replay_press_outside_popup(const QMouseEvent& press) {
    const auto global = press.globalPosition();
    auto* target = QApplication::widgetAt(global.toPoint());
    if (target == nullptr) {
      return;
    }
    auto* top = target->window();
    if (auto* modal = QApplication::activeModalWidget();
        modal != nullptr && top != modal && !modal->isAncestorOf(top)) {
      return;
    }
    auto* window = top->windowHandle();
    if (window == nullptr) {
      return;
    }
    const auto local = window->mapFromGlobal(global);
    QCoreApplication::postEvent(window, new QMouseEvent(QEvent::MouseButtonPress, local, local, global,
                                                        press.button(), press.buttons(), press.modifiers()));
  }

  // A greyed-out or read-only field offers no value slider (GitHub issue 194: the
  // marquee's Width and Height, greyed by Style: Normal, still opened it). Event filters
  // see presses a disabled widget itself ignores, so this check has to be explicit.
  [[nodiscard]] bool popup_allowed() const {
    return spin_->isEnabled() && !spin_->isReadOnly();
  }

  void update_chevron_geometry() {
    if (chevron_ == nullptr) {
      return;
    }
    const auto editor_rect = editor_->rect();
    chevron_->setGeometry(editor_rect.right() - kChevronAreaWidth + 1,
                          editor_rect.top(), kChevronAreaWidth,
                          editor_rect.height());
    chevron_->raise();
  }

  std::vector<double> quick_values() const {
    const double minimum = spin_->minimum();
    const double maximum = spin_->maximum();
    std::vector<double> candidates;
    if (field_suffix(spin_).trimmed() == QStringLiteral("%") && minimum >= 0.0 &&
        maximum <= 100.0) {
      candidates = minimum <= 0.0
                       ? std::vector<double>{0, 10, 25, 50, 75, 100}
                       : std::vector<double>{1, 5, 10, 25, 50, 75, 100};
    } else if (base_name_ == QStringLiteral("brushSize")) {
      candidates = {1, 5, 10, 25, 50, 100, 250};
    } else if (base_name_ == QStringLiteral("textSize")) {
      candidates = {8, 10, 12, 18, 24, 36, 72};
    } else if (maximum - minimum <= 10.0) {
      for (int value = static_cast<int>(std::ceil(minimum));
           value <= static_cast<int>(std::floor(maximum)); ++value) {
        candidates.push_back(value);
      }
    } else if (maximum <= 100.0) {
      candidates = {minimum, 25, 50, 75, maximum};
    } else if (maximum <= 1024.0) {
      candidates = {minimum, 25, 50, 100, 250, maximum};
    } else {
      candidates = {minimum, 100, 1000, 5000, maximum};
    }

    std::vector<double> result;
    for (const auto candidate : candidates) {
      if (candidate < minimum || candidate > maximum) {
        continue;
      }
      if (result.empty() || std::abs(result.back() - candidate) > 0.0001) {
        result.push_back(candidate);
      }
    }
    return result;
  }

  QString quick_label(double value) const {
    const int decimals = [&] {
      if constexpr (std::is_base_of_v<QDoubleSpinBox, SpinBox>) {
        return spin_->decimals();
      } else {
        return 0;
      }
    }();
    auto number = QString::number(value, 'f', decimals);
    if (decimals > 0) {
      while (number.endsWith(QLatin1Char('0'))) {
        number.chop(1);
      }
      if (number.endsWith(QLatin1Char('.'))) {
        number.chop(1);
      }
    }
    return number + field_suffix(spin_);
  }

  QString quick_object_token(double value) const {
    auto token = QString::number(value, 'f', 3);
    while (token.endsWith(QLatin1Char('0'))) {
      token.chop(1);
    }
    if (token.endsWith(QLatin1Char('.'))) {
      token.chop(1);
    }
    token.replace(QLatin1Char('-'), QStringLiteral("Minus"));
    token.replace(QLatin1Char('.'), QStringLiteral("Point"));
    return token;
  }

  void show_popup() {
    if (popup_ != nullptr) {
      popup_->close();
      return;
    }
    if (!popup_allowed()) {
      return;
    }
    if (popup_dismissed_ms_ >= 0 &&
        popup_clock_.elapsed() - popup_dismissed_ms_ < 300) {
      popup_dismissed_ms_ = -1;
      return;
    }

    auto* popup = new QFrame(spin_, Qt::Popup);
    popup->setAttribute(Qt::WA_DeleteOnClose);
    // The press that closes the popup also goes to what is under it, so the first
    // canvas press after picking a value paints. Qt's own replay does not reach the
    // canvas, so it is off here and eventFilter re-posts the press the way Qt does
    // (to the window, so the usual implicit grab follows). Where the window system
    // swallows the outside press (Wayland), nothing arrives and nothing changes.
    popup->setAttribute(Qt::WA_NoMouseReplay);
    popup->installEventFilter(this);
    popup->setObjectName(base_name_ + QStringLiteral("Popup"));
    popup->setFrameShape(QFrame::StyledPanel);
    popup_ = popup;
    QObject::connect(popup, &QObject::destroyed, this, [this] {
      if (editor_->rect().contains(
              editor_->mapFromGlobal(QCursor::pos()))) {
        popup_dismissed_ms_ = popup_clock_.elapsed();
      }
    });

    auto* layout = new QVBoxLayout(popup);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);
    auto* slider = new QSlider(Qt::Horizontal, popup);
    slider->setObjectName(base_name_ + QStringLiteral("PopupSlider"));
    slider->setMinimumWidth(220);
    layout->addWidget(slider);

    const double slider_maximum = [this] {
      double maximum = static_cast<double>(spin_->maximum());
      const auto cap = spin_->property(kToolbarSpinboxSliderMaxProperty);
      bool cap_valid = false;
      if (const double cap_value = cap.toDouble(&cap_valid); cap_valid) {
        maximum = std::min(maximum, cap_value);
      }
      return std::max(maximum, static_cast<double>(spin_->value()));
    }();

    if constexpr (std::is_same_v<SpinBox, QSpinBox>) {
      const int maximum = static_cast<int>(std::lround(slider_maximum));
      if (spin_->property(kToolbarSpinboxSliderCurvedProperty).toBool()) {
        bind_curved_slider(*slider, *spin_, maximum);
      } else {
        slider->setRange(spin_->minimum(), maximum);
        slider->setPageStep(std::max(1, (maximum - spin_->minimum()) / 20));
        slider->setValue(spin_->value());
        QObject::connect(slider, &QSlider::valueChanged, spin_,
                         [spin = spin_](int new_value) { set_field_value(spin, new_value); });
        if (qobject_cast<OpacitySpinBox*>(spin_) != nullptr) {
          // The slider of a field on #FE already stands at 100, so End or Right moves nothing;
          // it still asks for 100% (GitHub issue 891).
          QObject::connect(slider, &QSlider::actionTriggered, spin_, [spin = spin_, slider](int action) {
            if (action != QAbstractSlider::SliderNoAction) {
              set_field_value(spin, slider->sliderPosition());
            }
          });
        }
        QObject::connect(spin_, &QSpinBox::valueChanged, popup,
                         [slider](int new_value) {
                           const QSignalBlocker blocker(slider);
                           slider->setValue(new_value);
                         });
      }
    } else if (spin_->property(kToolbarSpinboxSliderCurvedProperty).toBool()) {
      bind_curved_slider(*slider, *spin_, static_cast<int>(std::lround(slider_maximum)));
    } else {
      const int decimal_places = std::clamp(spin_->decimals(), 0, 3);
      const double scale = std::pow(10.0, decimal_places);
      const auto scaled = [scale](double value) {
        return static_cast<int>(std::clamp(
            static_cast<long long>(std::lround(value * scale)),
            static_cast<long long>(std::numeric_limits<int>::min()),
            static_cast<long long>(std::numeric_limits<int>::max())));
      };
      slider->setRange(scaled(spin_->minimum()), scaled(slider_maximum));
      slider->setPageStep(
          std::max(1, (slider->maximum() - slider->minimum()) / 20));
      slider->setValue(scaled(spin_->value()));
      QObject::connect(slider, &QSlider::valueChanged, spin_,
                       [spin = spin_, scale](int new_value) {
                         spin->setValue(static_cast<double>(new_value) / scale);
                       });
      QObject::connect(spin_, &QDoubleSpinBox::valueChanged, popup,
                       [slider, scaled](double new_value) {
                         const QSignalBlocker blocker(slider);
                         slider->setValue(scaled(new_value));
                       });
    }

    const auto choices = quick_values();
    if (!choices.empty()) {
      auto* quick_row = new QHBoxLayout();
      quick_row->setContentsMargins(0, 0, 0, 0);
      quick_row->setSpacing(3);
      for (const auto quick_value : choices) {
        const auto label = quick_label(quick_value);
        auto* button = new QPushButton(label, popup);
        button->setObjectName(base_name_ + QStringLiteral("Quick") +
                              quick_object_token(quick_value));
        button->setFixedWidth(
            std::clamp(button->fontMetrics().horizontalAdvance(label) + 16,
                       38, 78));
        button->setFixedHeight(24);
        quick_row->addWidget(button);
        QObject::connect(button, &QPushButton::clicked, spin_,
                         [spin = spin_, quick_value] {
                           if constexpr (std::is_same_v<SpinBox, QSpinBox>) {
                             set_field_value(spin, static_cast<int>(std::lround(quick_value)));
                           } else {
                             spin->setValue(quick_value);
                           }
                         });
      }
      layout->addLayout(quick_row);
    }

    popup->adjustSize();
    position_popup_below(*spin_, *popup);
    popup->show();
    slider->setFocus(Qt::PopupFocusReason);
  }

  SpinBox* spin_;
  QString base_name_;
  QAction* action_{nullptr};
  QLineEdit* editor_{nullptr};
  NumericPopupChevron* chevron_{nullptr};
  QPointer<QFrame> popup_{};
  QElapsedTimer popup_clock_{};
  qint64 popup_dismissed_ms_{-1};
};

// Scrub handles (dialog_utils.hpp). The value math works on any QSpinBox or
// QDoubleSpinBox; one ScrubGesture is one press-to-release drag.
double scrub_value(const QAbstractSpinBox* spin) {
  if (const auto* opacity = qobject_cast<const OpacitySpinBox*>(spin); opacity != nullptr) {
    return opacity->opacity().fractional_percent();
  }
  if (const auto* int_spin = qobject_cast<const QSpinBox*>(spin); int_spin != nullptr) {
    return int_spin->value();
  }
  if (const auto* double_spin = qobject_cast<const QDoubleSpinBox*>(spin); double_spin != nullptr) {
    return double_spin->value();
  }
  return 0.0;
}

// `steps` single steps away from `anchor`. Integer fields move only by whole steps,
// truncated toward zero, so a fine (Alt) drag changes the value every ten pixels in
// either direction.
void set_scrub_value(QAbstractSpinBox* spin, double anchor, double steps) {
  if (auto* opacity = qobject_cast<OpacitySpinBox*>(spin); opacity != nullptr) {
    // From an exact alpha (GitHub issue 891) to the percentages beside it, and back to it where
    // the drag began.
    opacity->set_opacity(OpacityValue::from_fractional_percent(anchor).stepped(
        static_cast<int>(std::clamp(std::trunc(steps), -100.0, 100.0))));
    return;
  }
  if (auto* int_spin = qobject_cast<QSpinBox*>(spin); int_spin != nullptr) {
    // A field whose arrows step by a tenth of the value's size (the arrowhead percents,
    // 10 to 100000) scrubs by the step its starting value has, so a drag is useful at both
    // ends of the range.
    double step = int_spin->singleStep();
    if (int_spin->stepType() == QAbstractSpinBox::AdaptiveDecimalStepType && std::abs(anchor) >= 100.0) {
      step = std::max(step, std::pow(10.0, std::floor(std::log10(std::abs(anchor))) - 1.0));
    }
    const double requested = anchor + std::trunc(steps) * step;
    const double value = std::clamp(requested, double(int_spin->minimum()), double(int_spin->maximum()));
    int_spin->setValue(static_cast<int>(std::lround(value)));
  } else if (auto* double_spin = qobject_cast<QDoubleSpinBox*>(spin); double_spin != nullptr) {
    double_spin->setValue(anchor + steps * double_spin->singleStep());
  }
}

// Pixels per step: Shift moves ten steps per pixel, Alt (Option) a tenth of a step,
// Photoshop's scrubby-slider modifiers.
double scrub_rate(Qt::KeyboardModifiers modifiers) {
  if ((modifiers & Qt::ShiftModifier) != 0) {
    return 10.0;
  }
  if ((modifiers & Qt::AltModifier) != 0) {
    return 0.1;
  }
  return 1.0;
}

// The pointer may be warped back to the far side of the screen during a scrub, so a
// long drag never stops at the screen edge. Wayland and the offscreen/minimal test
// platforms cannot move the pointer.
bool scrub_can_warp_pointer() {
  const auto platform = QGuiApplication::platformName();
  return !platform.startsWith(QLatin1String("wayland")) && platform != QLatin1String("offscreen") &&
         platform != QLatin1String("minimal");
}

QPoint* scrub_warp_destination_for_testing = nullptr;

// Only an outward move enters a wrap zone. The first pixel back from a stopped edge
// is still inside that zone and must travel normally.
std::optional<int> scrub_wrap_target(QPoint global, int from_x) {
  if (global.x() == from_x) {
    return std::nullopt;
  }
  const auto* screen = QGuiApplication::screenAt(global);
  if (screen != nullptr) {
    const auto bounds = screen->geometry();
    if (global.x() > from_x && global.x() >= bounds.right() - 1) {
      return bounds.left() + 2;
    }
    if (global.x() < from_x && global.x() <= bounds.left() + 1) {
      return bounds.right() - 2;
    }
  }
  return std::nullopt;
}

// Scrub move coalescing (docs/ui-conventions-dialogs.md, "Scrub move coalescing"): the test
// switch and how many moves were only recorded.
struct ScrubCoalescingState {
  ScrubMoveCoalescing mode{ScrubMoveCoalescing::Default};
  int coalesced{0};
};

ScrubCoalescingState& scrub_coalescing_state() {
  static ScrubCoalescingState state;
  return state;
}

class ScrubGesture;
// The gesture holding a recorded move, for the key and button flush in SliderDragCoalescer.
ScrubGesture* scrub_gesture_with_pending_move = nullptr;
// The gesture that is changing its field's value now (scrub_in_progress).
const ScrubGesture* scrub_gesture_scrubbing = nullptr;

class ScrubGesture {
public:
  ScrubGesture() = default;
  ScrubGesture(const ScrubGesture&) = delete;
  ScrubGesture& operator=(const ScrubGesture&) = delete;
  ~ScrubGesture() {
    drop_pending();
    end_scrubbing();
  }

  void press(QAbstractSpinBox* spin, QPoint global) {
    drop_pending();
    end_scrubbing();
    spin_ = spin;
    pressed_ = true;
    scrubbing_ = false;
    press_ = global;
    last_x_ = global.x();
    wrap_offset_ = 0;
  }

  [[nodiscard]] bool pressed() const noexcept { return pressed_; }
  [[nodiscard]] bool scrubbing() const noexcept { return scrubbing_; }
  [[nodiscard]] QAbstractSpinBox* spin() const noexcept { return spin_.data(); }

  // Follows the pointer; true once the drag passed the drag distance and changes the value.
  // Every value a scrub sets runs the field's whole valueChanged chain (a text relayout and
  // preview, a layer recomposite), and Wayland delivers every pointer motion, so only the
  // newest move of an event-loop pass is applied (GitHub #700): the first move of a pass
  // runs at once, later ones are recorded, and the pass end applies the latest. A scrub
  // value depends only on the pointer position and the anchor, so a dropped move changes
  // nothing while the anchor stays put. An outward screen-edge move can wrap or reset
  // the anchor and applies immediately. A move at another rate (Shift or Alt changed)
  // re-anchors at the value the last move at the old rate gave and at its own position, so
  // the recorded move is applied first and the move itself at once. A recorded move
  // therefore always has the anchor's rate. `window_system` is the event's spontaneous():
  // moves a test sends one by one are each applied.
  bool move(QPoint global, Qt::KeyboardModifiers modifiers, bool window_system) {
    if (!pressed_ || spin_.isNull()) {
      return false;
    }
    if (scrubbing_ && scrub_rate(modifiers) != anchor_rate_) {
      flush_pending_move();
      return apply_move(global, modifiers);
    }
    const auto mode = scrub_coalescing_state().mode;
    const bool coalesce = scrubbing_ && mode != ScrubMoveCoalescing::Off &&
                          (window_system || mode == ScrubMoveCoalescing::AllMoves);
    if (!coalesce) {
      drop_pending();  // an older position at the same rate: this one replaces it
      return apply_move(global, modifiers);
    }
    if (!pass_active_) {
      begin_pass();
      drop_pending();
      return apply_move(global, modifiers);
    }
    // An edge can warp or reset the anchor. Apply it before a queued reversal
    // can replace it, even if both moves arrive in the same event-loop pass.
    if (scrub_wrap_target(global, last_x_).has_value()) {
      drop_pending();
      return apply_move(global, modifiers);
    }
    pending_ = PendingMove{global, modifiers};
    scrub_gesture_with_pending_move = this;
    ensure_slider_drag_coalescing();  // its app-wide filter flushes this move on a key or button
    ++scrub_coalescing_state().coalesced;
    return true;
  }

  // Applies the recorded move now, so the release, a key or another button acts where the
  // pointer really is.
  void flush_pending_move() {
    if (!pending_.has_value()) {
      return;
    }
    const auto pending = *pending_;
    drop_pending();
    if (pressed_ && scrubbing_ && !spin_.isNull()) {
      (void)apply_move(pending.global, pending.modifiers);
    }
  }

  // Ends the gesture; a scrub ends with one editingFinished, so edit-session undo paths
  // record one step. A caller about to move focus off the field passes false: the
  // spin box's own focus-out emits it. Returns whether the gesture scrubbed.
  bool finish(bool emit_finished = true) {
    flush_pending_move();
    const bool scrubbed = pressed_ && scrubbing_;
    pressed_ = false;
    scrubbing_ = false;
    end_scrubbing();
    if (scrubbed && !spin_.isNull()) {
      spin_->setProperty(kScrubActiveProperty, false);
    }
    if (scrubbed && emit_finished && !spin_.isNull()) {
      Q_EMIT spin_->editingFinished();
    }
    return scrubbed;
  }

private:
  struct PendingMove {
    QPoint global;
    Qt::KeyboardModifiers modifiers;
  };

  bool apply_move(QPoint global, Qt::KeyboardModifiers modifiers) {
    const auto x = global.x() + wrap_offset_;
    if (!scrubbing_) {
      if (std::abs(x - press_.x()) < QApplication::startDragDistance()) {
        return false;
      }
      scrubbing_ = true;
      scrub_gesture_scrubbing = this;
      spin_->setProperty(kScrubActiveProperty, true);
      anchor_x_ = press_.x();
      anchor_value_ = scrub_value(spin_);
      anchor_rate_ = scrub_rate(modifiers);
    }
    // A modifier pressed or released mid-drag continues from the current value at the
    // new rate instead of jumping as if it had been held since the press.
    if (const auto rate = scrub_rate(modifiers); rate != anchor_rate_) {
      anchor_x_ = x;
      anchor_value_ = scrub_value(spin_);
      anchor_rate_ = rate;
    }
    set_scrub_value(spin_, anchor_value_, static_cast<double>(x - anchor_x_) * anchor_rate_);
    wrap_pointer(global);
    return true;
  }

  // Queued behind the input already waiting, so the pass ends once that has been read.
  void begin_pass() {
    pass_active_ = true;
    QMetaObject::invokeMethod(&pass_context_, [this] { end_pass(); }, Qt::QueuedConnection);
  }

  void end_pass() {
    pass_active_ = false;
    if (!pending_.has_value()) {
      return;
    }
    if (pressed_) {
      begin_pass();  // moves that queue up behind this one coalesce into the next pass
    }
    flush_pending_move();
  }

  void drop_pending() {
    pending_.reset();
    if (scrub_gesture_with_pending_move == this) {
      scrub_gesture_with_pending_move = nullptr;
    }
  }

  void end_scrubbing() {
    if (scrub_gesture_scrubbing == this) {
      scrub_gesture_scrubbing = nullptr;
    }
  }

  void wrap_pointer(QPoint global) {
    const int previous_x = std::exchange(last_x_, global.x());
    const auto target = scrub_wrap_target(global, previous_x);
    if (!target || spin_.isNull()) {
      return;
    }
    // Both spin box types expose their live bounds, including slider-backed fields.
    const double value = scrub_value(spin_);
    const double limit = spin_->property(global.x() > previous_x ? "maximum" : "minimum").toDouble();
    if (value == limit) {
      // Discard travel past the limit so the first step back changes the value.
      anchor_x_ = global.x() + wrap_offset_;
      anchor_value_ = value;
      return;
    }
    if (scrub_warp_destination_for_testing != nullptr) {
      *scrub_warp_destination_for_testing = QPoint(*target, global.y());
    } else if (scrub_can_warp_pointer()) {
      QCursor::setPos(*target, global.y());
    } else {
      return;
    }
    wrap_offset_ += qint64(global.x()) - *target;
    last_x_ = *target;
  }

  QPointer<QAbstractSpinBox> spin_;
  bool pressed_{false};
  bool scrubbing_{false};
  QPoint press_;
  qint64 anchor_x_{0};
  double anchor_value_{0.0};
  double anchor_rate_{1.0};
  qint64 wrap_offset_{0};
  int last_x_{0};
  bool pass_active_{false};
  std::optional<PendingMove> pending_;
  QObject pass_context_;  // dies with the gesture, taking a queued pass end with it
};

void flush_pending_scrub_move() {
  if (scrub_gesture_with_pending_move != nullptr) {
    scrub_gesture_with_pending_move->flush_pending_move();
  }
}

bool scrub_target_enabled(const QAbstractSpinBox* spin) {
  return spin != nullptr && spin->isEnabled() && !spin->isReadOnly();
}

// A label beside the field: every left press is a scrub gesture (a click changes nothing).
class ScrubLabelHandle final : public QObject {
public:
  ScrubLabelHandle(QLabel* label, QAbstractSpinBox* spin) : QObject(label), label_(label), spin_(spin) {
    label->installEventFilter(this);
    label->setCursor(Qt::SizeHorCursor);
  }

  [[nodiscard]] bool scrubs() const { return scrub_target_enabled(spin_); }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched != label_ || spin_.isNull()) {
      return QObject::eventFilter(watched, event);
    }
    switch (event->type()) {
      case QEvent::MouseButtonPress: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton || !scrub_target_enabled(spin_)) {
          return false;
        }
        gesture_.press(spin_, mouse->globalPosition().toPoint());
        return true;
      }
      case QEvent::MouseMove: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (!gesture_.pressed()) {
          return false;
        }
        (void)gesture_.move(mouse->globalPosition().toPoint(), mouse->modifiers(), mouse->spontaneous());
        return true;
      }
      case QEvent::MouseButtonRelease: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton || !gesture_.pressed()) {
          return false;
        }
        (void)gesture_.finish();
        return true;
      }
      default:
        break;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  QPointer<QLabel> label_;
  QPointer<QAbstractSpinBox> spin_;
  ScrubGesture gesture_;
};

// The field's own line edit. Until the field is being edited, a press is a gesture: a
// drag past the drag distance scrubs and then hands keyboard focus back to where it was,
// and a press released without moving enters text editing with the number selected.
// While the field is being edited (after that click, Tab, or typing; until Enter, Esc
// or focus loss) the line edit gets every mouse event, so drags select text and
// clicks place the caret. A prefix (`prefix_scrub`, the Layers panel's "Opacity:")
// always scrubs like a label, and its click enters editing too.
class ScrubFieldHandle final : public QObject {
public:
  ScrubFieldHandle(QLineEdit* editor, QAbstractSpinBox* spin, bool prefix_scrub)
      : QObject(editor), editor_(editor), spin_(spin), prefix_scrub_(prefix_scrub) {
    editor->installEventFilter(this);
    spin->installEventFilter(this);
    update_cursor(QPoint(-1, -1));
    QObject::connect(qApp, &QApplication::focusChanged, this, [this](QWidget* old, QWidget* now) {
      if (now != nullptr && (now == spin_.data() || now == editor_.data())) {
        focus_before_ = old;
      }
    });
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (spin_.isNull() || editor_.isNull()) {
      return QObject::eventFilter(watched, event);
    }
    if (watched == spin_) {
      watch_spin(event);
      return QObject::eventFilter(watched, event);
    }
    if (watched != editor_) {
      return QObject::eventFilter(watched, event);
    }
    switch (event->type()) {
      case QEvent::MouseButtonPress: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        const auto position = mouse->position().toPoint();
        if (mouse->button() != Qt::LeftButton || !scrub_target_enabled(spin_) || over_popup_chevron(position)) {
          return false;
        }
        const bool on_prefix = over_prefix(position);
        // Qt hands out click focus before the press arrives, so a focus that came with
        // this very press does not mean the field was already being edited.
        const bool focus_came_with_press = focus_in_pending_press_;
        focus_in_pending_press_ = false;
        if (!on_prefix && editing_ && !focus_came_with_press) {
          return false;
        }
        gesture_.press(spin_, mouse->globalPosition().toPoint());
        restore_focus_after_scrub_ = focus_came_with_press || !spin_->hasFocus();
        focus_to_restore_ = focus_came_with_press ? focus_before_ : QPointer<QWidget>();
        return true;
      }
      case QEvent::MouseMove: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (!gesture_.pressed()) {
          update_cursor(mouse->position().toPoint());
          return false;
        }
        if (gesture_.move(mouse->globalPosition().toPoint(), mouse->modifiers(), mouse->spontaneous())) {
          editor_->deselect();
        }
        return true;
      }
      case QEvent::MouseButtonRelease: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton || !gesture_.pressed()) {
          return false;
        }
        const bool focus_leaves = gesture_.scrubbing() && restore_focus_after_scrub_ && spin_->hasFocus();
        if (gesture_.finish(!focus_leaves)) {
          if (restore_focus_after_scrub_) {
            if (!focus_to_restore_.isNull() && focus_to_restore_->isVisible()) {
              focus_to_restore_->setFocus(Qt::OtherFocusReason);
            } else {
              spin_->clearFocus();
            }
          } else if (spin_->hasFocus()) {
            spin_->selectAll();
          }
        } else {
          editing_ = true;
          spin_->setFocus(Qt::MouseFocusReason);
          spin_->selectAll();
        }
        update_cursor(mouse->position().toPoint());
        return true;
      }
      case QEvent::Leave:
        if (!gesture_.pressed()) {
          update_cursor(QPoint(-1, -1));
        }
        break;
      default:
        break;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  void watch_spin(QEvent* event) {
    switch (event->type()) {
      case QEvent::FocusIn: {
        const auto reason = static_cast<QFocusEvent*>(event)->reason();
        if (reason == Qt::MouseFocusReason) {
          // Cleared once the event loop runs: the press that caused it arrives first.
          focus_in_pending_press_ = true;
          QMetaObject::invokeMethod(this, [this] { focus_in_pending_press_ = false; }, Qt::QueuedConnection);
        } else if (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason ||
                   reason == Qt::ShortcutFocusReason) {
          editing_ = true;
        }
        update_cursor(QPoint(-1, -1));
        break;
      }
      case QEvent::FocusOut:
        if (static_cast<QFocusEvent*>(event)->reason() != Qt::PopupFocusReason) {
          editing_ = false;
          update_cursor(QPoint(-1, -1));
        }
        break;
      case QEvent::KeyPress: {
        const auto key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter || key == Qt::Key_Escape) {
          editing_ = false;
        } else if (key != Qt::Key_Shift && key != Qt::Key_Control && key != Qt::Key_Alt &&
                   key != Qt::Key_Meta) {
          editing_ = true;
        }
        update_cursor(QPoint(-1, -1));
        break;
      }
      default:
        break;
    }
  }

  // The trailing area of a toolbar field opens its popup slider (NumericPopupController).
  bool over_popup_chevron(QPoint position) const {
    return spin_->property(kNumericPopupInstalledProperty).toBool() &&
           position.x() >= editor_->width() - kChevronAreaWidth;
  }

  bool over_prefix(QPoint position) const {
    if (!prefix_scrub_) {
      return false;
    }
    const auto prefix = spin_->property("prefix").toString();
    if (!prefix.isEmpty()) {
      return editor_->cursorPositionAt(position) < static_cast<int>(prefix.length());
    }
    // A dropped prefix (set_toolbar_spinbox_prefix_dropped) leaves the empty room left of the
    // right-aligned number as the handle. The caret lands before the first character up to
    // that character's middle, so a point that still maps there half a character and two
    // pixels further right is clear of the number.
    const auto text = editor_->text();
    if (text.isEmpty() || position.x() < 0 || editor_->cursorPositionAt(position) != 0) {
      return false;
    }
    const auto half_character = (editor_->fontMetrics().horizontalAdvance(text.front()) + 1) / 2;
    return editor_->cursorPositionAt(position + QPoint(half_character + 2, 0)) == 0;
  }

  // SizeHor wherever a press scrubs: the prefix, and the number while it is not being
  // edited. The I-beam while editing.
  void update_cursor(QPoint position) {
    const bool scrubs = !editing_ || (position.x() >= 0 && over_prefix(position));
    editor_->setCursor(scrubs ? Qt::SizeHorCursor : Qt::IBeamCursor);
  }

  QPointer<QLineEdit> editor_;
  QPointer<QAbstractSpinBox> spin_;
  bool prefix_scrub_{false};
  bool editing_{false};
  bool focus_in_pending_press_{false};
  bool restore_focus_after_scrub_{false};
  QPointer<QWidget> focus_before_;
  QPointer<QWidget> focus_to_restore_;
  ScrubGesture gesture_;
};

// The gap between a label and the field to its right scrubs like the label, so label,
// gap and field are one continuous zone. The gap belongs to the label's parent widget,
// which gets mouse tracking for the hover cursor; zones are measured at event time, so
// relayouts, wrapping and hidden rows need no bookkeeping.
class ScrubGapZones final : public QObject {
public:
  static void add(QLabel* label, QAbstractSpinBox* spin) {
    auto* parent = label->parentWidget();
    if (parent == nullptr) {
      return;
    }
    auto* zones = zones_of(*parent);
    if (zones == nullptr) {
      zones = new ScrubGapZones(parent);
      parent->setProperty(kZonesProperty, QVariant::fromValue<QObject*>(zones));
    }
    zones->pairs_.push_back({label, spin});
  }

  // One zone set per parent, reached through a property (no Q_OBJECT for findChild).
  static ScrubGapZones* zones_of(const QWidget& parent) {
    return static_cast<ScrubGapZones*>(parent.property(kZonesProperty).value<QObject*>());
  }

  [[nodiscard]] bool scrubs_at(QPoint position) const { return scrub_target_enabled(spin_at(position)); }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched != parent_) {
      return QObject::eventFilter(watched, event);
    }
    switch (event->type()) {
      case QEvent::MouseButtonPress: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        auto* spin = mouse->button() == Qt::LeftButton ? spin_at(mouse->position().toPoint()) : nullptr;
        if (!scrub_target_enabled(spin)) {
          return false;
        }
        gesture_.press(spin, mouse->globalPosition().toPoint());
        return true;
      }
      case QEvent::MouseMove: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (gesture_.pressed()) {
          (void)gesture_.move(mouse->globalPosition().toPoint(), mouse->modifiers(), mouse->spontaneous());
          return true;
        }
        show_cursor(spin_at(mouse->position().toPoint()) != nullptr);
        return false;
      }
      case QEvent::MouseButtonRelease: {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() != Qt::LeftButton || !gesture_.pressed()) {
          return false;
        }
        (void)gesture_.finish();
        show_cursor(spin_at(mouse->position().toPoint()) != nullptr);
        return true;
      }
      case QEvent::Leave:
        if (!gesture_.pressed()) {
          show_cursor(false);
        }
        break;
      default:
        break;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  // The widest gap that still reads as "label, field": layout spacing, never a slider
  // or another control sitting between them.
  static constexpr int kMaxGap = 24;
  static constexpr char kZonesProperty[] = "patchy.scrubGapZones";

  explicit ScrubGapZones(QWidget* parent)
      : QObject(parent), parent_(parent), parent_had_cursor_(parent->testAttribute(Qt::WA_SetCursor)) {
    parent->setMouseTracking(true);
    parent->installEventFilter(this);
  }

  QAbstractSpinBox* spin_at(QPoint position) const {
    for (const auto& pair : pairs_) {
      if (pair.label.isNull() || pair.spin.isNull() || !pair.label->isVisible() || !pair.spin->isVisible()) {
        continue;
      }
      const auto label = pair.label->geometry();
      const QRect field(parent_->mapFromGlobal(pair.spin->mapToGlobal(QPoint(0, 0))), pair.spin->size());
      const int gap = field.left() - label.right() - 1;
      if (gap <= 0 || gap > kMaxGap || field.top() > label.bottom() || field.bottom() < label.top()) {
        continue;
      }
      const QRect zone(QPoint(label.right() + 1, std::min(label.top(), field.top())),
                       QPoint(field.left() - 1, std::max(label.bottom(), field.bottom())));
      if (zone.contains(position)) {
        return pair.spin;
      }
    }
    return nullptr;
  }

  void show_cursor(bool scrub) {
    if (parent_had_cursor_ || parent_.isNull() || scrub == cursor_shown_) {
      return;
    }
    cursor_shown_ = scrub;
    if (scrub) {
      parent_->setCursor(Qt::SizeHorCursor);
    } else {
      parent_->unsetCursor();
    }
  }

  struct Pair {
    QPointer<QLabel> label;
    QPointer<QAbstractSpinBox> spin;
  };
  QPointer<QWidget> parent_;
  bool parent_had_cursor_{false};
  bool cursor_shown_{false};
  std::vector<Pair> pairs_;
  ScrubGesture gesture_;
};

// The label handle and its gap (when `label` is set) and the field handle on the spin
// box's own line edit, marking the spin box installed.
void install_scrub_handles(QLabel* label, QAbstractSpinBox* spin, bool prefix_scrub) {
  spin->setProperty(kScrubHandleInstalledProperty, true);
  if (label != nullptr) {
    new ScrubLabelHandle(label, spin);
    ScrubGapZones::add(label, spin);
  }
  if (auto* editor = spin->findChild<QLineEdit*>(); editor != nullptr) {
    new ScrubFieldHandle(editor, spin, prefix_scrub);
  }
}

bool label_names_a_field(const QLabel* label) {
  if (label->property(kScrubLabelExemptProperty).toBool()) {
    return false;
  }
  const auto text = label->text();
  return std::any_of(text.cbegin(), text.cend(), [](QChar c) { return c.isLetter(); });
}

void install_scrub_labels_in_layout(QLayout* layout);

// The child layouts of a container widget: its own layout, a QScrollArea's viewport
// widget, every page of a QTabWidget. Spin boxes and other leaf widgets have none.
std::vector<QLayout*> scrub_child_layouts(QWidget* widget) {
  std::vector<QLayout*> layouts;
  if (widget == nullptr || qobject_cast<QAbstractSpinBox*>(widget) != nullptr) {
    return layouts;
  }
  if (auto* scroll = qobject_cast<QScrollArea*>(widget); scroll != nullptr) {
    if (scroll->widget() != nullptr && scroll->widget()->layout() != nullptr) {
      layouts.push_back(scroll->widget()->layout());
    }
    return layouts;
  }
  if (auto* tabs = qobject_cast<QTabWidget*>(widget); tabs != nullptr) {
    // A page is often itself a QScrollArea (Preferences), so resolve it recursively.
    for (int page = 0; page < tabs->count(); ++page) {
      const auto page_layouts = scrub_child_layouts(tabs->widget(page));
      layouts.insert(layouts.end(), page_layouts.begin(), page_layouts.end());
    }
    return layouts;
  }
  if (widget->layout() != nullptr) {
    layouts.push_back(widget->layout());
  }
  return layouts;
}

// The first control inside a layout, in layout order and descending into sub-layouts
// and containers: sliders, spacers and labels that name nothing are passed over, so a
// form row's "[slider] [spin]", "[spin] - +" and "[spin] Digits [spin]" fields all
// answer with their spin box while "[color button] [spin]" answers with the button.
// A label that names a field counts as a control too: a caption above a grid of
// "Width [spin]" rows (Canvas Size's "New Size:") must leave those spins to their
// own labels.
QWidget* first_scrub_control(QLayout* layout) {
  if (layout == nullptr) {
    return nullptr;
  }
  for (int i = 0; i < layout->count(); ++i) {
    auto* item = layout->itemAt(i);
    if (item == nullptr) {
      continue;
    }
    if (item->layout() != nullptr) {
      if (auto* control = first_scrub_control(item->layout()); control != nullptr) {
        return control;
      }
      continue;
    }
    auto* widget = item->widget();
    if (widget == nullptr || qobject_cast<QSlider*>(widget) != nullptr) {
      continue;
    }
    if (auto* label = qobject_cast<QLabel*>(widget); label != nullptr) {
      if (label_names_a_field(label)) {
        return label;
      }
      continue;
    }
    const auto children = scrub_child_layouts(widget);
    if (children.empty()) {
      return widget;
    }
    for (auto* child : children) {
      if (auto* control = first_scrub_control(child); control != nullptr) {
        return control;
      }
    }
  }
  return nullptr;
}

// The spin box a label at `index` names, or nullptr: the label's buddy when that is a
// spin box; else the next item, looking past one QSlider ("label, slider, spin" rows);
// a spin box pairs directly, and a sub-layout or container pairs when its first
// control is a spin box (a form row's "[slider] [spin]" or "[spin] - +" field).
QAbstractSpinBox* scrub_target_for_label(QLayout* layout, int index, QLabel* label) {
  if (auto* buddy = qobject_cast<QAbstractSpinBox*>(label->buddy()); buddy != nullptr) {
    return buddy;
  }
  int next_index = index + 1;
  auto* next = layout->itemAt(next_index);
  if (next != nullptr && qobject_cast<QSlider*>(next->widget()) != nullptr) {
    ++next_index;
    next = layout->itemAt(next_index);
  }
  if (next == nullptr) {
    return nullptr;
  }
  if (auto* spin = qobject_cast<QAbstractSpinBox*>(next->widget()); spin != nullptr) {
    return spin;
  }
  if (next->layout() != nullptr) {
    return qobject_cast<QAbstractSpinBox*>(first_scrub_control(next->layout()));
  }
  for (auto* child : scrub_child_layouts(next->widget())) {
    if (auto* control = first_scrub_control(child); control != nullptr) {
      return qobject_cast<QAbstractSpinBox*>(control);
    }
  }
  return nullptr;
}

void install_scrub_labels_in_layout(QLayout* layout) {
  if (layout == nullptr) {
    return;
  }
  for (int i = 0; i < layout->count(); ++i) {
    auto* item = layout->itemAt(i);
    if (item == nullptr) {
      continue;
    }
    if (item->layout() != nullptr) {
      install_scrub_labels_in_layout(item->layout());
      continue;
    }
    auto* widget = item->widget();
    if (widget == nullptr) {
      continue;
    }
    if (auto* label = qobject_cast<QLabel*>(widget); label != nullptr) {
      if (label_names_a_field(label)) {
        install_scrub_label(label, scrub_target_for_label(layout, i, label));
      }
      continue;
    }
    for (auto* child : scrub_child_layouts(widget)) {
      install_scrub_labels_in_layout(child);
    }
  }
}

template <typename SpinBox>
void install_numeric_popup(SpinBox* spin) {
  if (spin->property(kNumericPopupInstalledProperty).toBool()) {
    return;
  }
  spin->setProperty(kNumericPopupInstalledProperty, true);
  new NumericPopupController<SpinBox>(spin);
}

}  // namespace

int frameless_window_edge_width() {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  return 1;
#else
  return 2;
#endif
}

int unreported_panel_allowance(const QString& platform, const QRect& screen, const QRect& available) {
  const bool may_hide_a_panel = platform.startsWith(QLatin1String("wayland"), Qt::CaseInsensitive) ||
                                platform.compare(QLatin1String("xcb"), Qt::CaseInsensitive) == 0;
  // GNOME's top bar is about 32 logical px, Plasma's panel 44 (its floating form about 60).
  constexpr int kPanelAllowance = 64;
  return may_hide_a_panel && available.height() >= screen.height() ? kPanelAllowance : 0;
}

int unreported_panel_allowance(const QScreen& screen) {
  return unreported_panel_allowance(QGuiApplication::platformName(), screen.geometry(), screen.availableGeometry());
}

void close_open_popup_widgets() {
  // Bounded: a popup that refuses to close (or reopens itself) must not hang the caller.
  for (int pass = 0; pass < 16; ++pass) {
    QWidget* popup = QApplication::activePopupWidget();
    if (popup == nullptr) {
      return;
    }
    popup->close();
    if (QApplication::activePopupWidget() == popup) {
      popup->hide();
      if (QApplication::activePopupWidget() == popup) {
        return;
      }
    }
  }
}

namespace {

ThemedQss dialog_chrome_style() {
  return ThemedQss(QStringLiteral(R"(
    QDialog {
      background: @window_bg;
      color: @text_primary;
      border: @@EDGE@@px solid @window_border;
    }
    QWidget#dialogChromeTitleBar {
      background: @title_bar_bg;
      border-bottom: 1px solid @title_bar_border;
      min-height: 34px;
      max-height: 34px;
    }
    QLabel#dialogChromePatchyBadge {
      background: transparent;
      border: 0;
    }
    QLabel#dialogChromeTitleLabel {
      background: transparent;
      color: @text_bright;
      font-weight: 600;
    }
    QWidget#dialogChromeContent {
      background: @window_bg;
    }
    QToolButton#dialogChromeCloseButton {
      background: transparent;
      border: 0;
      border-radius: 0;
      padding: 0;
      min-width: 46px;
      max-width: 46px;
      min-height: 34px;
      max-height: 34px;
    }
    QToolButton#dialogChromeCloseButton:hover {
      background: @window_close_hover_bg;
      border: 0;
    }
    QToolButton#dialogChromeCloseButton:pressed {
      background: @window_close_pressed_bg;
    }
    QPushButton[compactSymbolButton="true"] {
      padding: 0;
      min-width: 22px;
      max-width: 22px;
      min-height: 22px;
      max-height: 22px;
    }
  )").replace(QStringLiteral("@@EDGE@@"), QString::number(frameless_window_edge_width())));
}

class DialogChromeDragFilter final : public QObject {
public:
  explicit DialogChromeDragFilter(QDialog& dialog, QObject* parent) : QObject(parent), dialog_(dialog) {}

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    Q_UNUSED(watched);
    switch (event->type()) {
      case QEvent::MouseButtonPress: {
        auto* mouse_event = static_cast<QMouseEvent*>(event);
        if (mouse_event->button() == Qt::LeftButton) {
          drag_position_ = mouse_event->globalPosition().toPoint() - dialog_.frameGeometry().topLeft();
          dragging_ = true;
          if (auto* handle = dialog_.windowHandle(); handle != nullptr && handle->startSystemMove()) {
            dragging_ = false;
          }
          mouse_event->accept();
          return true;
        }
        break;
      }
      case QEvent::MouseMove: {
        auto* mouse_event = static_cast<QMouseEvent*>(event);
        if (dragging_ && (mouse_event->buttons() & Qt::LeftButton) != 0) {
          if (!dialog_.isMaximized() && !dialog_.isFullScreen()) {
            dialog_.move(mouse_event->globalPosition().toPoint() - drag_position_);
          }
          mouse_event->accept();
          return true;
        }
        break;
      }
      case QEvent::MouseButtonRelease:
        dragging_ = false;
        break;
      default:
        break;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  QDialog& dialog_;
  bool dragging_{false};
  QPoint drag_position_;
};

QString dialog_position_group(const QDialog& dialog) {
  auto id = dialog.property(kDialogPositionMemoryIdProperty).toString();
  if (id.isEmpty()) {
    id = dialog.objectName();
  }
  if (id.isEmpty()) {
    return {};
  }
  return QStringLiteral("dialogPositions/%1").arg(id);
}

QString dialog_position_key(const QDialog& dialog) {
  const auto group = dialog_position_group(dialog);
  return group.isEmpty() ? QString() : group + QStringLiteral("/pos");
}

QString dialog_position_moved_key(const QDialog& dialog) {
  const auto group = dialog_position_group(dialog);
  return group.isEmpty() ? QString() : group + QStringLiteral("/moved");
}

QSize dialog_placement_size(const QDialog& dialog) {
  auto size = dialog.testAttribute(Qt::WA_Resized) ? dialog.size() : dialog.sizeHint();
  if (!size.isValid() || size.isEmpty()) {
    size = dialog.size();
  }
  if (!size.isValid() || size.isEmpty()) {
    size = QSize(320, 200);
  }
  return size;
}

QSize dialog_placement_frame_size(const QDialog& dialog) {
  // Before show(), use the size hint. Once visible, QMessageBox has chosen
  // its actual size and the platform has supplied the title bar and borders.
  if (dialog.isVisible()) {
    return dialog.frameGeometry().size();
  }
  return dialog_placement_size(dialog) + (dialog.frameGeometry().size() - dialog.size());
}

QRect dialog_owner_geometry(const QDialog& dialog) {
  if (auto* parent = dialog.parentWidget(); parent != nullptr) {
    if (auto* owner = parent->window(); owner != nullptr && owner != &dialog && owner->frameGeometry().isValid()) {
      return owner->frameGeometry();
    }
    if (parent->frameGeometry().isValid()) {
      return parent->frameGeometry();
    }
  }

  if (auto* active = QApplication::activeWindow();
      active != nullptr && active != &dialog && active->frameGeometry().isValid()) {
    return active->frameGeometry();
  }

  if (auto* screen = QGuiApplication::primaryScreen(); screen != nullptr) {
    return screen->availableGeometry();
  }
  return QRect(0, 0, 640, 480);
}

QPoint clamped_dialog_position(const QDialog& dialog, QPoint position) {
  const auto size = dialog_placement_frame_size(dialog);
  QScreen* screen = QGuiApplication::screenAt(position + QPoint(size.width() / 2, size.height() / 2));
  if (screen == nullptr && dialog.parentWidget() != nullptr) {
    screen = dialog.parentWidget()->screen();
  }
  if (screen == nullptr) {
    screen = QGuiApplication::primaryScreen();
  }
  if (screen == nullptr) {
    return position;
  }

  const QRect available = screen->availableGeometry();
  const auto dialog_width = std::min(size.width(), available.width());
  const auto dialog_height = std::min(size.height(), available.height());
  const auto max_x = available.left() + std::max(0, available.width() - dialog_width);
  const auto max_y = available.top() + std::max(0, available.height() - dialog_height);
  return QPoint(std::clamp(position.x(), available.left(), max_x), std::clamp(position.y(), available.top(), max_y));
}

QPoint centered_dialog_position(const QDialog& dialog) {
  const auto owner = dialog_owner_geometry(dialog);
  const auto size = dialog_placement_frame_size(dialog);
  return clamped_dialog_position(
      dialog, owner.center() - QPoint(size.width() / 2, size.height() / 2));
}

bool restore_dialog_position(QDialog& dialog) {
  const auto key = dialog_position_key(dialog);
  const auto moved_key = dialog_position_moved_key(dialog);
  if (key.isEmpty() || moved_key.isEmpty()) {
    return false;
  }

  auto settings = app_settings();
  if (!settings.value(moved_key, false).toBool()) {
    return false;
  }
  const auto stored_position = settings.value(key);
  if (!stored_position.canConvert<QPoint>()) {
    return false;
  }
  // A position remembered on a screen the owner no longer occupies (a monitor
  // unplugged, the main window moved to another display) would strand the
  // dialog away from the app: fall back to centering on the owner instead.
  if (auto* parent = dialog.parentWidget(); parent != nullptr) {
    if (auto* owner_screen = parent->window()->screen(); owner_screen != nullptr) {
      const QRect remembered(stored_position.toPoint(), dialog_placement_frame_size(dialog));
      if (!remembered.intersects(owner_screen->availableGeometry())) {
        return false;
      }
    }
  }
  dialog.move(clamped_dialog_position(dialog, stored_position.toPoint()));
  return true;
}

#ifdef Q_OS_WASM
constexpr auto kDialogOverflowScrollInstalledProperty = "patchy.dialogOverflowScrollInstalled";

// Last resort for a dialog whose LAYOUT minimum exceeds the canvas: resizing
// below that minimum would only overlap the same controls, so the content
// moves into a scroll area instead and the dialog then fits the canvas with
// its button row reachable by scrolling. Dark-chrome dialogs keep the title
// bar fixed and scroll the content area below it; other dialogs scroll whole.
bool install_dialog_overflow_scroll(QDialog& dialog, QSize bound) {
  if (dialog.property(kDialogOverflowScrollInstalledProperty).toBool()) {
    return false;
  }
  auto* layout = dialog.layout();
  if (layout == nullptr) {
    return false;
  }
  const auto layout_minimum = layout->totalMinimumSize();
  if (layout_minimum.width() <= bound.width() && layout_minimum.height() <= bound.height()) {
    return false;
  }
  dialog.setProperty(kDialogOverflowScrollInstalledProperty, true);

  auto* scroll = new QScrollArea(&dialog);
  scroll->setObjectName(QStringLiteral("dialogOverflowScroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setStyleSheet(
      QStringLiteral("QScrollArea#dialogOverflowScroll { background: transparent; }"
                     "QScrollArea#dialogOverflowScroll > QWidget > QWidget { background: transparent; }"));

  if (auto* content = dialog.findChild<QWidget*>(QStringLiteral("dialogChromeContent"), Qt::FindDirectChildrenOnly);
      content != nullptr) {
    if (auto* item = layout->replaceWidget(content, scroll); item != nullptr) {
      delete item;
    }
    scroll->setWidget(content);
  } else {
    auto* container = new QWidget(scroll);
    // setLayout on a widget steals the layout, and with it every child widget,
    // from its previous widget (the Designer container-morph path).
    container->setLayout(layout);
    scroll->setWidget(container);
    auto* root = new QVBoxLayout(&dialog);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(scroll);
  }
  return true;
}

// The browser canvas is the entire "screen" and no window manager exists to
// rescue an oversized window, so a dialog taller than the canvas leaves its
// button row unreachable below the page fold. Shrink the dialog, and the
// explicit minimum several large dialogs set above what a small browser
// window can show, to the canvas before placing it; when even the layout
// minimum cannot fit, install_dialog_overflow_scroll makes the content
// scrollable so the shrink can proceed. Desktop builds keep the platform
// window manager's behavior.
void clamp_dialog_to_screen(QDialog& dialog) {
  const auto* screen =
      dialog.parentWidget() != nullptr ? dialog.parentWidget()->screen() : QGuiApplication::primaryScreen();
  if (screen == nullptr) {
    return;
  }
  QSize bound = screen->availableGeometry().size();
  if (!dialog.windowFlags().testFlag(Qt::FramelessWindowHint)) {
    // The Qt-drawn frame does not exist until the window is created, so
    // reserve its space through the style's title-bar metric plus borders.
    bound.rwidth() -= 8;
    bound.rheight() -= dialog.style()->pixelMetric(QStyle::PM_TitleBarHeight, nullptr, &dialog) + 8;
  }
  if (bound.isEmpty()) {
    return;
  }
  const auto minimum = dialog.minimumSize();
  if (minimum.width() > bound.width() || minimum.height() > bound.height()) {
    dialog.setMinimumSize(minimum.boundedTo(bound));
  }
  // Capture the intended size before any scroll wrap: wrapping collapses the
  // size hint, and the pre-wrap size is what should be clamped to the canvas.
  const auto size = dialog_placement_size(dialog);
  const bool wrapped = install_dialog_overflow_scroll(dialog, bound);
  if (wrapped || size.width() > bound.width() || size.height() > bound.height()) {
    dialog.resize(size.boundedTo(bound));
  }
}
#endif

// A dialog sized for the default text by a resize() call, or one whose word-wrapped text
// needs more height than its first layout pass gave it, is grown to what its content asks
// for when the interface text size is not the default (GitHub issue 495;
// docs/ui-text-size.md), up to the screen. At the default text size nothing changes.
// After the first placement (`initial` false) only the height word-wrapped text needs is
// restored, so a dialog the user made smaller keeps its size until its text changes.
#ifndef Q_OS_WASM
static void grow_dialog_for_text_size(QDialog& dialog, bool initial = true) {
  if (ui_text_size_percent() == 100 || qobject_cast<QMessageBox*>(&dialog) != nullptr ||
      qobject_cast<QProgressDialog*>(&dialog) != nullptr || dialog.isMaximized() || dialog.isFullScreen()) {
    return;
  }
  auto* layout = dialog.layout();
  if (layout == nullptr || layout->sizeConstraint() == QLayout::SetFixedSize) {
    return;
  }
  const auto* screen =
      dialog.parentWidget() != nullptr ? dialog.parentWidget()->screen() : QGuiApplication::primaryScreen();
  QSize bound(16777215, 16777215);
  if (screen != nullptr) {
    bound = screen->availableGeometry().size() - (dialog.frameGeometry().size() - dialog.size());
  }
  // Once shown, the real size: the size hint can have grown since (fonts the sheet applied
  // at polish) without the window following.
  const auto current = dialog.isVisible() ? dialog.size() : dialog_placement_size(dialog);
  auto wanted = initial ? current.expandedTo(dialog.sizeHint()).boundedTo(dialog.maximumSize()) : current;
  if (layout->hasHeightForWidth()) {
    wanted.setHeight(std::max(wanted.height(), layout->totalHeightForWidth(wanted.width())));
  }
  // Never smaller than it is: a dialog already past the screen keeps its size.
  wanted = wanted.boundedTo(bound).boundedTo(dialog.maximumSize()).expandedTo(current);
  if (wanted != current) {
    dialog.resize(wanted);
  }
}
#endif

void place_dialog(QDialog& dialog, bool remember_position) {
#ifdef Q_OS_WASM
  clamp_dialog_to_screen(dialog);
#else
  grow_dialog_for_text_size(dialog);
#endif
  if (!remember_position || !restore_dialog_position(dialog)) {
    dialog.move(centered_dialog_position(dialog));
  }
}

void save_dialog_position(const QDialog& dialog) {
  const auto key = dialog_position_key(dialog);
  const auto moved_key = dialog_position_moved_key(dialog);
  if (key.isEmpty() || moved_key.isEmpty()) {
    return;
  }

  auto settings = app_settings();
  settings.setValue(key, dialog.pos());
  settings.setValue(moved_key, true);
}

void clear_dialog_position(const QDialog& dialog) {
  const auto group = dialog_position_group(dialog);
  if (group.isEmpty()) {
    return;
  }

  auto settings = app_settings();
  settings.remove(group);
}

bool has_remembered_dialog_position(const QDialog& dialog) {
  const auto key = dialog_position_key(dialog);
  const auto moved_key = dialog_position_moved_key(dialog);
  if (key.isEmpty() || moved_key.isEmpty()) {
    return false;
  }

  auto settings = app_settings();
  return settings.value(moved_key, false).toBool() && settings.value(key).canConvert<QPoint>();
}

class DialogPositionMemoryFilter final : public QObject {
public:
  explicit DialogPositionMemoryFilter(QDialog& dialog, bool remember_position, bool had_remembered_position)
      : QObject(&dialog), dialog_(dialog), remember_position_(remember_position),
        had_remembered_position_(had_remembered_position),
        placement_position_(dialog.pos()) {}

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    switch (event->type()) {
      case QEvent::Show:
        shown_ = true;
        had_remembered_position_ = remember_position_ && has_remembered_dialog_position(dialog_);
        initial_placement_pending_ = true;
        user_moved_ = false;
        placement_position_ = dialog_.pos();
        schedule_placement();
        break;
      case QEvent::Resize:
        if (shown_) {
          schedule_placement();
        }
        break;
#ifndef Q_OS_WASM
      // Text set after the dialog showed (a status line, an error) can need more height
      // than the dialog has; at a larger interface text size that cut rows off (GitHub
      // issue 495), so the dialog grows to fit once the layout settles.
      case QEvent::LayoutRequest:
        if (shown_ && ui_text_size_percent() != 100 && !grow_scheduled_) {
          grow_scheduled_ = true;
          QTimer::singleShot(0, this, [this] {
            grow_scheduled_ = false;
            if (dialog_.isVisible()) {
              grow_dialog_for_text_size(dialog_, /*initial=*/false);
            }
          });
        }
        break;
#endif
      case QEvent::Move:
        if (shown_ && !initial_placement_pending_ && !placing_ &&
            (dialog_.pos() - placement_position_).manhattanLength() > 2) {
          user_moved_ = true;
        }
        break;
      case QEvent::Close:
      case QEvent::Hide:
        shown_ = false;
        if (remember_position_) {
          if (user_moved_) {
            save_dialog_position(dialog_);
          } else if (!had_remembered_position_) {
            clear_dialog_position(dialog_);
          }
        }
        break;
      default:
        break;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  void schedule_placement() {
    if (placement_scheduled_) {
      return;
    }
    placement_scheduled_ = true;
    // A Show filter runs before QMessageBox::showEvent finishes sizing the
    // box. Recheck on the next turn, including native frame margins. Resize
    // also covers a message box growing when its Details section opens.
    QTimer::singleShot(0, this, [this] {
      placement_scheduled_ = false;
      if (!shown_ || !dialog_.isVisible()) {
        return;
      }
      placing_ = true;
      if (initial_placement_pending_) {
        place_dialog(dialog_, remember_position_);
      } else {
        dialog_.move(clamped_dialog_position(dialog_, dialog_.pos()));
      }
      placing_ = false;
      initial_placement_pending_ = false;
      if (!user_moved_) {
        placement_position_ = dialog_.pos();
      }
    });
  }

  QDialog& dialog_;
  const bool remember_position_;
  bool had_remembered_position_;
  bool shown_{false};
  bool user_moved_{false};
  bool initial_placement_pending_{false};
  bool placement_scheduled_{false};
#ifndef Q_OS_WASM
  bool grow_scheduled_{false};
#endif
  bool placing_{false};
  QPoint placement_position_;
};

#ifndef Q_OS_WASM
// The QFileDialog configuration cluster below only serves the desktop branches
// of the pickers; on wasm those branches delegate to dialog_utils_wasm.cpp and
// the unused helpers would each earn an -Wunused-function warning.
void apply_file_dialog_initial_path(QFileDialog& dialog, const QString& path, QFileDialog::AcceptMode accept_mode) {
  if (path.isEmpty()) {
    return;
  }

  const QFileInfo info(path);
  if (accept_mode == QFileDialog::AcceptSave) {
    if (const auto directory = info.absoluteDir(); directory.exists()) {
      dialog.setDirectory(directory);
    }
    if (!info.fileName().isEmpty()) {
      dialog.selectFile(info.fileName());
    }
    return;
  }

  if (info.isDir()) {
    dialog.setDirectory(info.absoluteFilePath());
    return;
  }
  if (info.exists()) {
    dialog.setDirectory(info.absolutePath());
    dialog.selectFile(info.fileName());
    return;
  }
  dialog.setDirectory(path);
}

bool use_qt_file_dialog_controls() {
  // Native dialogs on every platform (Windows shell dialogs, macOS panels, portal
  // dialogs inside Flatpak); only the offscreen test platform forces Qt's own widget
  // dialog, which is what makes the file-dialog UI tests drivable.
  return QGuiApplication::platformName().compare(QStringLiteral("offscreen"), Qt::CaseInsensitive) == 0;
}

void configure_file_dialog(QFileDialog& dialog, const QString& object_name, const QString& initial_path,
                           QFileDialog::AcceptMode accept_mode, QFileDialog::FileMode file_mode,
                           QString* selected_filter) {
  if (!object_name.isEmpty()) {
    dialog.setObjectName(object_name);
  }
  if (use_qt_file_dialog_controls()) {
    dialog.setOption(QFileDialog::DontUseNativeDialog, true);
  }
  dialog.setAcceptMode(accept_mode);
  dialog.setFileMode(file_mode);
  dialog.resize(760, 520);
  apply_file_dialog_initial_path(dialog, initial_path, accept_mode);
  if (selected_filter != nullptr && !selected_filter->isEmpty()) {
    dialog.selectNameFilter(*selected_filter);
  }
}

void install_save_file_recent_dropdown(QFileDialog& dialog, const QStringList& recent_files) {
  if (recent_files.isEmpty()) {
    return;
  }

  QStringList paths;
  for (const auto& path : recent_files) {
    const auto absolute_path = QFileInfo(path).absoluteFilePath();
    if (!absolute_path.isEmpty() && !paths.contains(absolute_path)) {
      paths.push_back(absolute_path);
    }
  }
  if (paths.isEmpty()) {
    return;
  }

  auto* file_name_edit = dialog.findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
  if (file_name_edit == nullptr || file_name_edit->parentWidget() == nullptr) {
    return;
  }

  auto* combo = new QComboBox(file_name_edit->parentWidget());
  combo->setObjectName(QStringLiteral("saveAsRecentFileNameCombo"));
  combo->setEditable(true);
  combo->setInsertPolicy(QComboBox::NoInsert);
  combo->setSizePolicy(file_name_edit->sizePolicy());
  for (const auto& path : paths) {
    combo->addItem(path, path);
    combo->setItemData(combo->count() - 1, path, Qt::ToolTipRole);
  }
  combo->setEditText(file_name_edit->text());

  if (auto* parent_layout = file_name_edit->parentWidget()->layout(); parent_layout != nullptr) {
    if (auto* item = parent_layout->replaceWidget(file_name_edit, combo); item != nullptr) {
      delete item;
      file_name_edit->hide();
    }
  }

  QObject::connect(combo->lineEdit(), &QLineEdit::textChanged, &dialog, [file_name_edit](const QString& text) {
    if (file_name_edit->text() != text) {
      file_name_edit->setText(text);
    }
  });
  QObject::connect(file_name_edit, &QLineEdit::textChanged, combo, [combo](const QString& text) {
    if (combo->currentText() != text) {
      combo->setEditText(text);
    }
  });
  QObject::connect(combo, &QComboBox::currentIndexChanged, &dialog, [&dialog, combo](int index) {
    const auto path = combo->itemData(index).toString();
    if (path.isEmpty()) {
      return;
    }
    const QFileInfo info(path);
    if (info.absoluteDir().exists()) {
      dialog.setDirectory(info.absoluteDir());
    }
    if (!info.fileName().isEmpty()) {
      dialog.selectFile(info.fileName());
    }
  });
}
#endif  // !Q_OS_WASM

}  // namespace

QIcon dialog_chrome_close_icon() {
  return dialog_close_icon();
}

namespace {

// Frame, QSS padding, line-edit text margins, and the caret around the value
// text of an options-bar spin box: the box's 1px borders and 4px left padding,
// QLineEdit's 2px margin on each side, and the caret with a few pixels to
// spare. The stylesheet is not applied yet when the bar is built, so this
// cannot be read from the widget. Do not widen it to fix a clipped value: the
// tool rows are budgeted for one line (ui_brush_tip_picker_keeps_options_bar_height),
// and a value that overruns by a whole digit means the box was measured with
// a different font than the one drawing it, which the refresher below handles.
constexpr int kToolbarSpinboxChromeWidth = 14;
constexpr auto kToolbarSpinboxMinWidthProperty = "patchy.toolbarSpinboxMinWidth";
constexpr auto kToolbarSpinboxRefresherProperty = "patchy.toolbarSpinboxRefresherInstalled";
// set_toolbar_spinbox_prefix's label and whether set_toolbar_spinbox_prefix_dropped hides it.
constexpr auto kToolbarSpinboxLabelPrefixProperty = "patchy.toolbarSpinboxLabelPrefix";
constexpr auto kToolbarSpinboxPrefixDroppedProperty = "patchy.toolbarSpinboxPrefixDropped";

int toolbar_spinbox_width(int width, const QFontMetrics& metrics, const QString& min_text,
                          const QString& max_text) {
  const int text_width = std::max(metrics.horizontalAdvance(min_text),
                                  metrics.horizontalAdvance(max_text));
  return std::max(width, text_width + kChevronAreaWidth + kToolbarSpinboxChromeWidth);
}

QString spinbox_value_text(const QSpinBox* spin, int value) {
  return spin->prefix() + spin->locale().toString(value) + field_suffix(spin);
}

QString spinbox_value_text(const QDoubleSpinBox* spin, double value) {
  return spin->prefix() + spin->locale().toString(value, 'f', spin->decimals()) + spin->suffix();
}

template <typename SpinBox>
int fitted_toolbar_spinbox_width(SpinBox* spin) {
  const int width = spin->property(kToolbarSpinboxMinWidthProperty).toInt();
  if constexpr (std::is_same_v<SpinBox, QDoubleSpinBox>) {
    if (const auto sample = spin->property(kToolbarSpinboxWidthSampleProperty); sample.isValid()) {
      const auto text = spinbox_value_text(spin, sample.toDouble());
      return toolbar_spinbox_width(width, spin->fontMetrics(), text, text);
    }
  }
  return toolbar_spinbox_width(width, spin->fontMetrics(), spinbox_value_text(spin, spin->minimum()),
                               spinbox_value_text(spin, spin->maximum()));
}

template <typename SpinBox>
void refresh_toolbar_spinbox_width(SpinBox* spin) {
  const int width = fitted_toolbar_spinbox_width(spin);
  if (spin->property(kToolbarSpinboxStretchProperty).toBool()) {
    spin->setMinimumWidth(width);
    spin->setMaximumWidth(QWIDGETSIZE_MAX);
  } else {
    spin->setFixedWidth(width);
  }
}

// The width is measured from the box's font, and the theme stylesheet (or a
// later font change) replaces that font after the options bar is built. A box
// sized from the construction-time font can be too narrow for its widest value
// once the real font lands ("255" in the Fill tool's Tol box overran its
// chevron on screen, September 2026), so re-measure on every event that
// carries a new font or style.
template <typename SpinBox>
class ToolbarSpinboxWidthRefresher final : public QObject {
public:
  explicit ToolbarSpinboxWidthRefresher(SpinBox* spin) : QObject(spin), spin_(spin) {
    spin_->installEventFilter(this);
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == spin_) {
      switch (event->type()) {
        case QEvent::FontChange:
        case QEvent::StyleChange:
        case QEvent::Polish:
          refresh_toolbar_spinbox_width(spin_);
          break;
        default:
          break;
      }
    }
    return QObject::eventFilter(watched, event);
  }

private:
  SpinBox* spin_;
};

// Esc while typing in an options-bar field puts back the value it had when the edit began
// (GitHub issue 186). The field applies values as they are typed, so the value at focus-in
// (or at the last Enter) is the one to restore. An Esc with nothing to undo is left alone,
// so it still reaches the window's own Esc handling.
template <typename SpinBox>
class ToolbarSpinboxEscapeReverter final : public QObject {
public:
  explicit ToolbarSpinboxEscapeReverter(SpinBox* spin) : QObject(spin), spin_(spin) {
    remember();
    spin_->installEventFilter(this);
    QObject::connect(spin_, &QAbstractSpinBox::editingFinished, this, [this] { remember(); });
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched != spin_) {
      return QObject::eventFilter(watched, event);
    }
    if (event->type() == QEvent::FocusIn) {
      remember();
    } else if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
      auto* key_event = static_cast<QKeyEvent*>(event);
      if (key_event->key() == Qt::Key_Escape && key_event->modifiers() == Qt::NoModifier && edited()) {
        // Claim the key from window shortcuts first, then revert on the press itself.
        key_event->accept();
        if (event->type() == QEvent::KeyPress) {
          if (auto* field = qobject_cast<OpacitySpinBox*>(spin_); field != nullptr) {
            field->restore_opacity(opacity_);
          } else {
            spin_->setValue(value_);
          }
          spin_->selectAll();
        }
        return true;
      }
    }
    return QObject::eventFilter(watched, event);
  }

private:
  void remember() {
    value_ = spin_->value();
    text_ = spin_->text();
    if (const auto* field = qobject_cast<const OpacitySpinBox*>(spin_); field != nullptr) {
      opacity_ = field->opacity();
    }
  }
  bool edited() const { return spin_->text() != text_ || spin_->value() != value_; }

  SpinBox* spin_;
  decltype(std::declval<SpinBox&>().value()) value_{};
  OpacityValue opacity_;  // of an Opacity field, whose value() rounds an exact alpha
  QString text_;
};

template <typename SpinBox>
void configure_toolbar_spinbox_impl(SpinBox* spin, int width) {
  spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
  spin->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  spin->setProperty(kToolbarSpinboxMinWidthProperty, width);
  refresh_toolbar_spinbox_width(spin);
  if (!spin->property(kToolbarSpinboxRefresherProperty).toBool()) {
    spin->setProperty(kToolbarSpinboxRefresherProperty, true);
    new ToolbarSpinboxWidthRefresher<SpinBox>(spin);
    new ToolbarSpinboxEscapeReverter<SpinBox>(spin);
  }
  install_numeric_popup(spin);
  // A click into a toolbar field selects its value so typing replaces it
  // (GitHub issue 66; Qt only does this for keyboard focus).
  select_all_on_focus(*spin);
}

}  // namespace

void scale_font_size(QFont& font, double scale) {
  if (scale <= 0.0 || !std::isfinite(scale)) {
    return;
  }
  if (font.pixelSize() > 0) {
    font.setPixelSize(
        std::max(1, static_cast<int>(std::round(static_cast<double>(font.pixelSize()) * scale))));
  } else if (font.pointSizeF() > 0.0) {
    font.setPointSizeF(std::max(1.0, font.pointSizeF() * scale));
  }
}

QFont scaled_font(QFont font, double scale) {
  scale_font_size(font, scale);
  return font;
}

QFont offset_font(QFont font, int size_delta, bool bold) {
  font.setBold(bold);
  if (font.pixelSize() > 0) {
    font.setPixelSize(std::max(8, font.pixelSize() + size_delta));
  } else if (font.pointSizeF() > 0.0) {
    font.setPointSizeF(std::max(7.0, font.pointSizeF() + size_delta));
  }
  return font;
}

void install_scrub_label(QLabel* label, QAbstractSpinBox* spin) {
  if (label == nullptr || spin == nullptr || spin->property(kScrubHandleInstalledProperty).toBool() ||
      (qobject_cast<QSpinBox*>(spin) == nullptr && qobject_cast<QDoubleSpinBox*>(spin) == nullptr)) {
    return;
  }
  install_scrub_handles(label, spin, false);
}

void install_prefix_scrub(QSpinBox* spin) {
  if (spin == nullptr || spin->property(kScrubHandleInstalledProperty).toBool()) {
    return;
  }
  install_scrub_handles(nullptr, spin, true);
}

bool spin_box_scrub_active(const QAbstractSpinBox* spin) {
  return spin != nullptr && spin->property(kScrubActiveProperty).toBool();
}

bool scrub_handle_at(const QWidget& widget, QPoint position) {
  for (const auto* child : widget.children()) {
    if (const auto* handle = dynamic_cast<const ScrubLabelHandle*>(child); handle != nullptr && handle->scrubs()) {
      return true;
    }
  }
  const auto* zones = ScrubGapZones::zones_of(widget);
  return zones != nullptr && zones->scrubs_at(position);
}

bool scrub_in_progress() {
  return scrub_gesture_scrubbing != nullptr;
}

namespace {

// QMenu::initStyleOption is protected; naming it through a derived class yields the plain
// QMenu member pointer, which any caller may then use on a menu it holds.
struct MenuStyleOptionAccess : QMenu {
  using QMenu::initStyleOption;
};

}  // namespace

void init_menu_item_option(const QMenu& menu, const QAction& action, QStyleOptionMenuItem& option) {
  (menu.*(&MenuStyleOptionAccess::initStyleOption))(&option, &action);
}

int menu_item_text_indent(QMenu& menu, QAction& reference) {
  menu.ensurePolished();
  QStyleOptionMenuItem option;
  init_menu_item_option(menu, reference, option);
  const auto text = option.text.section(QLatin1Char('\t'), 0, 0);
  if (text.isEmpty()) {
    return 0;
  }
  // No check mark, no hover highlight: only the text tells the two drawings apart.
  option.checked = false;
  option.state &= ~(QStyle::State_Selected | QStyle::State_Sunken | QStyle::State_On);
  option.state |= QStyle::State_Off;
  const auto width = std::max(menu.width(), option.fontMetrics.horizontalAdvance(text) + 200);
  const auto height = std::max(menu.actionGeometry(&reference).height(), option.fontMetrics.height() + 16);
  option.rect = QRect(0, 0, width, height);
  const auto draw = [&menu](const QStyleOptionMenuItem& item) {
    QImage image(item.rect.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    menu.style()->drawControl(QStyle::CE_MenuItem, &item, &painter, &menu);
    painter.end();
    return image;
  };
  auto blank = option;
  blank.text.clear();
  const auto with_text = draw(option);
  const auto without_text = draw(blank);
  for (int x = 0; x < width; ++x) {
    for (int y = 0; y < height; ++y) {
      if (with_text.pixel(x, y) != without_text.pixel(x, y)) {
        return std::max(0, x - option.fontMetrics.leftBearing(text.front()));
      }
    }
  }
  return 0;
}

void install_scrub_labels_in(QWidget* container) {
  if (container != nullptr) {
    install_scrub_labels_in_layout(container->layout());
  }
}

namespace {

constexpr char kSelectAllOnFocusInstalledProperty[] = "patchy.selectAllOnFocus";

// Watches the widget that receives focus (`owner`) and selects `edit`'s text.
// For a spin box the two differ: QAbstractSpinBox takes the focus itself and
// hands the event to its line edit by a direct event() call, which no filter on
// the line edit ever sees.
class SelectAllOnFocusFilter : public QObject {
 public:
  SelectAllOnFocusFilter(QWidget& owner, QLineEdit& edit) : QObject(&owner), owner_(&owner), edit_(&edit) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::FocusIn) {
      // Queued so the click that gave focus does not immediately collapse the
      // selection (QLineEdit places its caret on the press after focus-in).
      QMetaObject::invokeMethod(
          owner_,
          [owner = owner_, edit = edit_] {
            if (owner != nullptr && edit != nullptr && owner->hasFocus()) {
              edit->selectAll();
            }
          },
          Qt::QueuedConnection);
    }
    return QObject::eventFilter(watched, event);
  }

 private:
  QPointer<QWidget> owner_;
  QPointer<QLineEdit> edit_;
};

void install_select_all_on_focus(QWidget& owner, QLineEdit& edit) {
  if (owner.property(kSelectAllOnFocusInstalledProperty).toBool()) {
    return;
  }
  owner.setProperty(kSelectAllOnFocusInstalledProperty, true);
  owner.installEventFilter(new SelectAllOnFocusFilter(owner, edit));
}

}  // namespace

void select_all_on_focus(QLineEdit& edit) {
  install_select_all_on_focus(edit, edit);
}

void select_all_on_focus(QAbstractSpinBox& spin) {
  if (auto* editor = spin.findChild<QLineEdit*>(); editor != nullptr) {
    install_select_all_on_focus(spin, *editor);
  }
}

void configure_toolbar_spinbox(QSpinBox* spin, int width) {
  configure_toolbar_spinbox_impl(spin, width);
}

void set_toolbar_spinbox_prefix(QSpinBox* spin, const QString& prefix) {
  if (spin == nullptr) {
    return;
  }
  spin->setProperty(kToolbarSpinboxLabelPrefixProperty, prefix);
  if (!toolbar_spinbox_prefix_dropped(spin)) {
    spin->setPrefix(prefix);
  }
}

bool toolbar_spinbox_prefix_dropped(const QSpinBox* spin) {
  return spin != nullptr && spin->property(kToolbarSpinboxPrefixDroppedProperty).toBool();
}

void set_toolbar_spinbox_prefix_dropped(QSpinBox* spin, bool dropped) {
  if (spin == nullptr || toolbar_spinbox_prefix_dropped(spin) == dropped) {
    return;
  }
  spin->setProperty(kToolbarSpinboxPrefixDroppedProperty, dropped);
  spin->setPrefix(dropped ? QString() : spin->property(kToolbarSpinboxLabelPrefixProperty).toString());
  if (spin->property(kToolbarSpinboxMinWidthProperty).isValid()) {
    refresh_toolbar_spinbox_width(spin);
  }
}

int toolbar_spinbox_width_with_prefix(const QSpinBox* spin, bool with_prefix) {
  if (spin == nullptr) {
    return 0;
  }
  // The label when one was recorded (it may be dropped right now), else the box's own prefix.
  const auto label = spin->property(kToolbarSpinboxLabelPrefixProperty);
  const auto prefix = !with_prefix ? QString() : label.isValid() ? label.toString() : spin->prefix();
  const auto text = [spin, &prefix](int value) { return prefix + spin->locale().toString(value) + field_suffix(spin); };
  return toolbar_spinbox_width(spin->property(kToolbarSpinboxMinWidthProperty).toInt(), spin->fontMetrics(),
                               text(spin->minimum()), text(spin->maximum()));
}

void configure_toolbar_spinbox(QDoubleSpinBox* spin, int width) {
  configure_toolbar_spinbox_impl(spin, width);
}

bool spin_box_is_being_typed_in(const QAbstractSpinBox* spin) {
  return spin != nullptr && spin->hasFocus();
}

void set_spin_value_unless_typing(QDoubleSpinBox* spin, double value) {
  if (spin == nullptr) {
    return;
  }
  // setValue rounds to decimals(): within half a last digit the field already shows it.
  const double half_digit = 0.5 * std::pow(10.0, -spin->decimals());
  if (spin_box_is_being_typed_in(spin) && std::abs(spin->value() - value) < half_digit) {
    return;
  }
  spin->setValue(value);
}

void set_spin_value_unless_typing(QSpinBox* spin, int value) {
  if (spin == nullptr || (spin_box_is_being_typed_in(spin) && spin->value() == value)) {
    return;
  }
  spin->setValue(value);
}

void configure_dialog_spinbox(QSpinBox* spin, int width) {
  spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
  spin->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  spin->setMinimumWidth(ui_text_length(width));
  spin->setMinimumHeight(ui_text_length(24));
}

void configure_dialog_spinbox(QDoubleSpinBox* spin, int width) {
  spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
  spin->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  spin->setMinimumWidth(ui_text_length(width));
  spin->setMinimumHeight(ui_text_length(24));
}

void match_ok_cancel_widths(QDialogButtonBox& buttons) { equalize_dialog_button_widths(&buttons); }

namespace {

// Shared body of the add_dialog_slider_spin_row overloads: `spin` arrives
// constructed (plain or unit-entry) and is reparented into the row, as is `slider`
// when the caller made its own (otherwise a plain QSlider named slider_object_name).
QSpinBox* add_dialog_slider_spin_row_with(QFormLayout* form, QWidget* parent, const QString& label,
                                          const QString& slider_object_name, QSpinBox* spin, int minimum,
                                          int maximum, int value, int spin_width, int row_spacing,
                                          bool step_buttons, int slider_maximum, SliderCurve curve,
                                          QSlider* slider = nullptr) {
  // The default (and any value at or past `maximum`) means no cap. A negative
  // sentinel would collide with ranges like an angle's -180..180.
  const auto slider_top = std::clamp(std::min(slider_maximum, maximum), minimum, maximum);
  auto* row = new QWidget(parent);
  auto* row_layout = new QHBoxLayout(row);
  row_layout->setContentsMargins(0, 0, 0, 0);
  if (row_spacing >= 0) {
    row_layout->setSpacing(row_spacing);
  }
  if (slider != nullptr) {
    slider->setParent(row);
  } else {
    slider = new QSlider(Qt::Horizontal, row);
    slider->setObjectName(slider_object_name);
  }
  spin->setParent(row);
  spin->setRange(minimum, maximum);
  spin->setValue(value);
  configure_dialog_spinbox(spin, spin_width);
  row_layout->addWidget(slider, 1);
  if (step_buttons) {
    // The field and its - / + pair read as one control: tight spacing inside,
    // the row's own gap between them and the slider.
    auto* field_layout = new QHBoxLayout();
    field_layout->setContentsMargins(0, 0, 0, 0);
    field_layout->setSpacing(2);
    field_layout->addWidget(spin);
    row_layout->addLayout(field_layout);
    add_spin_step_buttons(spin, field_layout, label);
  } else {
    row_layout->addWidget(spin);
  }
  if (curve == SliderCurve::FineLowEnd) {
    bind_curved_slider(*slider, *spin, slider_top);
    form->addRow(label, row);
    return spin;
  }
  slider->setRange(minimum, slider_top);
  slider->setValue(std::min(value, slider_top));
  // The slider's echo of a typed value never rewrites the field (ui-conventions.md#number-fields).
  QObject::connect(slider, &QSlider::valueChanged, spin, [spin](int position) {
    if (spin->value() != position) {
      spin->setValue(position);
    }
  });
  if (slider_top == maximum) {
    QObject::connect(spin, qOverload<int>(&QSpinBox::valueChanged), slider, &QSlider::setValue);
  } else {
    // A typed value past the slider's end must not echo back through the
    // clamped slider and overwrite the spin box.
    QObject::connect(spin, qOverload<int>(&QSpinBox::valueChanged), slider, [slider, slider_top](int value) {
      const QSignalBlocker blocker(slider);
      slider->setValue(std::min(value, slider_top));
    });
  }
  form->addRow(label, row);
  return spin;
}

}  // namespace

void align_form_label_columns(std::initializer_list<QFormLayout*> forms) {
  std::vector<QWidget*> labels;
  int widest = 0;
  for (auto* form : forms) {
    if (form == nullptr) continue;
    for (int row = 0; row < form->rowCount(); ++row) {
      auto* item = form->itemAt(row, QFormLayout::LabelRole);
      auto* label = item != nullptr ? item->widget() : nullptr;
      if (label == nullptr) continue;
      labels.push_back(label);
      widest = std::max(widest, label->sizeHint().width());
    }
  }
  for (auto* label : labels) label->setMinimumWidth(widest);
}

QSpinBox* add_dialog_slider_spin_row(QFormLayout* form, QWidget* parent, const QString& label,
                                     const QString& slider_object_name, const QString& spin_object_name,
                                     int minimum, int maximum, int value, const QString& suffix,
                                     int spin_width, int row_spacing, bool step_buttons, int slider_maximum,
                                     SliderCurve curve) {
  auto* spin = new QSpinBox();
  spin->setObjectName(spin_object_name);
  if (!suffix.isEmpty()) {
    spin->setSuffix(suffix);
  }
  return add_dialog_slider_spin_row_with(form, parent, label, slider_object_name, spin, minimum, maximum, value,
                                         spin_width, row_spacing, step_buttons, slider_maximum, curve);
}

QSpinBox* add_dialog_slider_spin_row(QFormLayout* form, QWidget* parent, const QString& label, QSlider* slider,
                                     const QString& spin_object_name, int minimum, int maximum, int value,
                                     const QString& suffix, int spin_width) {
  auto* spin = new QSpinBox();
  spin->setObjectName(spin_object_name);
  if (!suffix.isEmpty()) {
    spin->setSuffix(suffix);
  }
  return add_dialog_slider_spin_row_with(form, parent, label, slider->objectName(), spin, minimum, maximum, value,
                                         spin_width, -1, false, std::numeric_limits<int>::max(), SliderCurve::Linear,
                                         slider);
}

UnitIntSpinBox* add_dialog_slider_spin_row(QFormLayout* form, QWidget* parent, const QString& label,
                                           const QString& slider_object_name, const QString& spin_object_name,
                                           int minimum, int maximum, int value, SpinUnit unit,
                                           UnitIntSpinBox::ContextProvider provider, int spin_width,
                                           int row_spacing, bool step_buttons, SliderCurve curve) {
  auto* spin = new UnitIntSpinBox(unit);
  spin->setObjectName(spin_object_name);
  spin->set_context_provider(std::move(provider));
  add_dialog_slider_spin_row_with(form, parent, label, slider_object_name, spin, minimum, maximum, value,
                                  spin_width, row_spacing, step_buttons, std::numeric_limits<int>::max(), curve);
  return spin;
}

void position_popup_below(const QWidget& anchor, QWidget& popup) {
  auto position = anchor.mapToGlobal(QPoint(0, anchor.height()));
  if (const auto* screen = anchor.screen(); screen != nullptr) {
    const auto available = screen->availableGeometry();
    position.setX(std::clamp(position.x(), available.left(),
                             std::max(available.left(), available.right() - popup.width() + 1)));
    if (position.y() + popup.height() > available.bottom() + 1) {
      position.setY(std::max(available.top(), anchor.mapToGlobal(QPoint(0, 0)).y() - popup.height()));
    }
  }
  popup.move(position);
}

void refresh_cursor_under_pointer() {
  auto* widget = QApplication::widgetAt(QCursor::pos());
  if (widget == nullptr) {
    return;
  }
  // Qt's own rule on entering a widget: a disabled widget shows its parent's cursor, and
  // the cursor comes from the nearest ancestor that set one, else the window's.
  while (!widget->isWindow() && !widget->isEnabled() && widget->parentWidget() != nullptr) {
    widget = widget->parentWidget();
  }
  auto* owner = widget;
  while (!owner->isWindow() && !owner->testAttribute(Qt::WA_SetCursor) && owner->internalWinId() == 0 &&
         owner->parentWidget() != nullptr) {
    owner = owner->parentWidget();
  }
  auto* native = owner->internalWinId() != 0 ? owner : owner->nativeParentWidget();
  auto* handle = native != nullptr ? native->windowHandle() : nullptr;
  if (handle == nullptr) {
    return;
  }
  if (owner->isWindow() || owner->testAttribute(Qt::WA_SetCursor)) {
    handle->setCursor(owner->cursor());
  } else {
    handle->unsetCursor();
  }
}

namespace {

constexpr char kScrollingListPopupProperty[] = "patchy.scrollingListPopup";

// Refits the combo's list window each time it opens (fit_combo_popup_to_screen). The Show
// event arrives after QComboBox placed the window and before it scrolls to the current row.
class ComboPopupScreenFit final : public QObject {
public:
  explicit ComboPopupScreenFit(QComboBox& combo) : QObject(&combo), combo_(&combo) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::Show) {
      if (auto* popup = qobject_cast<QWidget*>(watched); popup != nullptr && popup->isWindow()) {
        fit_combo_popup_to_screen(*combo_, *popup);
      }
    }
    return QObject::eventFilter(watched, event);
  }

private:
  QComboBox* combo_;
};

constexpr char kEntryFitPopupProperty[] = "patchy.entryFitPopup";

// Widens the combo's list window on Show (fit_combo_popup_to_entries). The list is laid out
// by then, so the window's width less the viewport's is its frame and scroll bar.
class ComboPopupEntryFit final : public QObject {
public:
  explicit ComboPopupEntryFit(QComboBox& combo) : QObject(&combo), combo_(&combo) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::Show) {
      if (auto* popup = qobject_cast<QWidget*>(watched); popup != nullptr && popup->isWindow()) {
        widen(*popup);
      }
    }
    return QObject::eventFilter(watched, event);
  }

private:
  void widen(QWidget& popup) const {
    int widest = 0;
    for (int row = 0; row < combo_->count(); ++row) {
      widest = std::max(widest, combo_list_entry_width(*combo_, row));
    }
    const int needed = widest + popup.width() - combo_->view()->viewport()->width();
    if (needed <= popup.width()) {
      return;
    }
    auto rect = popup.geometry();
    rect.setWidth(needed);
    popup.setGeometry(rect);
    fit_combo_popup_to_screen(*combo_, popup);
  }

  QComboBox* combo_;
};

}  // namespace

int combo_list_entry_width(const QComboBox& combo, int row) {
  const auto* view = combo.view();
  const auto index = combo.model()->index(row, combo.modelColumn(), combo.rootModelIndex());
  const auto text = combo.itemText(row);
  auto* delegate = view->itemDelegateForIndex(index);
  if (text.isEmpty() || delegate == nullptr) {
    return 0;  // a separator
  }
  // The menu delegate draws with the combo's font (or the entry's own), the list delegate
  // with the view's.
  const auto role_font = index.data(Qt::FontRole);
  const QFontMetrics metrics(role_font.canConvert<QFont>() ? qvariant_cast<QFont>(role_font) : combo.font());
  const int text_width = std::max(metrics.horizontalAdvance(text), view->fontMetrics().horizontalAdvance(text));
  // The menu delegate (Fusion, macOS) sizes a row from the size it is handed, not from its
  // text, so it is handed the text's size; the view's sizeHintForIndex reports the style's
  // minimum row width for every entry.
  QStyleOptionViewItem option;
  option.initFrom(view);
  option.font = view->font();
  option.rect = QRect(0, 0, text_width, metrics.height());
  int width = delegate->sizeHint(option, index).width();
  if (qobject_cast<const QStyledItemDelegate*>(delegate) != nullptr) {
    // The list delegate: its size hint leaves out the inset some styles give the text of a
    // combo list row (Windows 11: 5 px a side), so the text's room is read from the style
    // the way it draws the row: the text rectangle of a wide row, less its text margins.
    constexpr int kProbeWidth = 1000;
    option.widget = view;
    option.text = text;
    option.features |= QStyleOptionViewItem::HasDisplay;
    if (const auto icon = combo.itemIcon(row); !icon.isNull()) {
      option.icon = icon;
      option.decorationSize = combo.iconSize();
      option.features |= QStyleOptionViewItem::HasDecoration;
    }
    option.rect = QRect(0, 0, kProbeWidth, metrics.height());
    const auto* style = view->style();
    const int text_room = style->subElementRect(QStyle::SE_ItemViewItemText, &option, view).width() -
                          2 * (style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, view) + 1);
    width = std::max(width, kProbeWidth - text_room + text_width);
  }
  return width;
}

int combo_box_text_room(const QComboBox& combo, int box_width) {
  QStyleOptionComboBox option;
  option.initFrom(&combo);
  option.editable = combo.isEditable();
  option.frame = combo.hasFrame();
  option.iconSize = combo.iconSize();
  option.subControls = QStyle::SC_All;
  option.rect = QRect(0, 0, box_width < 0 ? combo.width() : box_width, std::max(combo.height(), 1));
  const auto field = combo.style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, &combo);
  return field.width() - 2;
}

int combo_box_entry_width(const QComboBox& combo, int row) {
  const auto text = combo.itemText(row);
  if (text.isEmpty()) {
    return 0;
  }
  int width = combo.fontMetrics().horizontalAdvance(text);
  if (!combo.itemIcon(row).isNull()) {
    width += combo.iconSize().width() + 4;  // QCommonStyle's gap after the label's icon
  }
  return width;
}

namespace {

constexpr char kEntryFitBoxProperty[] = "patchy.entryFitBox";
constexpr char kEntryFitAlsoProperty[] = "patchy.entryFitAlso";

// The minimum width that shows the widest entry whole in the closed box. The edit field grows
// one for one with the box, so the shortfall at the size hint is added to it.
void apply_combo_entry_minimum_width(QComboBox& combo) {
  int widest = 0;
  for (int row = 0; row < combo.count(); ++row) {
    widest = std::max(widest, combo_box_entry_width(combo, row));
  }
  for (const auto& text : combo.property(kEntryFitAlsoProperty).toStringList()) {
    widest = std::max(widest, combo.fontMetrics().horizontalAdvance(text));
  }
  const int hint = combo.sizeHint().width();
  const int needed = hint + std::max(0, widest - combo_box_text_room(combo, hint));
  if (combo.minimumWidth() != needed) {
    combo.setMinimumWidth(needed);
  }
}

// Remeasures the closed box (fit_combo_to_entries) when what it is drawn with changes.
class ComboBoxEntryFit final : public QObject {
public:
  explicit ComboBoxEntryFit(QComboBox& combo) : QObject(&combo), combo_(&combo) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == combo_) {
      switch (event->type()) {
        case QEvent::Polish:
        case QEvent::Show:
        case QEvent::FontChange:
        case QEvent::StyleChange:
          apply_combo_entry_minimum_width(*combo_);
          break;
        default:
          break;
      }
    }
    return QObject::eventFilter(watched, event);
  }

private:
  QComboBox* combo_;
};

}  // namespace

void fit_combo_to_entries(QComboBox& combo, const QStringList& also_fits) {
  combo.setProperty(kEntryFitAlsoProperty, also_fits);
  fit_combo_popup_to_entries(combo);
  combo.setSizeAdjustPolicy(QComboBox::AdjustToContents);
  if (!combo.property(kEntryFitBoxProperty).toBool()) {
    combo.setProperty(kEntryFitBoxProperty, true);
    combo.installEventFilter(new ComboBoxEntryFit(combo));
    // Entries added, removed or renamed later (a language change) count too.
    QPointer<QComboBox> guarded(&combo);
    const auto remeasure = [guarded] {
      if (guarded != nullptr) {
        apply_combo_entry_minimum_width(*guarded);
      }
    };
    auto* model = combo.model();
    QObject::connect(model, &QAbstractItemModel::rowsInserted, &combo, remeasure);
    QObject::connect(model, &QAbstractItemModel::rowsRemoved, &combo, remeasure);
    QObject::connect(model, &QAbstractItemModel::dataChanged, &combo, remeasure);
    QObject::connect(model, &QAbstractItemModel::modelReset, &combo, remeasure);
  }
  combo.ensurePolished();  // the style sheet's padding counts toward the width
  apply_combo_entry_minimum_width(combo);
}

void fit_combo_popup_to_entries(QComboBox& combo) {
  if (combo.property(kEntryFitPopupProperty).toBool()) {
    return;
  }
  combo.setProperty(kEntryFitPopupProperty, true);
  combo.view()->window()->installEventFilter(new ComboPopupEntryFit(combo));
}

void fit_combo_popup_to_screen(const QComboBox& combo, QWidget& popup) {
  // A Wayland client cannot see its window's place on the output; the compositor keeps
  // the popup on screen there.
  auto* screen = combo.screen();
  if (screen == nullptr ||
      QGuiApplication::platformName().startsWith(QLatin1String("wayland"), Qt::CaseInsensitive)) {
    return;
  }
  const auto available = screen->availableGeometry();
  auto rect = popup.geometry();
  if (available.contains(rect) || available.isEmpty()) {
    return;
  }
  // Qt's own rule (below the box, else above it, else the taller side, scrolling), measured
  // against the area the taskbar and docks leave free.
  const QRect box(combo.mapToGlobal(QPoint(0, 0)), combo.size());
  const int below = available.bottom() - box.bottom();
  const int above = box.top() - available.top();
  const int height = std::min(rect.height(), available.height());
  if (height <= below) {
    rect = QRect(rect.left(), box.bottom() + 1, rect.width(), height);
  } else if (height <= above) {
    rect = QRect(rect.left(), box.top() - height, rect.width(), height);
  } else if (below >= above) {
    rect = QRect(rect.left(), box.bottom() + 1, rect.width(), std::max(below, 1));
  } else {
    rect = QRect(rect.left(), box.top() - above, rect.width(), std::max(above, 1));
  }
  if (rect.top() < available.top() || rect.bottom() > available.bottom()) {
    // The box itself sits outside the available area: keep the list on the screen.
    rect.setHeight(std::min(rect.height(), available.height()));
    rect.moveTop(std::clamp(rect.top(), available.top(), available.bottom() - rect.height() + 1));
  }
  rect.setWidth(std::min(rect.width(), available.width()));
  rect.moveLeft(std::clamp(rect.left(), available.left(), available.right() - rect.width() + 1));
  popup.setGeometry(rect);
}

bool uses_scrolling_list_popup(const QComboBox& combo) {
  return combo.property(kScrollingListPopupProperty).toBool();
}

void use_scrolling_list_popup(QComboBox& combo, int max_rows) {
  combo.setMaxVisibleItems(max_rows);
  if (combo.property(kScrollingListPopupProperty).toBool()) {
    return;
  }
  combo.setProperty(kScrollingListPopupProperty, true);
  // The sheet's hint wins over the style's SH_ComboBox_Popup; it cascades with (never
  // replaces) the theme sheet the window carries.
  combo.setStyleSheet(combo.styleSheet() + QStringLiteral("\nQComboBox { combobox-popup: 0; }"));
  // QComboBox turns the list's scroll bar off when it builds the view under a menu-style
  // popup and never turns it back on, so the list scrolled with no bar to drag.
  combo.view()->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  // On Windows QComboBox fits the list to the whole screen, taskbar included (GitHub issue 414).
  combo.view()->window()->installEventFilter(new ComboPopupScreenFit(combo));
}

ThemedQss dialog_spinbox_button_style() {
  return ThemedQss(QStringLiteral(R"(
    QSpinBox,
    QDoubleSpinBox {
      background: @field_bg;
      border: 1px solid @field_inset_border;
      border-top-color: @field_bevel_top;
      border-radius: 2px;
      color: @text_bright;
      min-height: 26px;
      padding-left: 6px;
      padding-right: 54px; /* keep text clear of the - / + buttons */
    }
    QSpinBox:disabled,
    QDoubleSpinBox:disabled {
      background: @spinbox_disabled_bg;
      color: @spinbox_disabled_text;
    }
    /* The decrement button sits on the left, the increment button on the
       far right, so the right-hand button always raises the value. */
    QSpinBox::down-button,
    QDoubleSpinBox::down-button {
      subcontrol-origin: border;
      subcontrol-position: center right;
      right: 27px;
      width: 24px;
      height: 24px;
      background: @button_bg;
      border: 1px solid @field_inset_border;
      border-top-color: @field_bevel_top;
      border-radius: 2px;
    }
    QSpinBox::up-button,
    QDoubleSpinBox::up-button {
      subcontrol-origin: border;
      subcontrol-position: center right;
      right: 1px;
      width: 24px;
      height: 24px;
      background: @button_bg;
      border: 1px solid @field_inset_border;
      border-top-color: @field_bevel_top;
      border-radius: 2px;
    }
    QSpinBox::up-button:hover,
    QSpinBox::down-button:hover,
    QDoubleSpinBox::up-button:hover,
    QDoubleSpinBox::down-button:hover {
      background: @button_hover_bg;
      border-color: @button_hover_border;
    }
    QSpinBox::up-button:pressed,
    QSpinBox::down-button:pressed,
    QDoubleSpinBox::up-button:pressed,
    QDoubleSpinBox::down-button:pressed {
      background: @accent_pressed_bg;
      border-color: @accent_border_bright;
    }
    QSpinBox::up-button:disabled,
    QSpinBox::down-button:disabled,
    QDoubleSpinBox::up-button:disabled,
    QDoubleSpinBox::down-button:disabled {
      background: @spin_button_disabled_bg;
      border-top-color: @spin_button_disabled_bevel;
    }
    QSpinBox::up-arrow,
    QDoubleSpinBox::up-arrow {
      image: url(@icon(spin-plus));
      width: 12px;
      height: 12px;
    }
    QSpinBox::up-arrow:disabled,
    QSpinBox::up-arrow:off,
    QDoubleSpinBox::up-arrow:disabled,
    QDoubleSpinBox::up-arrow:off {
      image: url(@icon(spin-plus-disabled));
    }
    QSpinBox::down-arrow,
    QDoubleSpinBox::down-arrow {
      image: url(@icon(spin-minus));
      width: 12px;
      height: 12px;
    }
    QSpinBox::down-arrow:disabled,
    QSpinBox::down-arrow:off,
    QDoubleSpinBox::down-arrow:disabled,
    QDoubleSpinBox::down-arrow:off {
      image: url(@icon(spin-minus-disabled));
    }
  )"));
}

namespace {

// What a line edit keeps free beside its text: the style's own insets (the Windows 11 style has
// some, Fusion none), the 2 px QLineEdit leaves on each side, and 1 for the caret.
int line_edit_side_room(const QLineEdit& edit) {
  constexpr QRect kProbe(0, 0, 200, 40);
  QStyleOptionFrame option;
  option.initFrom(&edit);
  option.rect = kProbe;
  option.lineWidth = edit.hasFrame() ? edit.style()->pixelMetric(QStyle::PM_DefaultFrameWidth, &option, &edit) : 0;
  const auto contents = edit.style()->subElementRect(QStyle::SE_LineEditContents, &option, &edit);
  const auto margins = edit.textMargins();
  return kProbe.width() - contents.width() + margins.left() + margins.right() + 5;
}

}  // namespace

int spin_box_fitting_width(QAbstractSpinBox& spin) {
  spin.ensurePolished();
  QStringList numbers;
  if (const auto* whole = qobject_cast<const QSpinBox*>(&spin); whole != nullptr) {
    auto locale = whole->locale();
    locale.setNumberOptions(locale.numberOptions() | QLocale::OmitGroupSeparator);
    for (const int value : {whole->minimum(), whole->maximum()}) {
      numbers << whole->prefix() + locale.toString(value) + whole->suffix();
    }
  } else if (const auto* real = qobject_cast<const QDoubleSpinBox*>(&spin); real != nullptr) {
    for (const double value : {real->minimum(), real->maximum()}) {
      numbers << real->prefix() + real->textFromValue(value) + real->suffix();
    }
  }
  int widest = 0;
  for (const auto& number : numbers) {
    widest = std::max(widest, spin.fontMetrics().horizontalAdvance(number));
  }
  const auto* edit = spin.findChild<QLineEdit*>();
  const int beside_text = edit != nullptr ? line_edit_side_room(*edit) : 0;
  constexpr QSize kProbe(200, 40);
  return widest + beside_text + kProbe.width() - spin_box_edit_field(spin, kProbe).width();
}

void show_dialog_spin_step_buttons(QAbstractSpinBox* spin) {
  spin->setButtonSymbols(QAbstractSpinBox::UpDownArrows);
  // On the field itself, so the dialog's other fields keep their own look. The edit area
  // already stops at the + button, so the right padding only clears the - button.
  append_themed_style(*spin, dialog_spinbox_button_style() +
                                 ThemedQss(QStringLiteral("QSpinBox, QDoubleSpinBox { padding-right: 30px; }")));
  if (spin->minimumWidth() == 0) {
    // Fusion's size hint can be a few pixels short of the longest number.
    spin->setMinimumWidth(spin_box_fitting_width(*spin));
  }
}

void show_panel_spin_step_buttons(QAbstractSpinBox* spin) {
  spin->setButtonSymbols(QAbstractSpinBox::UpDownArrows);
  // 20 px buttons, their 1 px frame included, in a field as high as the panel's others.
  append_themed_style(*spin, dialog_spinbox_button_style() + ThemedQss(QStringLiteral(R"(
    QSpinBox, QDoubleSpinBox {
      min-height: 20px;
      padding-left: 2px;
      padding-right: 24px;
    }
    QSpinBox::up-button, QDoubleSpinBox::up-button {
      width: 18px;
      height: 18px;
    }
    QSpinBox::down-button, QDoubleSpinBox::down-button {
      right: 21px;
      width: 18px;
      height: 18px;
    }
  )")));
}

QToolButton* make_spin_presets_button(QSpinBox* spin, QWidget* parent, const QString& button_object_name,
                                     const QString& menu_object_name, const QString& tooltip,
                                     const std::vector<SpinPreset>& presets) {
  auto* button = new QToolButton(parent);
  button->setObjectName(button_object_name);
  button->setProperty("spinPresetsButton", true);
  button->setPopupMode(QToolButton::InstantPopup);
  button->setToolButtonStyle(Qt::ToolButtonIconOnly);
  button->setIcon(themed_field_icon(QStringLiteral("chevron-down")));
  button->setToolTip(tooltip);
  button->setAccessibleName(tooltip);
  auto* menu = new QMenu(button);
  menu->setObjectName(menu_object_name);
  for (const auto& preset : presets) {
    auto* action = menu->addAction(preset.text);
    action->setData(preset.value);
    action->setCheckable(true);
    const auto value = preset.value;
    QObject::connect(action, &QAction::triggered, spin, [spin, value] { spin->setValue(value); });
  }
  QObject::connect(menu, &QMenu::aboutToShow, spin, [spin, menu] {
    spin->interpretText();
    for (auto* action : menu->actions()) {
      action->setChecked(action->data().toInt() == spin->value());
    }
  });
  button->setMenu(menu);
  return button;
}

QToolButton* make_spin_presets_button(QDoubleSpinBox* spin, QWidget* parent, const QString& button_object_name,
                                     const QString& menu_object_name, const QString& tooltip,
                                     const std::vector<DoubleSpinPreset>& presets) {
  auto* button = new QToolButton(parent);
  button->setObjectName(button_object_name);
  button->setProperty("spinPresetsButton", true);
  button->setPopupMode(QToolButton::InstantPopup);
  button->setToolButtonStyle(Qt::ToolButtonIconOnly);
  button->setIcon(themed_field_icon(QStringLiteral("chevron-down")));
  button->setToolTip(tooltip);
  button->setAccessibleName(tooltip);
  auto* menu = new QMenu(button);
  menu->setObjectName(menu_object_name);
  // Compared at the field's own precision, so 0.1 matches a field showing 0.10.
  const auto steps = [spin](double value) { return std::llround(value * std::pow(10.0, spin->decimals())); };
  for (const auto& preset : presets) {
    auto* action = menu->addAction(preset.text);
    action->setData(preset.value);
    action->setCheckable(true);
    const auto value = preset.value;
    QObject::connect(action, &QAction::triggered, spin, [spin, value] { spin->setValue(value); });
  }
  QObject::connect(menu, &QMenu::aboutToShow, spin, [spin, menu, steps] {
    spin->interpretText();
    for (auto* action : menu->actions()) {
      action->setChecked(steps(action->data().toDouble()) == steps(spin->value()));
    }
  });
  button->setMenu(menu);
  return button;
}

QToolButton* make_link_toggle_button(QWidget* parent, const QString& object_name, const QString& tooltip) {
  auto* button = new QToolButton(parent);
  button->setObjectName(object_name);
  button->setProperty("linkToggleButton", true);
  button->setCheckable(true);
  button->setIcon(simple_icon(QStringLiteral("link")));
  button->setIconSize(QSize(18, 18));
  button->setToolTip(tooltip);
  button->setAccessibleName(tooltip);
  button->setFixedSize(kLinkToggleButtonSize, kLinkToggleButtonSize);
  return button;
}

ThemedQss link_toggle_button_style() {
  // The widths and heights are the content box: QStyleSheetStyle adds the border to them and
  // makes the sum the button's real minimum and maximum size, over any setFixedSize. Left to
  // the app sheet's QToolButton rule the button is a 34 px box with no frame.
  return ThemedQss(QStringLiteral(R"(
    QToolButton[linkToggleButton="true"] {
      background: @dlg_button_bg;
      border: 1px solid @dlg_button_border;
      border-radius: 4px;
      padding: 0;
      min-width: @@INNER@@px;
      max-width: @@INNER@@px;
      min-height: @@INNER@@px;
      max-height: @@INNER@@px;
    }
    QToolButton[linkToggleButton="true"]:checked {
      border-color: @dlg_focus_border;
      background: @dlg_anchor_active_bg;
    }
  )").replace(QStringLiteral("@@INNER@@"), QString::number(kLinkToggleButtonSize - 2)));
}

ThemedQss spin_presets_button_style() {
  return ThemedQss(QStringLiteral(R"(
    QToolButton[spinPresetsButton="true"] {
      background: @field_bg;
      border: 1px solid @field_inset_border;
      border-top-color: @field_bevel_top;
      border-radius: 0;
      padding: 0;
      min-width: 16px;
      max-width: 16px;
      min-height: 24px;
    }
    QToolButton[spinPresetsButton="true"]:hover {
      border-color: @button_hover_border;
    }
    /* The application sheet's keyboard focus mark, restated: this sheet outranks it. */
    QToolButton[spinPresetsButton="true"][keyboardFocus="true"]:focus {
      border-color: @dlg_focus_ring;
    }
    QToolButton[spinPresetsButton="true"]:disabled {
      background: @spinbox_disabled_bg;
    }
    QToolButton[spinPresetsButton="true"]::menu-indicator {
      image: none;
      width: 0;
    }
  )"));
}

namespace {

// What equalize_dialog_button_widths last gave a button, and the minimum width the button had
// of its own before that (from its dialog or a style rule), which a later pass keeps.
inline constexpr char kEqualizedButtonWidthProperty[] = "patchy.equalizedButtonWidth";
inline constexpr char kButtonOwnMinimumWidthProperty[] = "patchy.buttonOwnMinimumWidth";

// The buttons that answer a dialog: OK, Cancel, Yes, No, Apply, Discard, Close and any custom
// label in one of their roles (Export, Print, Use Gradient).
[[nodiscard]] bool dialog_button_answers(QDialogButtonBox::ButtonRole role) {
  switch (role) {
    case QDialogButtonBox::AcceptRole:
    case QDialogButtonBox::RejectRole:
    case QDialogButtonBox::YesRole:
    case QDialogButtonBox::NoRole:
    case QDialogButtonBox::ApplyRole:
    case QDialogButtonBox::DestructiveRole:
      return true;
    default:
      return false;
  }
}

[[nodiscard]] int button_own_minimum_width(const QAbstractButton& button) {
  const auto applied = button.property(kEqualizedButtonWidthProperty);
  if (applied.isValid() && applied.toInt() == button.minimumWidth()) {
    return button.property(kButtonOwnMinimumWidthProperty).toInt();
  }
  return button.minimumWidth();  // never equalized, or set again since by its dialog or a style rule
}

// A button its dialog gave one width, or one that is not in the row at all.
[[nodiscard]] bool button_keeps_its_width(const QAbstractButton& button) {
  return button.isHidden() || button.maximumWidth() < QWIDGETSIZE_MAX;
}

// Keeps every button row even without a call from its dialog (GitHub #773): a button box is
// equalized when it is polished (before its dialog takes its first size), when it shows, and
// whenever a button's text, font or style changes while it is open (a retranslation, the
// theme preview in Preferences), which reaches the box as a layout request.
class DialogButtonRowEqualizer : public QObject {
 public:
  static void ensure() {
    static auto* equalizer = new DialogButtonRowEqualizer(qApp);
    (void)equalizer;
  }

  bool eventFilter(QObject* watched, QEvent* event) override {
    switch (event->type()) {
      case QEvent::Polish:
      case QEvent::Show:
      case QEvent::LayoutRequest:
        if (!equalizing_) {
          if (auto* box = qobject_cast<QDialogButtonBox*>(watched); box != nullptr) {
            // Measuring polishes the buttons and setting a width asks for a layout pass:
            // neither may start a second pass on the same box.
            equalizing_ = true;
            equalize_dialog_button_widths(box);
            equalizing_ = false;
          }
        }
        break;
      default:
        break;
    }
    return false;
  }

 private:
  explicit DialogButtonRowEqualizer(QObject* parent) : QObject(parent) { qApp->installEventFilter(this); }

  bool equalizing_{false};
};

}  // namespace

void equalize_dialog_button_widths(QDialogButtonBox* buttons) {
  if (buttons == nullptr) {
    return;
  }
  const auto row = buttons->buttons();
  int answer_width = 0;
  for (auto* button : row) {
    if (button_keeps_its_width(*button) || !dialog_button_answers(buttons->buttonRole(button))) {
      continue;
    }
    answer_width = std::max({answer_width, button->sizeHint().width(), button_own_minimum_width(*button)});
  }
  if (answer_width <= 0) {
    return;
  }
  for (auto* button : row) {
    if (button_keeps_its_width(*button)) {
      continue;
    }
    const auto own_minimum = button_own_minimum_width(*button);
    // A button whose label needs more than the answers' width gets no minimum from here: an
    // explicit minimum below its size hint would let a tight layout squeeze it under its text
    // (a QMessageBox sizes itself from minimum sizes).
    const auto width =
        button->sizeHint().width() > answer_width ? own_minimum : std::max(answer_width, own_minimum);
    if (button->minimumWidth() == width && button->property(kEqualizedButtonWidthProperty).toInt() == width) {
      continue;  // nothing changed: no property event, no new layout request
    }
    button->setProperty(kButtonOwnMinimumWidthProperty, own_minimum);
    button->setProperty(kEqualizedButtonWidthProperty, width);
    button->setMinimumWidth(width);
  }
}

void equalize_dialog_button_rows(QWidget& dialog) {
  ensure_dialog_button_rows_stay_even();
  for (auto* box : dialog.findChildren<QDialogButtonBox*>()) {
    equalize_dialog_button_widths(box);
  }
}

void ensure_dialog_button_rows_stay_even() {
  if (qApp != nullptr) {
    DialogButtonRowEqualizer::ensure();
  }
}

void equalize_button_widths(std::initializer_list<QAbstractButton*> buttons) {
  int widest = 0;
  for (const auto* button : buttons) {
    if (button != nullptr) {
      widest = std::max(widest, button->sizeHint().width());
    }
  }
  for (auto* button : buttons) {
    if (button != nullptr) {
      button->setMinimumWidth(widest);
    }
  }
}

void configure_compact_symbol_button(QPushButton* button) {
  if (button == nullptr) {
    return;
  }
  button->setProperty("compactSymbolButton", true);
  button->style()->unpolish(button);
  button->style()->polish(button);

  const auto symbol = button->text().trimmed();
  if (symbol == QStringLiteral("+") || symbol == QStringLiteral("-")) {
    button->setText(QString());
    button->setIcon(compact_symbol_icon(symbol));
    button->setIconSize(QSize(16, 16));
  }
  button->setFixedSize(22, 22);
  button->update();
}

namespace {

ThemedQss spin_step_button_style() {
  return ThemedQss(QStringLiteral(R"(
    QPushButton {
      background: @button_bg;
      border: 1px solid @field_inset_border;
      border-top-color: @field_bevel_top;
      border-radius: 2px;
      padding: 0;
    }
    QPushButton:hover { background: @button_hover_bg; border-color: @button_hover_border; }
    QPushButton:pressed { background: @accent_pressed_bg; border-color: @accent_border_bright; }
    QPushButton:disabled { background: @spin_button_disabled_bg; border-top-color: @spin_button_disabled_bevel; }
    /* The application sheet's keyboard focus mark, restated: this sheet outranks it. */
    QPushButton[keyboardFocus="true"]:focus { border-color: @dlg_focus_ring; }
  )"));
}

}  // namespace

void SpinStepButtons::sync(const QSpinBox& spin) const {
  decrease->setEnabled(spin.value() > spin.minimum());
  increase->setEnabled(spin.value() < spin.maximum());
}

void SpinStepButtons::sync(const QDoubleSpinBox& spin) const {
  decrease->setEnabled(spin.value() > spin.minimum());
  increase->setEnabled(spin.value() < spin.maximum());
}

namespace {

template <typename Spin, typename Value>
SpinStepButtons add_spin_step_buttons_impl(Spin* spin, QBoxLayout* layout, const QString& field_name) {
  // A translated right-to-left label ends in a direction isolate, not in its colon: take the
  // colon off the bare text and isolate what is left for the button names that show it.
  auto name = without_direction_isolates(field_name).trimmed();
  if (name.endsWith(QLatin1Char(':'))) {
    name.chop(1);
  }
  name = isolate_rtl_text(name.trimmed());
  const auto step_style = spin_step_button_style();
  const auto make_button = [&](const QString& symbol, const QString& suffix, const QString& accessible) {
    auto* button = new QPushButton(symbol, layout->parentWidget());
    button->setObjectName(spin->objectName() + suffix);
    button->setAccessibleName(accessible);
    button->setToolTip(accessible);
    button->setAutoRepeat(true);
    configure_compact_symbol_button(button);
    set_themed_style(*button, step_style);
    layout->addWidget(button);
    return button;
  };

  SpinStepButtons buttons;
  buttons.decrease = make_button(QStringLiteral("-"), QStringLiteral("DecreaseButton"),
                                 QObject::tr("Decrease %1").arg(name));
  buttons.increase = make_button(QStringLiteral("+"), QStringLiteral("IncreaseButton"),
                                 QObject::tr("Increase %1").arg(name));
  QObject::connect(buttons.decrease, &QPushButton::clicked, spin, &QAbstractSpinBox::stepDown);
  QObject::connect(buttons.increase, &QPushButton::clicked, spin, &QAbstractSpinBox::stepUp);
  QObject::connect(spin, qOverload<Value>(&Spin::valueChanged), spin,
                   [buttons, spin](Value) { buttons.sync(*spin); });
  buttons.sync(*spin);
  return buttons;
}

}  // namespace

SpinStepButtons add_spin_step_buttons(QSpinBox* spin, QBoxLayout* layout, const QString& field_name) {
  return add_spin_step_buttons_impl<QSpinBox, int>(spin, layout, field_name);
}

SpinStepButtons add_spin_step_buttons(QDoubleSpinBox* spin, QBoxLayout* layout,
                                      const QString& field_name) {
  return add_spin_step_buttons_impl<QDoubleSpinBox, double>(spin, layout, field_name);
}

QWidget* wrap_spin_with_step_buttons(QAbstractSpinBox* spin, QWidget* parent,
                                     const QString& field_name) {
  auto* row = new QWidget(parent);
  auto* layout = new QHBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(2);
  layout->addWidget(spin, 1);
  if (auto* integer = qobject_cast<QSpinBox*>(spin); integer != nullptr) {
    add_spin_step_buttons(integer, layout, field_name);
  } else if (auto* real = qobject_cast<QDoubleSpinBox*>(spin); real != nullptr) {
    add_spin_step_buttons(real, layout, field_name);
  }
  return row;
}

namespace {

constexpr auto kWheelScrollGuardInstalledProperty = "patchy.wheelScrollGuardInstalled";

// Never a QScrollBar: a scroll area hands its own wheel events to its scroll bars, so
// bouncing those back to the parent would loop.
bool is_wheel_adjusted_control(const QWidget* widget) {
  if (qobject_cast<const QScrollBar*>(widget) != nullptr) {
    return false;
  }
  return qobject_cast<const QComboBox*>(widget) != nullptr || qobject_cast<const QAbstractSpinBox*>(widget) != nullptr ||
         qobject_cast<const QAbstractSlider*>(widget) != nullptr;
}

// An application-level filter rather than one per control: controls a dialog creates after
// the guard is installed (the Preferences Hotkeys panel is built on first visit) are covered.
class WheelScrollGuard final : public QObject {
public:
  explicit WheelScrollGuard(QWidget& root) : QObject(&root), root_(root) {}

  // True for a combo box, spin box or slider that sits inside a scroll area under the root.
  [[nodiscard]] bool guards(const QWidget* widget) const {
    if (widget == nullptr || !is_wheel_adjusted_control(widget) || !root_.isAncestorOf(widget)) {
      return false;
    }
    for (auto* parent = widget->parentWidget(); parent != nullptr && parent != &root_;
         parent = parent->parentWidget()) {
      if (qobject_cast<const QAbstractScrollArea*>(parent) != nullptr) {
        return true;
      }
    }
    return false;
  }

  // Qt gives a WheelFocus widget the focus before it delivers the wheel, which would make
  // every wheel over a control count as a wheel on the focused one.
  static void drop_wheel_focus(QWidget* widget) {
    if (widget->focusPolicy() == Qt::WheelFocus) {
      widget->setFocusPolicy(Qt::StrongFocus);
    }
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() != QEvent::Wheel && event->type() != QEvent::Polish) {
      return false;
    }
    auto* widget = qobject_cast<QWidget*>(watched);
    if (!guards(widget)) {
      return false;
    }
    if (event->type() == QEvent::Polish) {
      drop_wheel_focus(widget);
      return false;
    }
    if (widget->hasFocus()) {
      return false;
    }
    // Ignored and filtered: QApplication offers the wheel to the parent next, which
    // reaches the enclosing scroll area.
    event->ignore();
    return true;
  }

private:
  QWidget& root_;
};

}  // namespace

void install_wheel_scroll_guard(QWidget& root) {
  if (root.property(kWheelScrollGuardInstalledProperty).toBool()) {
    return;
  }
  root.setProperty(kWheelScrollGuardInstalledProperty, true);
  auto* guard = new WheelScrollGuard(root);
  for (auto* widget : root.findChildren<QWidget*>()) {
    if (guard->guards(widget)) {
      WheelScrollGuard::drop_wheel_focus(widget);
    }
  }
  qApp->installEventFilter(guard);
}

VisibleSizeGrip::VisibleSizeGrip(QWidget* parent) : QSizeGrip(parent) {
  setFixedSize(16, 16);
}

void VisibleSizeGrip::paintEvent(QPaintEvent* /*event*/) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(theme().resize_grip_ink, 1.6));
  for (int line = 0; line < 3; ++line) {
    const auto offset = 3.0 + line * 4.0;
    painter.drawLine(QPointF(width() - 2.0, height() - 2.0 - offset),
                     QPointF(width() - 2.0 - offset, height() - 2.0));
  }
}

namespace {

// The style elements of a check box or a radio button.
struct ToggleElements {
  QStyle::ControlElement control;
  QStyle::SubElement contents;
  QStyle::SubElement click;
};
constexpr ToggleElements kCheckBoxElements{QStyle::CE_CheckBox, QStyle::SE_CheckBoxContents,
                                           QStyle::SE_CheckBoxClickRect};
constexpr ToggleElements kRadioButtonElements{QStyle::CE_RadioButton, QStyle::SE_RadioButtonContents,
                                              QStyle::SE_RadioButtonClickRect};

// What WrappingCheckBox and WrappingRadioButton measure and paint with.
struct WrappingToggleParts {
  const QAbstractButton& button;
  QStyleOptionButton option;  // the button's own, text included
  ToggleElements elements;
  // The base class's one-line height (the subclasses keep its sizeHint).
  int line_height = button.sizeHint().height();
};

constexpr int kWrappingToggleTextFlags = Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap | Qt::TextShowMnemonic;

// Where the text goes when the button is `width` wide: right of the indicator, its first
// line centered on the indicator the way the style places a single line.
QRect wrapping_toggle_text_rect(const WrappingToggleParts& parts, int width) {
  auto option = parts.option;
  option.rect = QRect(0, 0, std::max(width, 1), parts.line_height);
  const auto contents = parts.button.style()->subElementRect(parts.elements.contents, &option, &parts.button);
  const int top = std::max(0, (parts.line_height - parts.button.fontMetrics().height()) / 2);
  return {contents.left(), top, std::max(1, width - contents.left()), QWIDGETSIZE_MAX / 2};
}

QRect wrapping_toggle_text_bounds(const WrappingToggleParts& parts, int width) {
  return parts.button.fontMetrics().boundingRect(wrapping_toggle_text_rect(parts, width), kWrappingToggleTextFlags,
                                                 parts.button.text());
}

QSize wrapping_toggle_minimum_size(const WrappingToggleParts& parts) {
  const auto one_line = parts.button.sizeHint();
  const int text_left = wrapping_toggle_text_rect(parts, one_line.width()).left();
  const int text_width = std::max(0, one_line.width() - text_left);
  return {text_left + std::min(text_width, kWrappingToggleMinimumTextWidth), one_line.height()};
}

int wrapping_toggle_height_for_width(const WrappingToggleParts& parts, int width) {
  const auto bounds = wrapping_toggle_text_bounds(parts, width);
  return std::max(parts.line_height, bounds.bottom() + 1 + bounds.top());
}

bool wrapping_toggle_hit(const WrappingToggleParts& parts, const QPoint& pos) {
  auto option = parts.option;
  option.text.clear();
  option.rect.setHeight(parts.line_height);
  const auto indicator = parts.button.style()->subElementRect(parts.elements.click, &option, &parts.button);
  return indicator.united(wrapping_toggle_text_bounds(parts, parts.button.width())).contains(pos);
}

void paint_wrapping_toggle(QWidget& widget, const WrappingToggleParts& parts) {
  QStylePainter painter(&widget);
  // The style draws the indicator (and its focus frame) beside the first line; the text
  // is drawn here, wrapped to the width.
  auto option = parts.option;
  option.text.clear();
  option.rect.setHeight(parts.line_height);
  painter.drawControl(parts.elements.control, option);
  painter.drawItemText(wrapping_toggle_text_rect(parts, widget.width()), kWrappingToggleTextFlags, option.palette,
                       widget.isEnabled(), parts.option.text, QPalette::WindowText);
}

// Vertically Preferred, not the base's Fixed: a fixed policy caps the height at one line.
QSizePolicy wrapping_toggle_size_policy() {
  QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  policy.setHeightForWidth(true);
  return policy;
}

}  // namespace

WrappingCheckBox::WrappingCheckBox(const QString& text, QWidget* parent) : QCheckBox(text, parent) {
  setSizePolicy(wrapping_toggle_size_policy());
}

QStyleOptionButton WrappingCheckBox::style_option() const {
  QStyleOptionButton option;
  initStyleOption(&option);
  return option;
}

QSize WrappingCheckBox::minimumSizeHint() const {
  return wrapping_toggle_minimum_size({*this, style_option(), kCheckBoxElements});
}

bool WrappingCheckBox::hasHeightForWidth() const {
  return true;
}

int WrappingCheckBox::heightForWidth(int width) const {
  return wrapping_toggle_height_for_width({*this, style_option(), kCheckBoxElements}, width);
}

bool WrappingCheckBox::hitButton(const QPoint& pos) const {
  return wrapping_toggle_hit({*this, style_option(), kCheckBoxElements}, pos);
}

void WrappingCheckBox::paintEvent(QPaintEvent* /*event*/) {
  paint_wrapping_toggle(*this, {*this, style_option(), kCheckBoxElements});
}

WrappingRadioButton::WrappingRadioButton(const QString& text, QWidget* parent) : QRadioButton(text, parent) {
  setSizePolicy(wrapping_toggle_size_policy());
}

QStyleOptionButton WrappingRadioButton::style_option() const {
  QStyleOptionButton option;
  initStyleOption(&option);
  return option;
}

QSize WrappingRadioButton::minimumSizeHint() const {
  return wrapping_toggle_minimum_size({*this, style_option(), kRadioButtonElements});
}

bool WrappingRadioButton::hasHeightForWidth() const {
  return true;
}

int WrappingRadioButton::heightForWidth(int width) const {
  return wrapping_toggle_height_for_width({*this, style_option(), kRadioButtonElements}, width);
}

bool WrappingRadioButton::hitButton(const QPoint& pos) const {
  return wrapping_toggle_hit({*this, style_option(), kRadioButtonElements}, pos);
}

void WrappingRadioButton::paintEvent(QPaintEvent* /*event*/) {
  paint_wrapping_toggle(*this, {*this, style_option(), kRadioButtonElements});
}

QVBoxLayout* install_dark_dialog_chrome(QDialog& dialog, QVBoxLayout* root, const QString& title,
                                        DialogChromeCloseMode close_mode) {
  dialog.setWindowTitle(title);
  dialog.setWindowFlag(Qt::FramelessWindowHint, true);
  apply_frameless_window_effects_on_show(dialog, WindowCornerRadius::Standard);
  append_themed_style(dialog, dialog_chrome_style());
  // Inset by the outline width, not zero: QSS draws the QDialog border under
  // child widgets, so a full-bleed title bar would cover the outline. That
  // outline is the only edge a floating dialog has where no window-manager
  // shadow exists (Linux, wasm; frameless_window_edge_width), and in Light the
  // title bar shares @title_bar_bg with the chrome behind it.
  const int edge = frameless_window_edge_width();
  root->setContentsMargins(edge, edge, edge, edge);
  root->setSpacing(0);

  auto* title_bar = new QWidget(&dialog);
  title_bar->setObjectName(QStringLiteral("dialogChromeTitleBar"));
  title_bar->setFixedHeight(34);
  title_bar->installEventFilter(new DialogChromeDragFilter(dialog, title_bar));
  coalesce_widget_drag_moves(*title_bar);
  auto* title_layout = new QHBoxLayout(title_bar);
  title_layout->setContentsMargins(9, 0, 0, 0);
  title_layout->setSpacing(8);

  auto* badge = new QLabel(title_bar);
  badge->setObjectName(QStringLiteral("dialogChromePatchyBadge"));
  badge->setAlignment(Qt::AlignCenter);
  badge->setFixedSize(18, 18);
  badge->setPixmap(patchy_app_icon().pixmap(18, 18));
  title_layout->addWidget(badge);

  auto* label = new QLabel(title, title_bar);
  label->setObjectName(QStringLiteral("dialogChromeTitleLabel"));
  title_layout->addWidget(label, 1);

  auto* close = new QToolButton(title_bar);
  close->setObjectName(QStringLiteral("dialogChromeCloseButton"));
  close->setAutoRaise(false);
  close->setFocusPolicy(Qt::NoFocus);
  close->setIcon(dialog_close_icon());
  close->setIconSize(QSize(16, 16));
  const bool accept_on_close = close_mode == DialogChromeCloseMode::Accept;
  close->setToolTip(accept_on_close ? QObject::tr("Apply and Close") : QObject::tr("Close"));
  close->setFixedSize(46, 34);
  title_layout->addWidget(close);
  QObject::connect(close, &QToolButton::clicked, &dialog, accept_on_close ? &QDialog::accept : &QDialog::reject);

  auto* content = new QWidget(&dialog);
  content->setObjectName(QStringLiteral("dialogChromeContent"));
  auto* content_layout = new QVBoxLayout(content);
  content_layout->setContentsMargins(12, 12, 12, 12);
  content_layout->setSpacing(8);

  root->addWidget(title_bar);
  root->addWidget(content, 1);
  return content_layout;
}

void set_dialog_position_memory_id(QDialog& dialog, const QString& id) {
  dialog.setProperty(kDialogPositionMemoryIdProperty, id);
}

void mark_dialog_always_centered(QDialog& dialog) {
  dialog.setProperty(kDialogAlwaysCenteredProperty, true);
}

QPoint keep_dialog_position_on_screen(const QDialog& dialog, QPoint position) {
  return clamped_dialog_position(dialog, position);
}

void remember_dialog_position(QDialog& dialog) {
  if (dialog.property(kDialogPositionMemoryInstalledProperty).toBool()) {
    return;
  }

  // A progress dialog is a transient status window ("Opening x..."): it has to
  // appear where the user is looking, so it is centered on its owner every
  // time and never records a position. A spot remembered from an earlier
  // window layout put it far from the main window (Seth, September 2026).
  // Message boxes (the save prompt, every question) and dialogs marked with
  // mark_dialog_always_centered (About) follow the same rule (Seth, October
  // 2026). Any position an older build saved under their names is dropped here.
  const bool remember_position = qobject_cast<QProgressDialog*>(&dialog) == nullptr &&
                                 qobject_cast<QMessageBox*>(&dialog) == nullptr &&
                                 !dialog.property(kDialogAlwaysCenteredProperty).toBool();
  if (!remember_position) {
    clear_dialog_position(dialog);
  }

  const auto had_remembered_position = remember_position && has_remembered_dialog_position(dialog);
  place_dialog(dialog, remember_position);
  dialog.installEventFilter(new DialogPositionMemoryFilter(dialog, remember_position, had_remembered_position));
  dialog.setProperty(kDialogPositionMemoryInstalledProperty, true);
}

namespace {

// The preferred height, not the minimum: at the minimum spin boxes lose their bottom
// pixels. A text change (LayoutRequest) or a narrower window (Resize) re-fits the height.
class WrappedTextDialogHeightGuard final : public QObject {
public:
  explicit WrappedTextDialogHeightGuard(QDialog& dialog) : QObject(&dialog), dialog_(dialog) {
    dialog.installEventFilter(this);
  }

  void fit() {
    auto* layout = dialog_.layout();
    if (layout == nullptr || !layout->hasHeightForWidth()) {
      return;
    }
    const int needed = layout->totalHeightForWidth(dialog_.width());
    if (needed <= 0) {
      return;
    }
    if (dialog_.minimumHeight() != needed) {
      dialog_.setMinimumHeight(needed);
    }
    if (dialog_.height() < needed) {
      dialog_.resize(dialog_.width(), needed);
    }
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == &dialog_ && (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Resize)) {
      fit();
    }
    return false;
  }

private:
  QDialog& dialog_;
};

}  // namespace

namespace {

QString progress_title_text(const QString& title_format, const QString& name) {
  return name.isEmpty() ? title_format : title_format.arg(name);
}

// A title bar's font is the platform's, not the dialog's: Qt exposes it only as the MDI
// title font, so the dialog font a size larger stands in where that is the smaller one.
std::vector<QFont> progress_title_fonts(const QWidget& dialog) {
  auto larger = dialog.font();
  scale_font_size(larger, 1.15);
  return {QApplication::font("QMdiSubWindowTitleBar"), larger};
}

}  // namespace

int progress_dialog_title_reserved_width(const QWidget& dialog) {
  // KDE's default title bar holds the app icon, keep-above, minimize, maximize and close;
  // 200 px covers them at 100% (logical pixels scale with the display).
  constexpr int kMinimumReserve = 200;
  const int title_bar_height = dialog.style()->pixelMetric(QStyle::PM_TitleBarHeight, nullptr, &dialog);
  return std::max(kMinimumReserve, 6 * title_bar_height);
}

int progress_dialog_title_text_width(const QWidget& dialog, const QString& text) {
  int width = 0;
  for (const auto& font : progress_title_fonts(dialog)) {
    width = std::max(width, QFontMetrics(font).horizontalAdvance(text));
  }
  return width;
}

int progress_dialog_title_width_cap(const QWidget& dialog) {
  auto* screen = dialog.screen();
  if (screen == nullptr) {
    screen = QGuiApplication::primaryScreen();
  }
  const int screen_cap = screen != nullptr ? screen->availableGeometry().width() * 3 / 5 : kProgressTitleMaximumWidth;
  // A dialog its label already made wider lends the title that width too.
  return std::max({200, std::min(kProgressTitleMaximumWidth, screen_cap), dialog.sizeHint().width()});
}

ProgressDialogTitleFit fit_progress_dialog_title(const QWidget& dialog, const QString& title_format,
                                                 const QString& name) {
  const int reserve = progress_dialog_title_reserved_width(dialog);
  const int cap = progress_dialog_title_width_cap(dialog);
  const auto full_title = progress_title_text(title_format, name);
  const int full_width = progress_dialog_title_text_width(dialog, full_title) + reserve;
  if (full_width <= cap || name.isEmpty()) {
    return {full_title, std::min(full_width, cap)};
  }
  // Elide in the font that draws widest, so every candidate title font fits.
  QFont widest;
  int widest_width = -1;
  for (const auto& font : progress_title_fonts(dialog)) {
    const int width = QFontMetrics(font).horizontalAdvance(full_title);
    if (width > widest_width) {
      widest_width = width;
      widest = font;
    }
  }
  const QFontMetrics metrics(widest);
  const int words_width = metrics.horizontalAdvance(title_format.arg(QString()));
  const int name_width = std::max(metrics.averageCharWidth() * 8, cap - reserve - words_width);
  return {title_format.arg(metrics.elidedText(name, Qt::ElideMiddle, name_width)), cap};
}

void set_progress_dialog_title(QDialog& dialog, const QString& title_format, const QString& name) {
  const auto fit = fit_progress_dialog_title(dialog, title_format, name);
  dialog.setWindowTitle(fit.title);
  if (fit.minimum_width > dialog.minimumWidth()) {
    dialog.setMinimumWidth(fit.minimum_width);
  }
}

void keep_dialog_tall_enough_for_wrapped_text(QDialog& dialog) {
  new WrappedTextDialogHeightGuard(dialog);
}

namespace {

const QString kHeldWindowSizeName = QStringLiteral("patchyHeldWindowSize");

// See resize_window_and_hold in dialog_utils.hpp.
class HeldWindowSize final : public QObject {
public:
  HeldWindowSize(QWidget& window, QSize from, QSize to) : QObject(&window), window_(window), from_(from), to_(to) {
    setObjectName(kHeldWindowSizeName);
    window.installEventFilter(this);
    QTimer::singleShot(kHeldWindowSizeMs, this, [this] { deleteLater(); });
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == &window_ && event->type() == QEvent::Resize && !answering_ && attempts_ > 0 &&
        static_cast<QResizeEvent*>(event)->size() == from_) {
      --attempts_;
      answering_ = true;
      // One turn later: Qt is in the middle of taking the configure that brought the old size.
      QTimer::singleShot(0, this, [this] {
        answering_ = false;
        if (window_.isVisible() && window_.size() == from_) {
          window_.resize(to_);
        }
      });
    }
    return false;
  }

private:
  QWidget& window_;
  const QSize from_;
  const QSize to_;
  int attempts_{kHeldWindowSizeAttempts};
  bool answering_{false};
};

}  // namespace

void resize_window_and_hold(QWidget& window, const QSize& size, const QSize& stale) {
  // One hold a window: an earlier one would take this resize back.
  for (auto* held : window.findChildren<QObject*>(kHeldWindowSizeName, Qt::FindDirectChildrenOnly)) {
    delete held;
  }
  const QSize from = stale.isValid() ? stale : window.size();
  window.resize(size);
  // What the window's own limits made of it.
  const QSize to = window.size();
  if (window.isVisible() && to != from) {
    new HeldWindowSize(window, from, to);
  }
}

static bool unattended_dialog(const QWidget& dialog) {
  for (auto* owner = dialog.parentWidget(); owner != nullptr; owner = owner->parentWidget()) {
    if (auto* window = qobject_cast<MainWindow*>(owner); window != nullptr) {
      // These dialogs inspect application state. The automation activity guard
      // checks commands that apply editing settings; opening the dialog is safe.
      const auto name = dialog.objectName();
      if (window->isVisible() && !qEnvironmentVariableIsSet("PATCHY_HEADLESS") &&
          (name == QStringLiteral("patchyPreferencesDialog") || name == QStringLiteral("patchySplashScreen") ||
           name == QStringLiteral("aiSetupDialog"))) return false;
      return window->unattended_automation();
    }
  }
  return false;
}

namespace {

// See ensure_slider_drag_coalescing in dialog_utils.hpp. Mirrors the canvas's
// drag-move coalescing (docs/interactive-previews.md, "Drag move coalescing").
class SliderDragCoalescer final : public QObject {
 public:
  static SliderDragCoalescer& instance() {
    static auto* coalescer = new SliderDragCoalescer(qApp);
    return *coalescer;
  }

  bool all_moves{false};
  int coalesced{0};

  // defer_widget_drag_move and flush_widget_drag_move: the same record and flush for a widget
  // whose moves another event filter consumes before this one sees them.
  bool defer_from_filter(QWidget& widget, const QMouseEvent& event) {
    filter_widget_ = &widget;
    return defer_move(&widget, event, true);
  }
  void flush_from_filter() {
    if (!replaying_) {
      flush();
    }
  }

  bool eventFilter(QObject* watched, QEvent* event) override {
    switch (event->type()) {
      case QEvent::MouseMove:
        return defer_move(watched, *static_cast<QMouseEvent*>(event));
      case QEvent::MouseButtonPress:
      case QEvent::MouseButtonRelease:
      case QEvent::MouseButtonDblClick:
      case QEvent::ShortcutOverride:
      case QEvent::KeyPress:
      case QEvent::KeyRelease:
      case QEvent::Wheel:
        // The release (or a key, or the wheel) acts where the pointer really is. A scrub's
        // recorded move is flushed here too (ScrubGesture).
        if (!replaying_) {
          flush();
          if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease) {
            filter_widget_ = nullptr;  // that drag is over: the widget's next one may be its own
          }
        }
        flush_pending_scrub_move();
        return false;
      default:
        return false;
    }
  }

 private:
  explicit SliderDragCoalescer(QObject* parent) : QObject(parent) { qApp->installEventFilter(this); }

  // A pressed slider, a splitter handle (it lays out both sides per move), or a widget that
  // opted in (coalesce_widget_drag_moves, or the filter that calls defer_widget_drag_move for
  // it) while a button is held: the drags whose moves this filter coalesces.
  [[nodiscard]] bool dragging(const QWidget* widget, Qt::MouseButtons buttons) const {
    if (widget == nullptr) {
      return false;
    }
    if (const auto* slider = qobject_cast<const QAbstractSlider*>(widget); slider != nullptr) {
      return slider->isSliderDown();
    }
    return buttons != Qt::NoButton &&
           (widget == filter_widget_ || widget->property(kCoalesceDragMovesProperty).toBool() ||
            qobject_cast<const QSplitterHandle*>(widget) != nullptr);
  }

  bool defer_move(QObject* watched, const QMouseEvent& event, bool from_filter = false) {
    if (replaying_ || (!event.spontaneous() && !all_moves)) {
      return false;
    }
    const QPointer<QWidget> widget = qobject_cast<QWidget*>(watched);
    if (widget.isNull() || (!from_filter && widget == filter_widget_)) {
      return false;  // the window's own delivery, or a drag its filter records (defer_widget_drag_move)
    }
    if (pending_ != nullptr && (pending_widget_ != widget || pending_->buttons() != event.buttons() ||
                                pending_->modifiers() != event.modifiers())) {
      // Another widget's move, or one with other buttons or keys held (their release or press
      // went to another window): the recorded one lands first, as what it was.
      flush();
      if (widget.isNull()) {
        return true;
      }
    }
    if (!dragging(widget, event.buttons())) {
      return false;
    }
    if (!pass_active_) {
      begin_pass();  // the first move of this pass reaches the widget now
      return false;
    }
    pending_widget_ = widget;
    pending_.reset(static_cast<QMouseEvent*>(event.clone()));
    ++coalesced;
    return true;
  }

  void begin_pass() {
    // Queued behind the input already waiting, so it runs once that has been read.
    pass_active_ = true;
    QMetaObject::invokeMethod(this, [this] { end_pass(); }, Qt::QueuedConnection);
  }

  void end_pass() {
    pass_active_ = false;
    if (pending_ == nullptr) {
      return;
    }
    if (dragging(pending_widget_, pending_->buttons())) {
      begin_pass();  // moves that queue up behind this one coalesce into the next pass
    }
    flush();
  }

  void flush() {
    if (pending_ == nullptr) {
      return;
    }
    auto event = std::move(pending_);
    const QPointer<QWidget> widget = pending_widget_;
    pending_widget_ = nullptr;
    if (!dragging(widget, event->buttons())) {
      return;  // the drag ended before the move ran
    }
    replaying_ = true;
    QCoreApplication::sendEvent(widget, event.get());
    replaying_ = false;
  }

  bool pass_active_{false};
  bool replaying_{false};
  QPointer<QWidget> pending_widget_;
  QPointer<QWidget> filter_widget_;  // the last widget defer_widget_drag_move recorded for
  std::unique_ptr<QMouseEvent> pending_;
};

}  // namespace

void ensure_slider_drag_coalescing() {
  if (qApp != nullptr) {
    (void)SliderDragCoalescer::instance();
  }
}

void coalesce_widget_drag_moves(QWidget& widget, bool on) {
  widget.setProperty(kCoalesceDragMovesProperty, on);
  ensure_slider_drag_coalescing();
}

bool defer_widget_drag_move(QWidget& widget, const QMouseEvent& event) {
  return qApp != nullptr && SliderDragCoalescer::instance().defer_from_filter(widget, event);
}

void flush_widget_drag_move() {
  if (qApp != nullptr) {
    SliderDragCoalescer::instance().flush_from_filter();
  }
}

void set_slider_drag_coalescing_all_moves_for_testing(bool all_moves) {
  SliderDragCoalescer::instance().all_moves = all_moves;
}

int slider_drag_moves_coalesced_for_testing() { return SliderDragCoalescer::instance().coalesced; }

void set_scrub_move_coalescing_for_testing(ScrubMoveCoalescing mode) { scrub_coalescing_state().mode = mode; }

int scrub_moves_coalesced_for_testing() { return scrub_coalescing_state().coalesced; }

void set_scrub_warp_destination_for_testing(QPoint* destination) {
  scrub_warp_destination_for_testing = destination;
}

namespace {

// Stamps the last move, resize or state change of the window wait_for_window_to_settle watches.
class WindowSettleWatcher final : public QObject {
public:
  // No parent: it lives on the waiter's stack, and the window may be destroyed during the wait.
  explicit WindowSettleWatcher(QWidget& window) {
    window.installEventFilter(this);
    quiet_.start();
  }

  [[nodiscard]] qint64 quiet_ms() const { return quiet_.elapsed(); }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    switch (event->type()) {
      case QEvent::Move:
      case QEvent::Resize:
      case QEvent::WindowStateChange:
        quiet_.restart();
        break;
      default:
        break;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  QElapsedTimer quiet_;
};

// A maximized or full-screen window still far smaller than its screen: the window system has
// not applied the state yet. The margins leave room for a native title bar and for panels a
// Wayland screen does not report.
bool window_zoom_pending(const QWidget& window) {
  if ((window.windowState() & (Qt::WindowMaximized | Qt::WindowFullScreen)) == 0) {
    return false;
  }
  const auto* screen = window.screen();
  if (screen == nullptr) {
    return false;
  }
  const QSize available = screen->availableGeometry().size();
  return window.width() * 10 < available.width() * 9 || window.height() * 10 < available.height() * 8;
}

}  // namespace

bool wait_for_window_to_settle(QWidget& widget, int limit_ms) {
  auto* window = widget.window();
  if (window == nullptr || !window->isVisible() || window->windowHandle() == nullptr) {
    return window != nullptr && window->isVisible();
  }
  const QPointer<QWidget> guard(window);
  WindowSettleWatcher watcher(*window);
  QElapsedTimer total;
  total.start();
  QEventLoop loop;
  QTimer poll;
  poll.setInterval(10);
  QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
    if (guard.isNull() || !guard->isVisible() || total.elapsed() >= limit_ms) {
      loop.quit();
      return;
    }
    const auto* handle = guard->windowHandle();
    if (handle != nullptr && handle->isExposed() && watcher.quiet_ms() >= kWindowSettleQuietMs &&
        !window_zoom_pending(*guard)) {
      loop.quit();
    }
  });
  poll.start();
  // Input stays queued: nothing the user does may reach the window between its first show
  // and the dialog this wait is for.
  loop.exec(QEventLoop::ExcludeUserInputEvents);
  return !guard.isNull() && guard->isVisible();
}

int exec_dialog(QDialog& dialog) {
  if (unattended_dialog(dialog)) {
    return QDialog::Rejected;
  }
  equalize_dialog_button_rows(dialog);  // before the dialog is placed: it changes the row's width
  remember_dialog_position(dialog);
  install_scrub_labels_in(&dialog);
  ensure_slider_drag_coalescing();
#ifdef Q_OS_WASM
  // The guards watch app-wide events; make sure they exist before the first
  // modal ever shows (run_non_modal_dialog installs them too, but a modal can
  // come first, e.g. New Document straight from the start panel).
  ensure_wasm_dialog_guards();
#endif
  return dialog.exec();
}

#ifdef Q_OS_WASM
namespace {

// Qt's wasm compositor raises whichever window is clicked, and (through Qt
// 6.10 at least) does not re-raise a window's transient children with it, so
// a canvas click buried every open non-modal dialog behind the fullscreen
// main window with no window manager to recover it. Mirror the macOS
// child-window anchor at the application level: watch presses and window
// activation app-wide, and when a window that hosts registered dialogs comes
// forward, restack its visible dialogs above it one event-loop turn later
// (after the compositor's own raise has happened).
class WasmDialogRaiser : public QObject {
 public:
  static WasmDialogRaiser& instance() {
    static auto* raiser = new WasmDialogRaiser(qApp);
    return *raiser;
  }

  void watch(QDialog& dialog) {
    dialogs_.removeAll(nullptr);
    if (!dialogs_.contains(&dialog)) {
      dialogs_.append(&dialog);
    }
  }

  bool eventFilter(QObject* watched, QEvent* event) override {
    // A modal window that blocks another window must end up above everything
    // it blocks, but the compositor inserts it directly above its transient
    // parent (usually the bottom-most main window), and the stack's
    // insertion-time activation runs at platform-window creation - before Qt
    // registers the modal block - so it re-activates whichever sibling was
    // already on top instead of redirecting to the modal. A script options
    // dialog opened while the Script Manager sat above the main window
    // therefore showed up *underneath* it: invisible yet application-modal,
    // every click in the app silently swallowed, with the script parked
    // forever in the dialog's nested event loop (the 2026-07 Export All
    // Layers wasm freeze). WindowBlocked is the signature of exactly that
    // moment, and it also fires for Qt's own static dialogs (getColor,
    // getText, getExistingDirectory) that no Patchy-side show path can reach,
    // so raise the active modal one turn later, after the compositor's
    // insertion and Qt's modal bookkeeping have both settled.
    if (event->type() == QEvent::WindowBlocked) {
      schedule_modal_raise();
      return false;
    }
    if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::WindowActivate) {
      return false;
    }
    auto* widget = qobject_cast<QWidget*>(watched);
    if (widget == nullptr) {
      return false;
    }
    QWidget* window = widget->window();
    if (!hosts_registered_dialog(window)) {
      return false;
    }
    QTimer::singleShot(0, this, [this, window = QPointer<QWidget>(window)] {
      if (window == nullptr) {
        return;
      }
      // Raising a dialog can bury its own child dialogs in turn, so walk the
      // parent-window chain breadth-first (dialog stacks are shallow).
      QList<QWidget*> hosts{window.data()};
      for (int i = 0; i < hosts.size() && i < 8; ++i) {
        for (const auto& dialog : dialogs_) {
          if (dialog != nullptr && dialog->isVisible() && dialog->window() != hosts[i] &&
              dialog->parentWidget() != nullptr &&
              dialog->parentWidget()->window() == hosts[i]) {
            dialog->raise();
            hosts.append(dialog->window());
          }
        }
      }
    });
    return false;
  }

 private:
  explicit WasmDialogRaiser(QObject* parent) : QObject(parent) { qApp->installEventFilter(this); }

  // One raise per event-loop turn: showing one modal blocks many windows and
  // each delivery lands here.
  void schedule_modal_raise() {
    if (modal_raise_pending_) {
      return;
    }
    modal_raise_pending_ = true;
    QTimer::singleShot(0, this, [this] {
      modal_raise_pending_ = false;
      // The stack may have changed since the block was seen; the CURRENT
      // active modal is always the window that must be visible and on top.
      if (auto* modal = QApplication::activeModalWidget();
          modal != nullptr && modal->isVisible()) {
        modal->raise();
        modal->activateWindow();
      }
    });
  }

  bool hosts_registered_dialog(const QWidget* window) const {
    for (const auto& dialog : dialogs_) {
      if (dialog != nullptr && dialog->isVisible() && dialog->window() != window &&
          dialog->parentWidget() != nullptr && dialog->parentWidget()->window() == window) {
        return true;
      }
    }
    return false;
  }

  QList<QPointer<QDialog>> dialogs_;
  bool modal_raise_pending_{false};
};

// Repairs the initial focus of dialogs whose creator set a focus widget
// before exec()/show() (Image Size, Canvas Size, New Document, the wasm save
// prompt). The wasm window stack activates a freshly inserted window at
// platform-window creation (QWasmWindowTreeNode::onSubtreeChanged), which
// QWidget::setVisible reaches through create() BEFORE show_helper() marks the
// widget tree visible, and wasm delivers window-system events synchronously.
// QApplicationPrivate::setActiveWindow therefore runs while the pre-set focus
// widget still reports isVisible() == false, rejects it, and falls back to
// focusNextPrevChild_helper - whose isVisibleTo() check passes for the
// not-yet-shown siblings - so focus lands one widget PAST the intended one
// (Image Size opened with Height focused instead of Width). Desktop platforms
// activate after the show and never see the not-yet-visible state. A hidden
// dialog receiving WindowActivate happens only in that create-time activation:
// remember its focus widget there (the events run before setActiveWindow's
// focus fallback) and re-assert it on the dialog's Show event, which arrives
// later in the same setVisible pass - after the tree is marked visible,
// before the first paint.
class WasmDialogInitialFocusGuard : public QObject {
 public:
  static WasmDialogInitialFocusGuard& instance() {
    static auto* guard = new WasmDialogInitialFocusGuard(qApp);
    return *guard;
  }

  bool eventFilter(QObject* watched, QEvent* event) override {
    const auto type = event->type();
    if (type != QEvent::WindowActivate && type != QEvent::Show && type != QEvent::Hide) {
      return false;
    }
    auto* dialog = qobject_cast<QDialog*>(watched);
    if (dialog == nullptr) {
      return false;
    }
    if (type == QEvent::WindowActivate) {
      if (!dialog->isVisible()) {
        if (auto* intended = dialog->focusWidget(); intended != nullptr) {
          pending_.insert(dialog, intended);
        }
      }
      return false;
    }
    // Show restores the recorded widget (the caller's pre-show selection
    // survives the stomp untouched; verified against the wasm build). Hide
    // only clears a stale entry: a dialog activated-while-hidden always sees
    // its Show in the same setVisible pass, so a Hide can only arrive after
    // the repair ran.
    const QPointer<QWidget> intended = pending_.take(dialog);
    if (type == QEvent::Show && intended != nullptr && dialog->focusWidget() != intended) {
      intended->setFocus(Qt::OtherFocusReason);
    }
    return false;
  }

 private:
  explicit WasmDialogInitialFocusGuard(QObject* parent) : QObject(parent) {
    qApp->installEventFilter(this);
  }

  QHash<QDialog*, QPointer<QWidget>> pending_;
};

}  // namespace

void ensure_wasm_dialog_guards() {
  WasmDialogRaiser::instance();
  WasmDialogInitialFocusGuard::instance();
}

void keep_dialog_above_parent_window(QDialog& dialog) {
  WasmDialogRaiser::instance().watch(dialog);
}
#elif !defined(Q_OS_MACOS)
void keep_dialog_above_parent_window(QDialog& dialog) {
  // Windows owned windows and X11/Wayland transients already stay above their
  // parent; only macOS needs the child-window anchor (dialog_utils_mac.mm) and
  // wasm the compositor restack above.
  Q_UNUSED(dialog);
}
#endif

#ifndef Q_OS_MACOS
void move_pointer_to_global_position(QPoint global_position) {
  QCursor::setPos(global_position);
}
#endif

std::optional<QColor> own_window_color_at_global_position(QPoint global_position) {
  QWidget* window = QApplication::topLevelAt(global_position);
  if (window == nullptr) {
    return std::nullopt;
  }
  const QPoint local = window->mapFromGlobal(global_position);
  if (!window->rect().contains(local)) {
    return std::nullopt;
  }
  const auto image = window->grab(QRect(local, QSize(1, 1))).toImage();
  if (image.isNull()) {
    return std::nullopt;
  }
  auto color = image.pixelColor(0, 0);
  if (color.alpha() == 0) {
    return std::nullopt;
  }
  color.setAlpha(255);
  return color;
}

std::optional<QColor> screen_color_at_global_position(QPoint global_position) {
#ifdef Q_OS_MACOS
  if (const auto own = own_window_color_at_global_position(global_position); own.has_value()) {
    return own;
  }
#endif
  QScreen* screen = QGuiApplication::screenAt(global_position);
  if (screen == nullptr) {
    screen = QGuiApplication::primaryScreen();
  }
  if (screen == nullptr) {
    return std::nullopt;
  }

  const QPoint screen_position = global_position - screen->geometry().topLeft();
  const QPixmap sample = screen->grabWindow(0, screen_position.x(), screen_position.y(), 1, 1);
  if (sample.isNull()) {
    return std::nullopt;
  }

  const auto image = sample.toImage();
  if (!image.rect().contains(0, 0)) {
    return std::nullopt;
  }
  return image.pixelColor(0, 0);
}

void suppress_native_tab_bar_base(QTabWidget& tabs) {
  if (auto* tab_bar = tabs.tabBar(); tab_bar != nullptr) {
    tab_bar->setDrawBase(false);
  }
}

namespace {

// One entry per live run_non_modal_dialog nested loop on this thread,
// innermost last. unwind_non_modal_dialog_loop parks the exception here so the
// rethrow happens on run_non_modal_dialog's own frame, with zero event
// dispatcher frames in the unwind path.
struct NonModalDialogLoopFrame {
  QEventLoop* loop{nullptr};
  std::exception_ptr pending;
  QPointer<QDialog> dialog;
};

std::vector<NonModalDialogLoopFrame*>& non_modal_dialog_loop_frames() {
  thread_local std::vector<NonModalDialogLoopFrame*> frames;
  return frames;
}

// See kNonModalDialogReturnDelayMs in dialog_utils.hpp (GitHub issue 862 follow-up). Watches
// the application leave and come back; when it left from an open run_non_modal_dialog dialog
// and the window system hands activation back to a window under that dialog (KWin gives an
// Alt+Tab back to the main window), activation goes back to the dialog, unless a press into
// that window (a click on the canvas or its frame) brought the application back.
class NonModalDialogReturnKeeper final : public QObject {
 public:
  static NonModalDialogReturnKeeper& instance() {
    static auto* keeper = new NonModalDialogReturnKeeper(qApp);
    return *keeper;
  }

  bool eventFilter(QObject* watched, QEvent* event) override {
    switch (event->type()) {
      case QEvent::ApplicationStateChange:
        if (watched == qApp) {
          application_state_changed(static_cast<QApplicationStateChangeEvent*>(event)->applicationState());
        }
        break;
      case QEvent::MouseButtonPress:
      case QEvent::MouseButtonDblClick:
      case QEvent::NonClientAreaMouseButtonPress:
      case QEvent::NonClientAreaMouseButtonDblClick:
      case QEvent::TabletPress:
      case QEvent::TouchBegin:
        if (watched->isWidgetType()) {
          // A press into any Patchy window means the user picked where to be. Wayland can
          // deliver the press that activates a window before the application turns active,
          // so the time of the last one counts too.
          returning_ = nullptr;
          last_press_.start();
        }
        break;
      default:
        break;
    }
    return QObject::eventFilter(watched, event);
  }

 private:
  explicit NonModalDialogReturnKeeper(QObject* parent) : QObject(parent) {
    qApp->installEventFilter(this);
    connect(qApp, &QGuiApplication::focusWindowChanged, this, [this](QWindow* window) {
      if (window != nullptr) {
        last_focus_window_ = window;
      }
    });
  }

  // The innermost open run_non_modal_dialog dialog whose window had focus last.
  QDialog* dialog_left_from() const {
    if (last_focus_window_ == nullptr) {
      return nullptr;
    }
    const auto& frames = non_modal_dialog_loop_frames();
    for (auto frame = frames.rbegin(); frame != frames.rend(); ++frame) {
      QDialog* dialog = (*frame)->dialog;
      if (dialog != nullptr && dialog->isVisible() && dialog->windowHandle() == last_focus_window_) {
        return dialog;
      }
    }
    return nullptr;
  }

  void application_state_changed(Qt::ApplicationState state) {
    if (state != Qt::ApplicationActive) {
      left_from_ = dialog_left_from();
      returning_ = nullptr;
      return;
    }
    QPointer<QDialog> dialog = left_from_;
    left_from_ = nullptr;
    if (dialog == nullptr ||
        (last_press_.isValid() && last_press_.elapsed() < kNonModalDialogReturnDelayMs)) {
      return;
    }
    returning_ = dialog;
    QTimer::singleShot(kNonModalDialogReturnDelayMs, this, [this] { finish_return(); });
  }

  void finish_return() {
    QPointer<QDialog> dialog = returning_;
    returning_ = nullptr;
    if (dialog == nullptr || !dialog->isVisible() || dialog->isMinimized() ||
        QGuiApplication::applicationState() != Qt::ApplicationActive ||
        QGuiApplication::mouseButtons() != Qt::NoButton) {
      return;
    }
    auto* active = QApplication::activeWindow();
    if (active == nullptr || active == dialog) {
      return;
    }
    // Only a window the dialog sits over: a float window, another dialog or another app the
    // user went to keeps its activation.
    bool under_dialog = false;
    for (auto* owner = dialog->parentWidget(); owner != nullptr; owner = owner->parentWidget()) {
      if (owner->window() == active) {
        under_dialog = true;
        break;
      }
    }
    if (!under_dialog) {
      return;
    }
    dialog->raise();
    dialog->activateWindow();
  }

  QPointer<QWindow> last_focus_window_;
  QPointer<QDialog> left_from_;
  QPointer<QDialog> returning_;
  QElapsedTimer last_press_;
};

}  // namespace

int run_non_modal_dialog(QDialog& dialog) {
  if (unattended_dialog(dialog)) {
    return QDialog::Rejected;
  }
  equalize_dialog_button_rows(dialog);
  remember_dialog_position(dialog);
  install_scrub_labels_in(&dialog);
  ensure_slider_drag_coalescing();
#ifdef Q_OS_WASM
  ensure_wasm_dialog_guards();
#endif
  keep_dialog_above_parent_window(dialog);
  dialog.setModal(false);
  dialog.setWindowModality(Qt::NonModal);
  // Non-modal means a parent dialog stays clickable, so the user can close it
  // while this dialog's nested loop is still running. Reject with the parent:
  // otherwise this dialog is orphaned, drops behind the main window on the next
  // click (its hidden owner no longer anchors it in the z-order), and its nested
  // loop, plus any state guarding it, never unwinds.
  if (auto* parent = dialog.parentWidget(); parent != nullptr) {
    if (auto* parent_dialog = qobject_cast<QDialog*>(parent->window());
        parent_dialog != nullptr && parent_dialog != &dialog) {
      QObject::connect(parent_dialog, &QDialog::finished, &dialog, &QDialog::reject);
    }
  }
  QEventLoop loop;
  QObject::connect(&dialog, &QDialog::finished, &loop, &QEventLoop::quit);
  NonModalDialogLoopFrame frame{&loop, nullptr, &dialog};
  NonModalDialogReturnKeeper::instance();
  non_modal_dialog_loop_frames().push_back(&frame);
  // qScopeGuard, not a statement after exec(): the pop must also happen when
  // the rethrow below unwinds this frame.
  const auto pop_frame =
      qScopeGuard([] { non_modal_dialog_loop_frames().pop_back(); });
  dialog.show();
  dialog.raise();
  dialog.activateWindow();
  loop.exec();
  if (frame.pending != nullptr) {
    // Deliberately no hide(): the caller's unwind owns the dialog, exactly as
    // it would on a return path that then threw. Stack dialogs are destroyed
    // by that unwind; the heap call sites are Qt-parented.
    std::rethrow_exception(frame.pending);
  }
  return dialog.result();
}

bool unwind_non_modal_dialog_loop(std::exception_ptr error) {
  auto& frames = non_modal_dialog_loop_frames();
  if (frames.empty()) {
    return false;
  }
  auto* frame = frames.back();
  // Keep the first pending error: it is the root cause, and the loop is
  // already exiting.
  if (frame->pending == nullptr) {
    frame->pending = std::move(error);
  }
  frame->loop->quit();
  return true;
}

namespace {

// Native Windows message boxes accept plain Y/N as accelerators for Yes/No;
// Qt only wires the Alt+mnemonic. An event filter rather than QShortcut so a
// key press reaching the box (directly or by propagating up from a focused
// button) behaves the same for real input and synthetic events in offscreen
// tests, which never go through the platform shortcut map. The unsaved-changes
// box (Save and Discard, labeled Yes and No) answers Y and N, and keeps S and D
// from its Save / Don't Save days as hidden aliases (GitHub issues 70 and 240).
// C answers Cancel in every box.
class MessageBoxLetterKeyFilter : public QObject {
 public:
  explicit MessageBoxLetterKeyFilter(QMessageBox& dialog) : QObject(&dialog), dialog_(dialog) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::KeyPress) {
      const auto* key_event = static_cast<const QKeyEvent*>(event);
      if (key_event->modifiers() == Qt::NoModifier) {
        QAbstractButton* button = nullptr;
        switch (key_event->key()) {
          case Qt::Key_Y:
            button = first_button({QMessageBox::Yes, QMessageBox::Save});
            break;
          case Qt::Key_N:
            button = first_button({QMessageBox::No, QMessageBox::Discard});
            break;
          case Qt::Key_S:
            button = dialog_.button(QMessageBox::Save);
            break;
          case Qt::Key_D:
            button = dialog_.button(QMessageBox::Discard);
            break;
          case Qt::Key_C:
            button = dialog_.button(QMessageBox::Cancel);
            break;
          case Qt::Key_A:
            button = dialog_.button(QMessageBox::NoToAll);
            break;
          default:
            break;
        }
        if (button != nullptr && button->isEnabled()) {
          button->click();
          return true;
        }
      }
    }
    return QObject::eventFilter(watched, event);
  }

 private:
  QAbstractButton* first_button(std::initializer_list<QMessageBox::StandardButton> candidates) const {
    for (const auto candidate : candidates) {
      if (auto* button = dialog_.button(candidate); button != nullptr) {
        return button;
      }
    }
    return nullptr;
  }

  QMessageBox& dialog_;
};

}  // namespace

QMessageBox::StandardButton show_warning_message(QWidget* parent, const QString& title, const QString& text,
                                                 QMessageBox::StandardButtons buttons,
                                                 QMessageBox::StandardButton default_button,
                                                 const QString& object_name) {
  QMessageBox dialog(QMessageBox::Warning, title, text, buttons, parent);
  if (!object_name.isEmpty()) {
    dialog.setObjectName(object_name);
  }
  if (default_button != QMessageBox::NoButton) {
    dialog.setDefaultButton(default_button);
  }
  // A box offering Save and Discard asks whether to save unsaved changes, so its text
  // must be a yes/no question. Its buttons read Yes, No and Cancel with their letters
  // underlined (GitHub issue 240); the Save and Discard roles keep the answers and the
  // S and D aliases.
  auto* save = dialog.button(QMessageBox::Save);
  auto* discard = dialog.button(QMessageBox::Discard);
  if (save != nullptr && discard != nullptr) {
    save->setText(QObject::tr("&Yes"));
    discard->setText(QObject::tr("&No"));
    if (auto* cancel = dialog.button(QMessageBox::Cancel); cancel != nullptr) {
      cancel->setText(QObject::tr("&Cancel"));
    }
    // Closing several documents adds No to All (A), which discards the rest unasked.
    if (auto* no_to_all = dialog.button(QMessageBox::NoToAll); no_to_all != nullptr) {
      no_to_all->setText(QObject::tr("No to &All"));
    }
    // Yes, No and Cancel share the widest button's width, so the short answers do not
    // shrink next to Cancel in any language (GitHub issue 605).
    const auto answer_buttons = dialog.buttons();
    int widest = 0;
    for (auto* button : answer_buttons) {
      widest = std::max(widest, std::max(button->sizeHint().width(), button->minimumWidth()));
    }
    for (auto* button : answer_buttons) {
      button->setMinimumWidth(widest);
    }
  }
  dialog.installEventFilter(new MessageBoxLetterKeyFilter(dialog));
  fire_theme_event(ThemeSoundEvent::Warning);
  return static_cast<QMessageBox::StandardButton>(exec_dialog(dialog));
}

void show_information_message(QWidget* parent, const QString& title, const QString& text,
                              const QString& object_name) {
  QMessageBox dialog(QMessageBox::Information, title, text, QMessageBox::Ok, parent);
  if (!object_name.isEmpty()) {
    dialog.setObjectName(object_name);
  }
  exec_dialog(dialog);
}

void show_critical_message(QWidget* parent, const QString& title, const QString& text, const QString& object_name) {
  QMessageBox dialog(QMessageBox::Critical, title, text, QMessageBox::Ok, parent);
  if (!object_name.isEmpty()) {
    dialog.setObjectName(object_name);
  }
  fire_theme_event(ThemeSoundEvent::Error);
  exec_dialog(dialog);
}

QString get_open_file_name(QWidget* parent, const QString& caption, const QString& dir, const QString& filter,
                           QString* selected_filter, const QString& object_name, FilterNameDetails filter_details,
                           QString* browsed_directory) {
#ifdef Q_OS_WASM
  // The browser owns real file access: the picker copies the pick into MEMFS
  // and returns its path so the path-based open pipeline runs unchanged
  // (dialog_utils_wasm.cpp). Start directories, dialog position memory, and
  // per-row filter selection have no browser equivalent.
  Q_UNUSED(dir);
  Q_UNUSED(selected_filter);
  Q_UNUSED(object_name);
  Q_UNUSED(filter_details);
  Q_UNUSED(browsed_directory);
  return wasm_files::pick_open_file(parent, caption, filter);
#else
  QFileDialog dialog(parent, caption, QString(), filter);
  // The option first: setting it after the filter pick rebuilds the filter list and
  // drops the pick back to the first row (GitHub issue 114).
  if (filter_details == FilterNameDetails::Hidden) {
    dialog.setOption(QFileDialog::HideNameFilterDetails, true);
  }
  configure_file_dialog(dialog, object_name, dir, QFileDialog::AcceptOpen, QFileDialog::ExistingFile, selected_filter);
  const auto result = exec_dialog(dialog);
  if (browsed_directory != nullptr) {
    *browsed_directory = dialog.directory().absolutePath();
  }
  if (result != QDialog::Accepted) {
    return {};
  }
  if (selected_filter != nullptr) {
    *selected_filter = dialog.selectedNameFilter();
  }
  const auto files = dialog.selectedFiles();
  return files.isEmpty() ? QString() : files.front();
#endif
}

QStringList get_open_file_names(QWidget* parent, const QString& caption, const QString& dir, const QString& filter,
                                QString* selected_filter, const QString& object_name, FilterNameDetails filter_details,
                                QString* browsed_directory) {
#ifdef Q_OS_WASM
  // Qt for wasm has no multi-file content picker, so multi-pick degrades to a
  // single pick; every caller handles a one-element list sensibly.
  auto path =
      get_open_file_name(parent, caption, dir, filter, selected_filter, object_name, filter_details, browsed_directory);
  return path.isEmpty() ? QStringList() : QStringList{std::move(path)};
#else
  QFileDialog dialog(parent, caption, QString(), filter);
  // The option first: setting it after the filter pick rebuilds the filter list and
  // drops the pick back to the first row (GitHub issue 114).
  if (filter_details == FilterNameDetails::Hidden) {
    dialog.setOption(QFileDialog::HideNameFilterDetails, true);
  }
  configure_file_dialog(dialog, object_name, dir, QFileDialog::AcceptOpen, QFileDialog::ExistingFiles, selected_filter);
  const auto result = exec_dialog(dialog);
  if (browsed_directory != nullptr) {
    *browsed_directory = dialog.directory().absolutePath();
  }
  if (result != QDialog::Accepted) {
    return {};
  }
  if (selected_filter != nullptr) {
    *selected_filter = dialog.selectedNameFilter();
  }
  return dialog.selectedFiles();
#endif
}

namespace {

// The extensions of one name-filter row, lowercased, from its last parenthesized
// pattern list ("JPEG Image (*.jpg *.jpeg)" -> jpg, jpeg; a bare "*.txt" row works too).
// `catch_all` is set for a "*" or "*.*" pattern.
QStringList name_filter_extensions(const QString& filter, bool* catch_all = nullptr) {
  QString spec = filter;
  const auto open = filter.lastIndexOf(QLatin1Char('('));
  const auto close = filter.lastIndexOf(QLatin1Char(')'));
  if (open >= 0 && close > open) {
    spec = filter.mid(open + 1, close - open - 1);
  }
  spec.replace(QLatin1Char(';'), QLatin1Char(' '));
  QStringList extensions;
  bool any = false;
  for (const auto& token : spec.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
    if (token == QStringLiteral("*") || token == QStringLiteral("*.*")) {
      any = true;
      continue;
    }
    if (!token.startsWith(QStringLiteral("*.")) || token.size() < 3) {
      continue;
    }
    const auto extension = token.mid(2).toLower();
    if (extension.contains(QLatin1Char('*')) || extension.contains(QLatin1Char('?'))) {
      continue;
    }
    if (!extensions.contains(extension)) {
      extensions.push_back(extension);
    }
  }
  if (catch_all != nullptr) {
    *catch_all = any;
  }
  return extensions;
}

bool is_catch_all_name_filter(const QString& filter, const QStringList& filters) {
  bool any = false;
  const auto extensions = name_filter_extensions(filter, &any);
  if (any || extensions.isEmpty()) {
    return true;
  }
  // An "All supported" row lists every other row's extensions.
  int covered_rows = 0;
  for (const auto& other : filters) {
    if (other == filter) {
      continue;
    }
    const auto other_extensions = name_filter_extensions(other);
    if (other_extensions.isEmpty()) {
      continue;
    }
    bool covered = true;
    for (const auto& extension : other_extensions) {
      if (!extensions.contains(extension)) {
        covered = false;
        break;
      }
    }
    if (covered && ++covered_rows >= 2) {
      return true;
    }
  }
  return false;
}

}  // namespace

QString save_name_for_picked_filter(const QString& name, const QString& filter, const QStringList& filters) {
  if (name.isEmpty() || filter.isEmpty() || is_catch_all_name_filter(filter, filters)) {
    return name;
  }
  const auto picked_extensions = name_filter_extensions(filter);
  const auto separator = std::max(name.lastIndexOf(QLatin1Char('/')), name.lastIndexOf(QLatin1Char('\\')));
  const auto file_name_size = name.size() - (separator + 1);
  // The longest listed extension the name ends in, so "a.xcf.gz" reads as xcf.gz, not gz.
  QString matched;
  const auto consider = [&](const QStringList& extensions) {
    for (const auto& extension : extensions) {
      if (extension.size() > matched.size() && file_name_size > extension.size() + 1 &&
          name.endsWith(QLatin1Char('.') + extension, Qt::CaseInsensitive)) {
        matched = extension;
      }
    }
  };
  consider(picked_extensions);
  for (const auto& row : filters) {
    consider(name_filter_extensions(row));
  }
  if (matched.isEmpty() || picked_extensions.contains(matched)) {
    return name;
  }
  const auto typed = name.right(matched.size());
  auto replacement = picked_extensions.front();
  if (typed == typed.toUpper() && typed != typed.toLower()) {
    replacement = replacement.toUpper();
  }
  return name.left(name.size() - matched.size()) + replacement;
}

#ifndef Q_OS_WASM
namespace {

#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
// The GTK dialog reports a type change and takes a new name while open; the xdg portal
// (Flatpak, Snap, or a portal platform theme) does neither, so the accepted-name rule
// alone covers it.
bool native_save_dialog_renames_while_open() {
  if (qEnvironmentVariableIsSet("FLATPAK_ID") || qEnvironmentVariableIsSet("SNAP")) {
    return false;
  }
  const auto theme = qEnvironmentVariable("QT_QPA_PLATFORMTHEME").toLower();
  return !theme.contains(QStringLiteral("portal")) && !theme.contains(QStringLiteral("flatpak"));
}
#endif

// Swaps the name's extension when the user picks another file type while the dialog is
// open. Qt's own dialog swaps any extension by itself before reporting the change
// ("photo.final" would become "photo.jpg"), so its name is tracked here and the rule
// reapplied to the name as it was. The Windows shell dialog swaps it natively (Qt gives
// it a default extension) and macOS's panel follows the type itself, so neither needs a
// handler.
void install_save_name_follows_filter(QFileDialog& dialog) {
  if (dialog.nameFilters().size() < 2) {
    return;
  }
  if (dialog.testOption(QFileDialog::DontUseNativeDialog)) {
    auto* name_edit = dialog.findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
    auto* type_combo = dialog.findChild<QComboBox*>(QStringLiteral("fileTypeCombo"));
    if (name_edit == nullptr || type_combo == nullptr) {
      return;
    }
    struct TrackedName {
      QString name;
      int filter_index = -1;
    };
    auto tracked = std::make_shared<TrackedName>(TrackedName{name_edit->text(), type_combo->currentIndex()});
    QObject::connect(name_edit, &QLineEdit::textChanged, &dialog, [tracked, type_combo](const QString& text) {
      // A change made while the combo shows another row than the tracked one is Qt's own
      // swap for the new row: keep the name as it was before it.
      if (type_combo->currentIndex() == tracked->filter_index) {
        tracked->name = text;
      }
    });
    QObject::connect(&dialog, &QFileDialog::filterSelected, name_edit,
                     [tracked, type_combo, name_edit, &dialog](const QString& filter) {
                       tracked->filter_index = type_combo->currentIndex();
                       const auto renamed = save_name_for_picked_filter(tracked->name, filter, dialog.nameFilters());
                       tracked->name = renamed;
                       if (name_edit->text() != renamed) {
                         name_edit->setText(renamed);
                       }
                     });
    return;
  }
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
  if (native_save_dialog_renames_while_open()) {
    QObject::connect(&dialog, &QFileDialog::filterSelected, &dialog, [&dialog](const QString& filter) {
      const auto files = dialog.selectedFiles();
      if (files.size() != 1 || files.front().isEmpty()) {
        return;
      }
      const auto renamed = save_name_for_picked_filter(files.front(), filter, dialog.nameFilters());
      if (renamed != files.front()) {
        dialog.selectFile(renamed);
      }
    });
  }
#endif
}

}  // namespace
#endif  // !Q_OS_WASM

QString get_save_file_name(QWidget* parent, const QString& caption, const QString& dir, const QString& filter,
                           QString* selected_filter, const QString& object_name, const QStringList& recent_files) {
  // A suggested name is often a translated default ("Untitled.psd"), which a right-to-left
  // language wraps in a direction isolate. A file name is data: the isolate would hide the
  // extension from the checks below and end up in the name on disk.
  const auto initial_path = without_direction_isolates(dir);
#ifdef Q_OS_WASM
  // Saving in the browser means downloading, so there is no location to pick;
  // a small name + format prompt stands in for the save dialog and the chosen
  // MEMFS path flows through the unchanged writer pipeline, whose result the
  // per-site offer_browser_download_for_saved_file hook then downloads.
  Q_UNUSED(object_name);
  Q_UNUSED(recent_files);
  return without_direction_isolates(
      wasm_files::prompt_save_file(parent, caption, initial_path, filter, selected_filter));
#else
  QFileDialog dialog(parent, caption, QString(), filter);
  configure_file_dialog(dialog, object_name, initial_path, QFileDialog::AcceptSave, QFileDialog::AnyFile,
                        selected_filter);
  if (dialog.testOption(QFileDialog::DontUseNativeDialog)) {
    install_save_file_recent_dropdown(dialog, recent_files);
  }
  // The dialog opens on the type of the suggested name, so pressing Save at once keeps the
  // format that name has always meant (Export Flat Image suggests a .png with no row picked).
  if (const QFileInfo initial(initial_path); !initial_path.isEmpty() && !initial.isDir()) {
    const auto filters = dialog.nameFilters();
    const auto name = initial.fileName();
    if (save_name_for_picked_filter(name, dialog.selectedNameFilter(), filters) != name) {
      for (const auto& row : filters) {
        if (!is_catch_all_name_filter(row, filters) && save_name_for_picked_filter(name, row, filters) == name) {
          dialog.selectNameFilter(row);
          break;
        }
      }
    }
  }
  install_save_name_follows_filter(dialog);
  for (;;) {
    if (exec_dialog(dialog) != QDialog::Accepted) {
      return {};
    }
    const auto files = dialog.selectedFiles();
    if (files.isEmpty()) {
      return {};
    }
    // The picked type wins over a typed extension of another listed type (the portal
    // dialog cannot be renamed while open). The dialog only asked about replacing the
    // typed name, so a renamed one that exists is asked about here; No goes back to the
    // dialog with the new name, as the dialog's own question does.
    // A name pasted into the dialog can carry an isolate too; the returned path never does.
    const auto picked_filter = dialog.selectedNameFilter();
    const auto path = save_name_for_picked_filter(without_direction_isolates(files.front()), picked_filter,
                                                  dialog.nameFilters());
    if (path != files.front() && QFileInfo::exists(path)) {
      const auto answer = show_warning_message(
          dialog.parentWidget() != nullptr ? dialog.parentWidget() : &dialog, caption,
          //: Save dialog: the typed name got the picked file type's extension and that file exists
          QObject::tr("%1 already exists.\nDo you want to replace it?").arg(QFileInfo(path).fileName()),
          QMessageBox::Yes | QMessageBox::No, QMessageBox::No, QStringLiteral("saveReplaceRenamedFileMessageBox"));
      if (answer != QMessageBox::Yes) {
        dialog.selectFile(path);
        continue;
      }
    }
    if (selected_filter != nullptr) {
      *selected_filter = picked_filter;
    }
    return path;
  }
#endif
}

QString get_existing_directory(QWidget* parent, const QString& caption, const QString& dir,
                               const QString& object_name) {
#ifdef Q_OS_WASM
  Q_UNUSED(parent);
  Q_UNUSED(caption);
  Q_UNUSED(dir);
  Q_UNUSED(object_name);
  const auto folder = QDir(QDir::tempPath()).filePath(
      QStringLiteral("patchy-export-%1").arg(QDateTime::currentMSecsSinceEpoch()));
  return QDir().mkpath(folder) ? folder : QString();
#else
  QFileDialog dialog(parent, caption);
  configure_file_dialog(dialog, object_name, QString(), QFileDialog::AcceptOpen, QFileDialog::Directory, nullptr);
  dialog.setOption(QFileDialog::ShowDirsOnly, true);
  if (!dir.isEmpty() && QFileInfo(dir).isDir()) {
    dialog.setDirectory(dir);
  }
  if (exec_dialog(dialog) != QDialog::Accepted) {
    return {};
  }
  const auto folders = dialog.selectedFiles();
  return folders.isEmpty() ? QString() : folders.front();
#endif
}

void offer_browser_download_for_saved_file(const QString& path) {
#ifdef Q_OS_WASM
  wasm_files::download_file_in_browser(path);
#else
  // Desktop builds write real files; there is nothing to offer.
  Q_UNUSED(path);
#endif
}

void reserve_menu_icon_column(QMenu* menu) {
  if (menu == nullptr) {
    return;
  }
  QAction* first = nullptr;
  for (auto* action : menu->actions()) {
    if (action->isSeparator()) {
      continue;
    }
    if (!action->icon().isNull() || action->isCheckable()) {
      return;
    }
    if (first == nullptr) {
      first = action;
    }
  }
  if (first == nullptr) {
    return;
  }
  QPixmap blank(16, 16);
  blank.fill(Qt::transparent);
  first->setIcon(QIcon(blank));
  first->setIconVisibleInMenu(false);
}

namespace {

class MenuSeparatorClickGuard final : public QObject {
 public:
  explicit MenuSeparatorClickGuard(QObject* parent) : QObject(parent) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    // The press passes through (it opens nothing and a drag from it onto an
    // item still triggers on release); the release is what closes the menu.
    const auto type = event->type();
    if (type != QEvent::MouseButtonRelease && type != QEvent::MouseButtonDblClick) {
      return false;
    }
    auto* menu = qobject_cast<QMenu*>(watched);
    if (menu == nullptr) {
      return false;
    }
    // A release over a parent menu while a submenu is open reaches the
    // submenu first, outside its rect (actionAt is null), and QMenu
    // forwards it to the parent, which passes through here again.
    const auto* action = menu->actionAt(static_cast<QMouseEvent*>(event)->position().toPoint());
    if (action == nullptr || !action->isSeparator()) {
      return false;
    }
    event->accept();
    return true;
  }
};

}  // namespace

void install_menu_separator_click_guard() {
  auto* app = QCoreApplication::instance();
  if (app == nullptr) {
    return;
  }
  static const char kInstalledProperty[] = "patchyMenuSeparatorClickGuard";
  if (app->property(kInstalledProperty).toBool()) {
    return;
  }
  app->setProperty(kInstalledProperty, true);
  app->installEventFilter(new MenuSeparatorClickGuard(app));
}

namespace {

class MenuLetterKeyGuard final : public QObject {
 public:
  explicit MenuLetterKeyGuard(QObject* parent) : QObject(parent) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() != QEvent::ShortcutOverride ||
        (qobject_cast<QMenu*>(watched) == nullptr && qobject_cast<QMenuBar*>(watched) == nullptr)) {
      return false;
    }
    // The keys QMenu and QMenuBar look up as mnemonics: one character, alone or with Shift or
    // Alt. Accepting the override skips the shortcuts and sends the press on to the menu.
    auto* key_event = static_cast<QKeyEvent*>(event);
    const auto modifiers = key_event->modifiers() & ~Qt::KeypadModifier;
    const auto text = key_event->text();
    if ((modifiers != Qt::NoModifier && modifiers != Qt::ShiftModifier && modifiers != Qt::AltModifier) ||
        text.size() != 1 || !text.front().isPrint()) {
      return false;
    }
    event->accept();
    return true;
  }
};

}  // namespace

void install_menu_letter_key_guard() {
  auto* app = QCoreApplication::instance();
  if (app == nullptr) {
    return;
  }
  static const char kInstalledProperty[] = "patchyMenuLetterKeyGuard";
  if (app->property(kInstalledProperty).toBool()) {
    return;
  }
  app->setProperty(kInstalledProperty, true);
  app->installEventFilter(new MenuLetterKeyGuard(app));
}

namespace {

class DisabledReasonToolTipFilter final : public QObject {
 public:
  explicit DisabledReasonToolTipFilter(QMenu* menu) : QObject(menu), menu_(menu) {}

  bool eventFilter(QObject* watched, QEvent* event) override {
    if (watched == menu_ && event->type() == QEvent::ToolTip) {
      const auto* help = static_cast<QHelpEvent*>(event);
      const auto* action = menu_->actionAt(help->pos());
      const auto reason =
          action != nullptr && !action->isEnabled() ? action->property(kActionDisabledReasonProperty).toString()
                                                    : QString();
      if (!reason.isEmpty()) {
        QToolTip::showText(help->globalPos(), reason, menu_);
        return true;
      }
      QToolTip::hideText();
    }
    return QObject::eventFilter(watched, event);
  }

 private:
  QMenu* menu_;
};

}  // namespace

void install_disabled_reason_tooltips(QMenu& menu) {
  menu.installEventFilter(new DisabledReasonToolTipFilter(&menu));
}

namespace {

constexpr char kKeepMenuIconProperty[] = "patchyKeepMenuIcon";
constexpr char kMenuIconWasVisibleProperty[] = "patchyIconWasVisibleInMenu";

}  // namespace

void hide_menu_action_icons(QMenu* menu) {
  if (menu == nullptr) {
    return;
  }
  for (auto* action : menu->actions()) {
    if (!menu_action_icon_is_kept(action)) {
      action->setIconVisibleInMenu(false);
    }
    if (auto* child_menu = action->menu(); child_menu != nullptr) {
      hide_menu_action_icons(child_menu);
    }
  }
}

void keep_menu_action_icon(QAction* action) {
  if (action == nullptr) {
    return;
  }
#ifndef Q_OS_MACOS
  action->setProperty(kKeepMenuIconProperty, true);
  action->setIconVisibleInMenu(true);
#endif
}

bool menu_action_icon_is_kept(const QAction* action) {
  return action != nullptr && action->property(kKeepMenuIconProperty).toBool();
}

void center_menu_icons(QMenu* menu) {
  if (menu == nullptr) {
    return;
  }
  // Half of what lies left of the text beside a 16 px icon: the app sheet's 24 px QMenu::item
  // padding plus Qt's 4 px gap after the icon (the tool flyouts' kFlyoutIconLeft).
  menu->setStyleSheet(QStringLiteral("QMenu::icon { left: 14px; }"));
}

void show_menu_action_icons(QMenu* menu) {
  if (menu == nullptr) {
    return;
  }
  center_menu_icons(menu);
  for (auto* action : menu->actions()) {
    if (action->parent() == menu && !action->icon().isNull()) {
      action->setIconVisibleInMenu(true);
    }
  }
  // The actions are read when the menu opens, so one added later is covered too.
  QObject::connect(menu, &QMenu::aboutToShow, menu, [menu] {
    for (auto* action : menu->actions()) {
      if (action->icon().isNull() || action->isSeparator()) {
        continue;
      }
      if (action->parent() == menu) {
        action->setIconVisibleInMenu(true);
      } else if (!action->property(kMenuIconWasVisibleProperty).isValid()) {
        action->setProperty(kMenuIconWasVisibleProperty, action->isIconVisibleInMenu());
        action->setIconVisibleInMenu(true);
      }
    }
  });
  QObject::connect(menu, &QMenu::aboutToHide, menu, [menu] {
    for (auto* action : menu->actions()) {
      if (action->parent() != menu && action->property(kMenuIconWasVisibleProperty).isValid()) {
        action->setIconVisibleInMenu(action->property(kMenuIconWasVisibleProperty).toBool());
        action->setProperty(kMenuIconWasVisibleProperty, {});
      }
    }
  });
}

QLabel* make_patchy_only_badge(QWidget* parent, const QString& explanation) {
  auto* badge = new QLabel(QObject::tr("Patchy"), parent);
  badge->setObjectName(QStringLiteral("patchyOnlyBadge"));
  badge->setProperty("patchyOnly", true);
  badge->setAlignment(Qt::AlignCenter);
  badge->setToolTip(explanation);
  badge->setCursor(Qt::WhatsThisCursor);
  auto font = badge->font();
  scale_font_size(font, 0.85);
  font.setBold(true);
  badge->setFont(font);
  set_themed_style(*badge, QStringLiteral(
      "QLabel#patchyOnlyBadge { background: @accent_checked_bg; border: 1px solid @accent_checked_border; "
      "border-radius: 8px; color: @text_on_accent; padding: 1px 7px; }"));
  return badge;
}

QString patchy_only_explanation(const QString& photoshop_behavior) {
  return QObject::tr("Patchy-only setting. The file still opens in Photoshop without any warning, but "
                     "Photoshop %1 and drops this setting if it re-saves the file.")
      .arg(photoshop_behavior);
}

}  // namespace patchy::ui
