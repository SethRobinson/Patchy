#include "ui/layer_list_widget.hpp"

#include "ui/action_icons.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/theme_palette.hpp"
#include "ui/theme_qss.hpp"

#include <QApplication>
#include <QListWidget>
#include <QBoxLayout>
#include <QCoreApplication>
#include <QByteArray>
#include <QCursor>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QFocusEvent>
#include <QHelpEvent>
#include <QItemSelection>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPointer>
#include <QRegion>
#include <QResizeEvent>
#include <QScrollBar>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QTimer>
#include <QTimerEvent>
#include <QToolButton>
#include <QToolTip>
#include <QWidget>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#endif

namespace patchy::ui {

namespace {

constexpr auto kLayerScrollBarContainerFilterProperty = "patchy.layerScrollBarContainerFilter";

#ifdef Q_OS_WIN
QPointer<LayerListWidget> active_drag_wheel_target;
HHOOK active_drag_wheel_hook = nullptr;

LRESULT CALLBACK layer_drag_mouse_hook(int code, WPARAM w_param, LPARAM l_param) {
  if (code == HC_ACTION && active_drag_wheel_target != nullptr && l_param != 0 &&
      (w_param == WM_MOUSEWHEEL || w_param == WM_MOUSEHWHEEL)) {
    const auto* hook_info = reinterpret_cast<MSLLHOOKSTRUCT*>(l_param);
    const auto wheel_delta = static_cast<int>(static_cast<short>(HIWORD(hook_info->mouseData)));
    if (wheel_delta != 0 &&
        active_drag_wheel_target->handle_drag_wheel_at_global_position(QPoint(hook_info->pt.x, hook_info->pt.y),
                                                                       wheel_delta)) {
      return 1;
    }
  }
  return CallNextHookEx(active_drag_wheel_hook, code, w_param, l_param);
}
#endif

QStyleOptionSlider scroll_bar_style_option(const QScrollBar& scroll_bar) {
  QStyleOptionSlider option;
  option.initFrom(&scroll_bar);
  option.orientation = scroll_bar.orientation();
  option.minimum = scroll_bar.minimum();
  option.maximum = scroll_bar.maximum();
  option.singleStep = scroll_bar.singleStep();
  option.pageStep = scroll_bar.pageStep();
  option.sliderPosition = scroll_bar.sliderPosition();
  option.sliderValue = scroll_bar.value();
  option.upsideDown = scroll_bar.invertedAppearance();
  return option;
}

int scroll_bar_drag_travel(QScrollBar& scroll_bar, const QStyleOptionSlider& option) {
  const auto slider =
      scroll_bar.style()->subControlRect(QStyle::CC_ScrollBar, &option, QStyle::SC_ScrollBarSlider, &scroll_bar);
  auto groove =
      scroll_bar.style()->subControlRect(QStyle::CC_ScrollBar, &option, QStyle::SC_ScrollBarGroove, &scroll_bar);
  if (!groove.isValid()) {
    groove = scroll_bar.rect();
  }
  return scroll_bar.orientation() == Qt::Vertical ? groove.height() - slider.height() : groove.width() - slider.width();
}

// Row child buttons that must receive mouse clicks themselves instead of the
// list-level select/drag handling.
// Row buttons that handle their own presses. Every badge button belongs here:
// a missing entry makes the list eat its press as a row drag start (so a real
// click never reaches the button) and route its double-click to the row's
// editor (a double-click on the vector badge opened Layer Style, September 2026).
bool layer_row_button_owns_clicks(const QString& object_name) {
  return object_name == QLatin1String("layerVisibilityCheck") ||
         object_name == QLatin1String("layerMaskLinkButton") ||
         object_name == QLatin1String("layerVectorMaskLinkButton") ||
         object_name == QLatin1String("layerFxBadgeButton") ||
         object_name == QLatin1String("layerBlendingBadgeButton") ||
         object_name == QLatin1String("layerSmartObjectBadgeButton") ||
         object_name == QLatin1String("layerVectorBadgeButton") ||
         object_name == QLatin1String("layerFillBadgeButton") ||
         object_name == QLatin1String("layerClippingBadgeButton") ||
         object_name == QLatin1String("layerLinkBadgeButton") ||
         object_name == QLatin1String("layerSmartFiltersDisclosureButton") ||
         object_name == QLatin1String("layerSmartFiltersVisibilityButton") ||
         object_name == QLatin1String("layerSmartFiltersMoreButton") ||
         object_name == QLatin1String("layerSmartFilterVisibilityButton") ||
         object_name == QLatin1String("layerSmartFilterEditButton") ||
         object_name == QLatin1String("layerSmartFilterMoreButton") ||
         object_name == QLatin1String("layerEffectsDisclosureButton") ||
         object_name == QLatin1String("layerEffectsVisibilityButton") ||
         object_name == QLatin1String("layerEffectVisibilityButton") ||
         object_name == QLatin1String("layerEffectEditButton");
}

// The mask thumbnail a dropped layer would fill (GitHub issue 893): a heavy frame around it and
// a wash over it, so it cannot be mistaken for the line or folder outline of an ordinary drop,
// nor for the thin border of the mask being edited.
class MaskDropHighlight : public QWidget {
public:
  explicit MaskDropHighlight(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("layerDropMaskHighlightIndicator"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
  }

  [[nodiscard]] static QRect geometry_around(QRect thumbnail) {
    return thumbnail.adjusted(-kMargin, -kMargin, kMargin, kMargin);
  }

protected:
  void paintEvent(QPaintEvent* /*event*/) override {
    const auto& colors = theme();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto outline = [this](double inset) { return QRectF(rect()).adjusted(inset, inset, -inset, -inset); };
    auto wash = colors.drop_indicator_bg;
    wash.setAlpha(90);
    painter.setPen(QPen(colors.drop_indicator_border, 1.0));
    painter.setBrush(wash);
    painter.drawRoundedRect(outline(0.5), 3.0, 3.0);
    painter.setPen(QPen(colors.drop_indicator_bg, 3.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(outline(2.5), 2.0, 2.0);
  }

private:
  static constexpr int kMargin = 4;
};

// Watches the Ctrl key application-wide while the pointer is over the list (the key goes to
// whichever widget has focus, usually the canvas) and hands each press and release on.
}  // namespace

QByteArray layer_ids_to_mime_data(const std::vector<LayerId>& ids) {
  QByteArray payload;
  for (const auto id : ids) {
    if (id == 0) {
      continue;
    }
    if (!payload.isEmpty()) {
      payload.append('\n');
    }
    payload.append(QByteArray::number(static_cast<qulonglong>(id)));
  }
  return payload;
}

std::vector<LayerId> layer_ids_from_mime_data(const QMimeData* mime_data) {
  std::vector<LayerId> ids;
  if (mime_data == nullptr || !mime_data->hasFormat(QString::fromLatin1(kLayerDragMimeType))) {
    return ids;
  }
  for (const auto& part : mime_data->data(QString::fromLatin1(kLayerDragMimeType)).split('\n')) {
    bool ok = false;
    const auto value = part.toULongLong(&ok);
    if (ok && value != 0) {
      ids.push_back(static_cast<LayerId>(value));
    }
  }
  return ids;
}

QByteArray layer_drag_source_session_to_mime_data(std::int64_t session_id) {
  return QByteArray::number(static_cast<qlonglong>(QCoreApplication::applicationPid())) + ':' +
         QByteArray::number(static_cast<qlonglong>(session_id));
}

std::optional<std::int64_t> layer_drag_source_session_from_mime_data(const QMimeData* mime_data) {
  if (mime_data == nullptr || !mime_data->hasFormat(QString::fromLatin1(kLayerDragSourceSessionMimeType))) {
    return std::nullopt;
  }
  const auto parts = mime_data->data(QString::fromLatin1(kLayerDragSourceSessionMimeType)).split(':');
  if (parts.size() != 2) {
    return std::nullopt;
  }
  bool pid_ok = false;
  bool session_ok = false;
  const auto pid = parts[0].toLongLong(&pid_ok);
  const auto session_id = parts[1].toLongLong(&session_ok);
  if (!pid_ok || !session_ok || pid != static_cast<qlonglong>(QCoreApplication::applicationPid()) ||
      session_id <= 0) {
    return std::nullopt;
  }
  return static_cast<std::int64_t>(session_id);
}

LayerListWidget::LayerListWidget(QWidget* parent)
    : QListWidget(parent),
      selection_load_cursor_(
          [this](QPoint global_position) { return selection_load_cursor_hit(global_position); },
          [this]() -> const QWidget* { return clip_cursor_widget_.data(); },
          [this](Qt::KeyboardModifiers modifiers) {
            // Alt also turns a row boundary into the clip cursor; follow the key there too.
            if (QApplication::mouseButtons() != Qt::NoButton) {
              return;
            }
            const auto global_position = QCursor::pos();
            auto* hover = QApplication::widgetAt(global_position);
            if (hover != nullptr && (hover == viewport() || viewport()->isAncestorOf(hover))) {
              update_clip_boundary_cursor(hover, viewport()->mapFromGlobal(global_position), modifiers);
            }
          }) {
  const auto connect_scroll_bar = [this](QScrollBar* scroll_bar) {
    if (scroll_bar == nullptr) {
      return;
    }
    connect(scroll_bar, &QScrollBar::rangeChanged, this,
            [this](int, int) { schedule_row_viewport_mask_update(); });
    connect(scroll_bar, &QScrollBar::valueChanged, this, [this](int) { schedule_row_viewport_mask_update(); });
  };
  connect_scroll_bar(verticalScrollBar());
  connect_scroll_bar(horizontalScrollBar());
  connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* focused) {
    if (focused == nullptr || focused->window() == window()) {
      schedule_row_viewport_mask_update();
    }
  });
  install_scroll_bar_container_event_filters();
}

void LayerListWidget::set_drop_finished_callback(std::function<void()> callback) {
  drop_finished_callback_ = std::move(callback);
}

void LayerListWidget::set_clip_boundary_callbacks(std::function<bool(LayerId, LayerId)> can_toggle,
                                                  std::function<void(LayerId)> toggle) {
  clip_boundary_can_toggle_ = std::move(can_toggle);
  clip_boundary_toggle_ = std::move(toggle);
  viewport()->setMouseTracking(true);
}

std::optional<LayerListWidget::ClipBoundaryHit> LayerListWidget::clip_boundary_hit(QPoint viewport_position) const {
  constexpr int kBoundaryBand = 5;
  auto* hit_item = itemAt(viewport_position);
  if (hit_item == nullptr) {
    return std::nullopt;
  }
  const auto rect = visualItemRect(hit_item);
  const auto hit_row = row(hit_item);
  QListWidgetItem* upper = nullptr;
  QListWidgetItem* lower = nullptr;
  if (viewport_position.y() <= rect.top() + kBoundaryBand) {
    upper = item(hit_row - 1);
    lower = hit_item;
  } else if (viewport_position.y() >= rect.bottom() - kBoundaryBand) {
    upper = hit_item;
    lower = item(hit_row + 1);
  }
  if (upper == nullptr || lower == nullptr) {
    return std::nullopt;
  }
  return ClipBoundaryHit{static_cast<LayerId>(upper->data(kLayerIdRole).toULongLong()),
                         static_cast<LayerId>(lower->data(kLayerIdRole).toULongLong())};
}

void LayerListWidget::update_clip_boundary_cursor(QWidget* hover_widget, QPoint viewport_position,
                                                  Qt::KeyboardModifiers modifiers) {
  bool active = false;
  if ((modifiers & Qt::AltModifier) != 0 && clip_boundary_can_toggle_ && !drop_in_progress_) {
    if (const auto hit = clip_boundary_hit(viewport_position);
        hit.has_value() && clip_boundary_can_toggle_(hit->upper, hit->lower)) {
      active = true;
    }
  }
  if (!active) {
    clear_clip_boundary_cursor();
    return;
  }
  auto* cursor_widget = hover_widget != nullptr ? hover_widget : viewport();
  if (clip_cursor_widget_ == cursor_widget) {
    return;
  }
  clear_clip_boundary_cursor();
  static const QCursor clip_cursor(simple_icon(QStringLiteral("clip"), QColor(235, 240, 248)).pixmap(20, 20));
  cursor_widget->setCursor(clip_cursor);
  clip_cursor_widget_ = cursor_widget;
}

void LayerListWidget::clear_clip_boundary_cursor() {
  if (!clip_cursor_widget_.isNull()) {
    clip_cursor_widget_->unsetCursor();
  }
  clip_cursor_widget_.clear();
}

QWidget* LayerListWidget::selection_load_cursor_hit(QPoint global_position) const {
  // The clip cursor (Alt over a row boundary) wins: a press there toggles clipping first.
  if (!clip_cursor_widget_.isNull() || drop_in_progress_ || visibility_only_ || !isEnabled() ||
      !viewport()->isVisible()) {
    return nullptr;
  }
  const auto viewport_pos = viewport()->mapFromGlobal(global_position);
  if (!viewport()->rect().contains(viewport_pos)) {
    return nullptr;
  }
  auto* hit_item = itemAt(viewport_pos);
  if (hit_item == nullptr) {
    return nullptr;
  }
  const auto hit = ctrl_click_hit(hit_item, viewport_pos);
  return hit.has_value() ? hit->second : nullptr;
}

bool LayerListWidget::handle_clip_boundary_press(QPoint viewport_position, Qt::KeyboardModifiers modifiers) {
  if ((modifiers & Qt::AltModifier) == 0 || !clip_boundary_toggle_ || !clip_boundary_can_toggle_ ||
      drop_in_progress_) {
    return false;
  }
  const auto hit = clip_boundary_hit(viewport_position);
  if (!hit.has_value() || !clip_boundary_can_toggle_(hit->upper, hit->lower)) {
    return false;
  }
  clear_clip_boundary_cursor();
  // Deferred: the toggle rebuilds the layer rows, and this press may originate
  // from a row child's event filter.
  QTimer::singleShot(0, this, [this, upper = hit->upper] {
    if (clip_boundary_toggle_) {
      clip_boundary_toggle_(upper);
    }
  });
  return true;
}

void LayerListWidget::set_visibility_isolate_callback(std::function<void(LayerId)> callback) {
  visibility_isolate_callback_ = std::move(callback);
}

void LayerListWidget::set_visibility_sweep_callback(
    std::function<void(LayerId, bool, std::uint64_t)> callback) {
  visibility_sweep_callback_ = std::move(callback);
}

void LayerListWidget::set_effect_visibility_sweep_callback(
    std::function<void(LayerId, int, std::size_t, bool, std::uint64_t)> callback) {
  effect_visibility_sweep_callback_ = std::move(callback);
}

void LayerListWidget::set_visibility_only(bool visibility_only) {
  if (visibility_only_ == visibility_only) {
    return;
  }
  visibility_only_ = visibility_only;
  // Nothing half-started (a drag candidate, a pending selection) survives the switch.
  end_visibility_sweep();
  row_widget_drag_candidate_ = false;
  pending_single_select_on_release_ = false;
  drag_anchor_layer_id_.reset();
}

QToolButton* LayerListWidget::layer_eye_column_hit(QWidget* watched, QPoint viewport_pos, QRect* column) const {
  if (watched == nullptr || !(watched == viewport() || viewport()->isAncestorOf(watched))) {
    return nullptr;
  }
  auto* item = itemAt(viewport_pos);
  auto* row_widget = item != nullptr ? itemWidget(item) : nullptr;
  if (row_widget == nullptr || (watched != viewport() && watched != row_widget && !row_widget->isAncestorOf(watched))) {
    return nullptr;
  }
  // The badges, mask links and nested-row buttons own their presses; the eye column only
  // holds the eye and the main line's empty space around it.
  if (watched->objectName() != QLatin1String("layerVisibilityCheck") &&
      layer_row_button_owns_clicks(watched->objectName())) {
    return nullptr;
  }
  auto* main_row = row_widget->findChild<QWidget*>(QStringLiteral("layerMainRow"), Qt::FindDirectChildrenOnly);
  auto* eye = main_row != nullptr ? main_row->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck")) : nullptr;
  if (eye == nullptr || eye->isHidden()) {
    return nullptr;
  }
  // Half the row layout's 4 px spacing past the eye: the next control (folder indent,
  // disclosure arrow, clip badge or thumbnail) starts after that.
  constexpr int kEyeColumnTrailingSlack = 2;
  const auto main_top_left = viewport()->mapFromGlobal(main_row->mapToGlobal(QPoint(0, 0)));
  const auto eye_left = viewport()->mapFromGlobal(eye->mapToGlobal(QPoint(0, 0))).x();
  const QRect eye_column(main_top_left.x(), main_top_left.y(),
                         eye_left + eye->width() + kEyeColumnTrailingSlack - main_top_left.x(), main_row->height());
  if (watched != eye && !eye_column.contains(viewport_pos)) {
    return nullptr;
  }
  if (column != nullptr) {
    *column = eye_column;
  }
  return eye;
}

bool LayerListWidget::handle_visibility_eye_press(QToolButton* eye_button, QPoint viewport_pos,
                                                  Qt::KeyboardModifiers modifiers) {
  auto* item = itemAt(viewport_pos);
  if (item == nullptr) {
    return false;
  }
  const auto id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
  if (id == 0) {
    return false;
  }
  if ((modifiers & Qt::AltModifier) != 0) {
    if (!visibility_isolate_callback_) {
      return false;
    }
    // Deferred: isolation rebuilds the layer rows, deleting the pressed button.
    QTimer::singleShot(0, this, [this, id] {
      if (visibility_isolate_callback_) {
        visibility_isolate_callback_(id);
      }
    });
    return true;
  }
  if (eye_button == nullptr || !visibility_sweep_callback_) {
    return false;
  }
  // The whole sweep applies the state the first toggle produces, so the toggle
  // happens on press (not the button's usual click-on-release).
  constexpr int kSweepColumnSlack = 8;
  const auto button_top_left = viewport()->mapFromGlobal(eye_button->mapToGlobal(QPoint(0, 0)));
  visibility_sweep_active_ = true;
  visibility_sweep_target_visible_ = !eye_button->isChecked();
  visibility_sweep_min_x_ = button_top_left.x() - kSweepColumnSlack;
  visibility_sweep_max_x_ = button_top_left.x() + eye_button->width() + kSweepColumnSlack;
  visibility_sweep_last_viewport_pos_ = viewport_pos;
  visibility_sweep_pointer_ = viewport_pos;
  visibility_swept_ids_ = {id};
  // A press inside a hidden folder sweeps the dimmed eyes there too; any other press leaves
  // them alone (sweep_visibility_to).
  visibility_sweep_from_dimmed_ = eye_button->property("layerEyeDimmed").toBool();
  const auto gesture = ++visibility_sweep_gesture_;
  // A group toggle replaces every row, destroying the pressed eye and Qt's
  // implicit mouse grab with it. Keep delivery on the persistent viewport for
  // the entire gesture, including its release outside the list.
  viewport()->grabMouse();
  // Deferred: a folder toggle rebuilds the layer rows, deleting the pressed button.
  QTimer::singleShot(0, this, [this, id, gesture, visible = visibility_sweep_target_visible_] {
    if (visibility_sweep_callback_) {
      visibility_sweep_callback_(id, visible, gesture);
    }
  });
  return true;
}

bool LayerListWidget::handle_effect_eye_press(QWidget* eye_button, const QMouseEvent* event) {
  auto* button = qobject_cast<QToolButton*>(eye_button);
  auto* entry_row = eye_button->parentWidget();
  // A locked layer's eye is disabled; this filter still sees its press.
  if (button == nullptr || !button->isEnabled() || entry_row == nullptr || !effect_visibility_sweep_callback_ ||
      entry_row->objectName() != QLatin1String("layerEffectEntryRow")) {
    return false;
  }
  const auto viewport_pos = viewport()->mapFromGlobal(eye_button->mapToGlobal(event->pos()));
  auto* item = itemAt(viewport_pos);
  const auto id = item != nullptr ? static_cast<LayerId>(item->data(kLayerIdRole).toULongLong()) : LayerId{0};
  if (id == 0) {
    return false;
  }
  const SweptEffect pressed{id, entry_row->property("layerEffectKind").toInt(),
                            static_cast<std::size_t>(entry_row->property("layerEffectIndex").toULongLong())};
  // Like the layer eyes: the toggle happens on press and its state is the whole sweep's.
  constexpr int kSweepColumnSlack = 8;
  const auto button_top_left = viewport()->mapFromGlobal(eye_button->mapToGlobal(QPoint(0, 0)));
  visibility_sweep_active_ = true;
  visibility_sweep_effects_ = true;
  visibility_sweep_target_visible_ = !button->isChecked();
  visibility_sweep_min_x_ = button_top_left.x() - kSweepColumnSlack;
  visibility_sweep_max_x_ = button_top_left.x() + eye_button->width() + kSweepColumnSlack;
  visibility_sweep_last_viewport_pos_ = viewport_pos;
  visibility_sweep_pointer_ = viewport_pos;
  visibility_swept_effects_ = {pressed};
  const auto gesture = ++effect_sweep_gesture_;
  // Each effect change replaces every row, destroying the pressed eye and Qt's
  // implicit mouse grab with it: the viewport takes the rest of the gesture.
  viewport()->grabMouse();
  QTimer::singleShot(0, this, [this, pressed, gesture, visible = visibility_sweep_target_visible_] {
    if (effect_visibility_sweep_callback_) {
      effect_visibility_sweep_callback_(pressed.layer, pressed.effect, pressed.index, visible, gesture);
    }
  });
  return true;
}

void LayerListWidget::sweep_effect_eyes(int span_top, int span_bottom) {
  for (int i = 0; i < count(); ++i) {
    auto* candidate = item(i);
    if (candidate == nullptr) {
      continue;
    }
    const auto rect = visualItemRect(candidate);
    if (rect.bottom() < span_top || rect.top() > span_bottom) {
      continue;
    }
    const auto candidate_id = static_cast<LayerId>(candidate->data(kLayerIdRole).toULongLong());
    auto* row_widget = itemWidget(candidate);
    if (candidate_id == 0 || row_widget == nullptr) {
      continue;
    }
    for (auto* entry_row : row_widget->findChildren<QWidget*>(QStringLiteral("layerEffectEntryRow"))) {
      const auto entry_top = viewport()->mapFromGlobal(entry_row->mapToGlobal(QPoint(0, 0))).y();
      if (entry_top + entry_row->height() - 1 < span_top || entry_top > span_bottom) {
        continue;
      }
      auto* eye = entry_row->findChild<QToolButton*>(QStringLiteral("layerEffectVisibilityButton"));
      if (eye == nullptr || !eye->isEnabled()) {
        continue;  // a locked layer's effects
      }
      // A row at another folder depth indents its eyes out of the pressed column: the
      // pointer passes beside them, not over them.
      const auto eye_left = viewport()->mapFromGlobal(eye->mapToGlobal(QPoint(0, 0))).x();
      if (eye_left > visibility_sweep_max_x_ || eye_left + eye->width() < visibility_sweep_min_x_) {
        continue;
      }
      const SweptEffect swept{candidate_id, entry_row->property("layerEffectKind").toInt(),
                              static_cast<std::size_t>(entry_row->property("layerEffectIndex").toULongLong())};
      if (std::find(visibility_swept_effects_.begin(), visibility_swept_effects_.end(), swept) !=
          visibility_swept_effects_.end()) {
        continue;  // crossed already: backtracking over it changes nothing
      }
      visibility_swept_effects_.push_back(swept);
      if (eye->isChecked() == visibility_sweep_target_visible_) {
        continue;  // already in the sweep's state
      }
      // Deferred: the change rebuilds the rows this loop is walking.
      QTimer::singleShot(0, this, [this, swept, gesture = effect_sweep_gesture_,
                                   visible = visibility_sweep_target_visible_] {
        if (effect_visibility_sweep_callback_) {
          effect_visibility_sweep_callback_(swept.layer, swept.effect, swept.index, visible, gesture);
        }
      });
    }
  }
}

bool LayerListWidget::handle_visibility_sweep_move(QPoint viewport_position, const QMouseEvent* event) {
  if (!visibility_sweep_active_) {
    return false;
  }
  if ((event->buttons() & Qt::LeftButton) == 0) {
    // A release outside the list can slip past the release branches; never let
    // a stale sweep keep eating moves or suppressing selection.
    end_visibility_sweep();
    return false;
  }
  visibility_sweep_pointer_ = viewport_position;
  update_visibility_sweep_auto_scroll();
  sweep_visibility_to(viewport_position);
  return true;
}

void LayerListWidget::sweep_visibility_to(QPoint viewport_position) {
  // Only rows on screen can be crossed: a pointer past the list's edge sweeps to
  // the edge, and the autoscroll brings the next rows under it (#407).
  const auto y = std::clamp(viewport_position.y(), 0, std::max(0, viewport()->height() - 1));
  const auto span_top = std::min(visibility_sweep_last_viewport_pos_.y(), y);
  const auto span_bottom = std::max(visibility_sweep_last_viewport_pos_.y(), y);
  visibility_sweep_last_viewport_pos_ = QPoint(viewport_position.x(), y);
  // Past the top or bottom edge, still over the list's width, the column test is
  // off: the pointer drifts sideways while it holds the list scrolling.
  const bool past_edge = y != viewport_position.y() && viewport_position.x() >= 0 &&
                         viewport_position.x() < viewport()->width();
  if (!past_edge &&
      (viewport_position.x() < visibility_sweep_min_x_ || viewport_position.x() > visibility_sweep_max_x_)) {
    return;
  }
  if (visibility_sweep_effects_) {
    sweep_effect_eyes(span_top, span_bottom);
    return;
  }
  for (int i = 0; i < count(); ++i) {
    auto* candidate = item(i);
    if (candidate == nullptr) {
      continue;
    }
    const auto rect = visualItemRect(candidate);
    if (rect.bottom() < span_top || rect.top() > span_bottom) {
      continue;
    }
    const auto candidate_id = static_cast<LayerId>(candidate->data(kLayerIdRole).toULongLong());
    if (candidate_id == 0 || std::find(visibility_swept_ids_.begin(), visibility_swept_ids_.end(), candidate_id) !=
                                 visibility_swept_ids_.end()) {
      continue;
    }
    auto* row_widget = itemWidget(candidate);
    auto* eye =
        row_widget != nullptr ? row_widget->findChild<QToolButton*>(QStringLiteral("layerVisibilityCheck")) : nullptr;
    if (eye == nullptr || !eye->isEnabled() ||
        (!visibility_sweep_from_dimmed_ && eye->property("layerEyeDimmed").toBool())) {
      // A sweep that started on a showing row passes over the dimmed eyes inside a hidden
      // folder, so hiding a folder and dragging on keeps what is in it. Not marked swept: a
      // later pass may reach it once the folder has been revealed.
      continue;
    }
    visibility_swept_ids_.push_back(candidate_id);
    QTimer::singleShot(0, this, [this, candidate_id, gesture = visibility_sweep_gesture_,
                                 visible = visibility_sweep_target_visible_] {
      if (visibility_sweep_callback_) {
        visibility_sweep_callback_(candidate_id, visible, gesture);
      }
    });
  }
}

void LayerListWidget::update_visibility_sweep_auto_scroll() {
  auto* scroll_bar = verticalScrollBar();
  if (scroll_bar == nullptr || scroll_bar->maximum() <= scroll_bar->minimum()) {
    stop_auto_scroll();
    return;
  }
  // Only at or past the edge: an eye in the first or last visible row must not
  // start scrolling the moment the press moves.
  constexpr int kSweepAutoScrollMargin = 4;
  const auto x = visibility_sweep_pointer_.x();
  const auto y = visibility_sweep_pointer_.y();
  const bool over_list_width = x >= 0 && x < viewport()->width();
  int direction = 0;
  if (over_list_width && y < kSweepAutoScrollMargin && scroll_bar->value() > scroll_bar->minimum()) {
    direction = -1;
  } else if (over_list_width && y >= viewport()->height() - kSweepAutoScrollMargin &&
             scroll_bar->value() < scroll_bar->maximum()) {
    direction = 1;
  }
  if (direction == 0) {
    stop_auto_scroll();
    return;
  }
  auto_scroll_direction_ = direction;
  if (!auto_scroll_timer_.isActive()) {
    auto_scroll_timer_.start(90, this);
  }
}

void LayerListWidget::end_visibility_sweep() {
  const auto was_active = visibility_sweep_active_;
  visibility_sweep_active_ = false;
  visibility_sweep_target_visible_ = false;
  visibility_sweep_min_x_ = 0;
  visibility_sweep_max_x_ = 0;
  visibility_sweep_last_viewport_pos_ = QPoint();
  visibility_sweep_pointer_ = QPoint();
  visibility_swept_ids_.clear();
  visibility_sweep_from_dimmed_ = false;
  visibility_sweep_effects_ = false;
  visibility_swept_effects_.clear();
  if (was_active) {
    stop_auto_scroll();
  }
  if (was_active && QWidget::mouseGrabber() == viewport()) {
    viewport()->releaseMouse();
  }
}

void LayerListWidget::set_ctrl_click_callback(
    std::function<void(QListWidgetItem*, LayerCtrlClickTarget, Qt::KeyboardModifiers)> callback) {
  ctrl_click_callback_ = std::move(callback);
}

void LayerListWidget::set_thumbnail_click_callback(
    std::function<void(QListWidgetItem*, LayerCtrlClickTarget, Qt::KeyboardModifiers)> callback) {
  thumbnail_click_callback_ = std::move(callback);
}

void LayerListWidget::set_item_double_click_callback(std::function<void(QListWidgetItem*)> callback) {
  item_double_click_callback_ = std::move(callback);
}

void LayerListWidget::set_content_thumbnail_double_click_callback(
    std::function<void(QListWidgetItem*)> callback) {
  content_thumbnail_double_click_callback_ = std::move(callback);
}

void LayerListWidget::set_mask_thumbnail_double_click_callback(
    std::function<void(QListWidgetItem*, LayerCtrlClickTarget)> callback) {
  mask_thumbnail_double_click_callback_ = std::move(callback);
}

void LayerListWidget::set_smart_filter_double_click_callback(
    std::function<void(QListWidgetItem*, std::size_t)> callback) {
  smart_filter_double_click_callback_ = std::move(callback);
}

void LayerListWidget::set_layer_effect_double_click_callback(
    std::function<void(QListWidgetItem*, int, std::size_t)> callback) {
  layer_effect_double_click_callback_ = std::move(callback);
}

bool LayerListWidget::drop_in_progress() const noexcept {
  return drop_in_progress_;
}

void LayerListWidget::set_drag_blocked(bool blocked) {
  // Only lifting a block ends its swallowing: every rebuild calls this, and a
  // rebuild during a modifier click must keep that click's suppression.
  if (drag_blocked_ && !blocked) {
    suppress_drag_select_until_release_ = false;
  }
  drag_blocked_ = blocked;
}

void LayerListWidget::set_drag_blocked_callback(std::function<void()> callback) {
  drag_blocked_callback_ = std::move(callback);
}

void LayerListWidget::set_escape_callback(std::function<void()> callback) {
  escape_callback_ = std::move(callback);
}

void LayerListWidget::set_ctrl_enter_callback(std::function<bool(QKeyEvent*)> callback) {
  ctrl_enter_callback_ = std::move(callback);
}

void LayerListWidget::set_row_pick_callback(std::function<void()> callback) {
  row_pick_callback_ = std::move(callback);
}

void LayerListWidget::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Escape && event->modifiers() == Qt::NoModifier && !event->isAutoRepeat() &&
      escape_callback_) {
    escape_callback_();
    event->accept();
    return;
  }
  if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
      (event->modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier && ctrl_enter_callback_ &&
      ctrl_enter_callback_(event)) {
    event->accept();
    return;
  }
  QListWidget::keyPressEvent(event);
}

std::optional<LayerDropRequest> LayerListWidget::take_drop_request() {
  auto request = std::move(pending_drop_request_);
  pending_drop_request_.reset();
  return request;
}

std::optional<LayerListWidget::LayerMaskDropRequest> LayerListWidget::take_mask_drop_request() {
  auto request = std::move(pending_mask_drop_request_);
  pending_mask_drop_request_.reset();
  return request;
}

void LayerListWidget::set_file_drop_paths_callback(std::function<QStringList(const QMimeData*)> callback) {
  file_drop_paths_callback_ = std::move(callback);
}

std::optional<LayerListWidget::LayerFileDropRequest> LayerListWidget::take_file_drop_request() {
  auto request = std::move(pending_file_drop_request_);
  pending_file_drop_request_.reset();
  return request;
}

bool LayerListWidget::is_layer_drag(const QMimeData* mime_data) const {
  return !dragged_layer_ids_.empty() || !layer_ids_from_mime_data(mime_data).empty();
}

void LayerListWidget::accept_file_drag(QDropEvent* event) {
  if ((event->possibleActions() & Qt::CopyAction) != 0) {
    event->setDropAction(Qt::CopyAction);
    event->accept();
  } else {
    event->acceptProposedAction();
  }
}

QPoint LayerListWidget::drop_viewport_position(const QDropEvent& event) const {
  const auto event_position = event.position().toPoint();
  auto position = drop_event_uses_viewport_coordinates_ ? event_position : viewport()->mapFrom(this, event_position);
  if (!viewport()->rect().contains(position)) {
    const auto viewport_position = viewport()->mapFrom(this, event_position);
    if (viewport()->rect().contains(viewport_position)) {
      position = viewport_position;
    }
  }
  return position;
}

void LayerListWidget::set_attaching_rows(bool attaching) {
  if (attaching_rows_ == attaching) {
    return;
  }
  attaching_rows_ = attaching;
  if (!attaching) {
    updateEditorGeometries();
  }
}

void LayerListWidget::updateEditorGeometries() {
  if (!attaching_rows_) {
    QListWidget::updateEditorGeometries();
  }
}

void LayerListWidget::refresh_row_widths() {
  if (updating_row_widths_) {
    return;
  }

  install_scroll_bar_container_event_filters();
  updating_row_widths_ = true;
  const auto viewport_width = viewport() != nullptr ? viewport()->width() : width();
  for (int row_index = 0; row_index < count(); ++row_index) {
    auto* layer_item = item(row_index);
    auto* row_widget = layer_item != nullptr ? itemWidget(layer_item) : nullptr;
    if (layer_item == nullptr || row_widget == nullptr) {
      continue;
    }

    const auto current_size = layer_item->sizeHint();
    const auto row_size = row_widget->sizeHint();
    // The minimum, not the hint: a row with every badge folds its lock badges to fit the panel
    // (LayerRowLockStrip) and scrolls sideways only past that (the #494 follow-up).
    const auto target_width = std::max(viewport_width, row_widget->minimumSizeHint().width());
    const auto target_height = current_size.height() > 0 ? current_size.height() : std::max(1, row_size.height());
    const QSize next_size(target_width, target_height);
    if (current_size != next_size) {
      layer_item->setSizeHint(next_size);
    }
  }
  updating_row_widths_ = false;
  update_row_viewport_masks();
  schedule_row_viewport_mask_update();
}

void LayerListWidget::schedule_row_viewport_mask_update() {
  if (row_mask_update_pending_) {
    return;
  }
  row_mask_update_pending_ = true;
  QTimer::singleShot(0, this, [this] {
    row_mask_update_pending_ = false;
    update_row_viewport_masks();
  });
}

void LayerListWidget::update_row_viewport_masks() {
  auto* view = viewport();
  if (view == nullptr) {
    return;
  }
  // The scroll bars live in QAbstractScrollArea's own container widgets,
  // siblings of the viewport rather than ancestors of the rows, so their
  // rects are mapped through global coordinates. (mapFrom(scroll bar parent)
  // was not an ancestor mapping: Qt warned once per row per call, 140k
  // formatted stderr writes in one short session on a 2000-layer document,
  // September 2026.)
  std::vector<QRect> scroll_rects_in_viewport;
  for (auto* scroll_bar : {verticalScrollBar(), horizontalScrollBar()}) {
    if (scroll_bar == nullptr || !scroll_bar->isVisible() || scroll_bar->maximum() <= scroll_bar->minimum() ||
        scroll_bar->width() <= 0 || scroll_bar->height() <= 0) {
      continue;
    }
    scroll_bar->raise();
    scroll_rects_in_viewport.emplace_back(view->mapFromGlobal(scroll_bar->mapToGlobal(QPoint(0, 0))),
                                          scroll_bar->size());
  }
  const auto viewport_rect = view->rect();
  for (int row_index = 0; row_index < count(); ++row_index) {
    auto* layer_item = item(row_index);
    auto* row_widget = layer_item != nullptr ? itemWidget(layer_item) : nullptr;
    if (row_widget == nullptr) {
      continue;
    }
    // Rows are children of the viewport, so geometry() is already in
    // viewport coordinates. Rows outside it are not painted at all; they get
    // their mask when a scroll brings them in (scrollContentsBy re-runs this),
    // which keeps a scroll on a thousands-of-rows list proportional to the
    // visible rows instead of the whole document.
    const auto row_rect = row_widget->geometry();
    if (!row_rect.intersects(viewport_rect)) {
      continue;
    }
    const auto row_origin = row_rect.topLeft();
    QRegion mask(row_widget->rect().intersected(viewport_rect.translated(-row_origin)));
    bool overlaps_scroll_bar = false;
    for (const auto& scroll_rect : scroll_rects_in_viewport) {
      if (scroll_rect.intersects(row_rect)) {
        overlaps_scroll_bar = true;
        mask = mask.subtracted(QRegion(scroll_rect.translated(-row_origin)));
      }
    }
    if (overlaps_scroll_bar || !viewport_rect.contains(row_rect)) {
      row_widget->setMask(mask);
    } else {
      row_widget->clearMask();
    }
  }
}

QScrollBar* LayerListWidget::scroll_bar_at_global_position(QPoint global_position) const {
  for (auto* scroll_bar : {verticalScrollBar(), horizontalScrollBar()}) {
    if (scroll_bar == nullptr || !scroll_bar->isVisibleTo(const_cast<LayerListWidget*>(this)) ||
        scroll_bar->maximum() <= scroll_bar->minimum()) {
      continue;
    }
    const QRect global_rect(scroll_bar->mapToGlobal(QPoint(0, 0)), scroll_bar->size());
    if (global_rect.contains(global_position)) {
      return scroll_bar;
    }
  }
  return nullptr;
}

bool LayerListWidget::redirect_mouse_event_to_scroll_bar(QObject* watched, QMouseEvent* event) {
  if (event == nullptr) {
    return false;
  }
  Q_UNUSED(watched);

  auto* scroll_bar = active_redirect_scroll_bar_.data();
  const auto global_position = event->globalPosition().toPoint();
  if (scroll_bar == nullptr) {
    scroll_bar = scroll_bar_at_global_position(global_position);
  }
  if (scroll_bar == nullptr) {
    return false;
  }

  const auto type = event->type();
  if (type == QEvent::MouseButtonPress && event->button() != Qt::LeftButton) {
    return false;
  }
  if (type == QEvent::MouseButtonPress) {
    row_widget_drag_candidate_ = false;
    pending_single_select_on_release_ = false;
    drag_anchor_layer_id_.reset();
    const auto option = scroll_bar_style_option(*scroll_bar);
    const auto local_position = scroll_bar->mapFromGlobal(global_position);
    const auto hit =
        scroll_bar->style()->hitTestComplexControl(QStyle::CC_ScrollBar, &option, local_position, scroll_bar);
    if (hit == QStyle::SC_ScrollBarSlider) {
      active_redirect_scroll_bar_ = scroll_bar;
      scroll_bar_drag_start_global_ = global_position;
      scroll_bar_drag_start_value_ = scroll_bar->value();
      scroll_bar_drag_travel_ = std::max(1, scroll_bar_drag_travel(*scroll_bar, option));
    } else if (hit == QStyle::SC_ScrollBarAddLine) {
      scroll_bar->setValue(std::clamp(scroll_bar->value() + scroll_bar->singleStep(), scroll_bar->minimum(),
                                      scroll_bar->maximum()));
    } else if (hit == QStyle::SC_ScrollBarSubLine) {
      scroll_bar->setValue(std::clamp(scroll_bar->value() - scroll_bar->singleStep(), scroll_bar->minimum(),
                                      scroll_bar->maximum()));
    } else if (hit == QStyle::SC_ScrollBarAddPage) {
      scroll_bar->setValue(std::clamp(scroll_bar->value() + scroll_bar->pageStep(), scroll_bar->minimum(),
                                      scroll_bar->maximum()));
    } else if (hit == QStyle::SC_ScrollBarSubPage) {
      scroll_bar->setValue(std::clamp(scroll_bar->value() - scroll_bar->pageStep(), scroll_bar->minimum(),
                                      scroll_bar->maximum()));
    }
  } else if (active_redirect_scroll_bar_ == nullptr) {
    return false;
  } else if (type == QEvent::MouseMove && (event->buttons() & Qt::LeftButton) != 0) {
    // A scroll step lays out every row on show: the newest point of an event-loop pass is
    // enough. The replay, sent to the list, comes back here.
    if (defer_widget_drag_move(*this, *event)) {
      event->accept();
      return true;
    }
    const auto pixel_delta = scroll_bar->orientation() == Qt::Vertical
                                 ? global_position.y() - scroll_bar_drag_start_global_.y()
                                 : global_position.x() - scroll_bar_drag_start_global_.x();
    const auto range = scroll_bar->maximum() - scroll_bar->minimum();
    auto value_delta = static_cast<int>(std::round(static_cast<double>(pixel_delta) * range /
                                                   std::max(1, scroll_bar_drag_travel_)));
    if (scroll_bar->invertedAppearance()) {
      value_delta = -value_delta;
    }
    scroll_bar->setValue(
        std::clamp(scroll_bar_drag_start_value_ + value_delta, scroll_bar->minimum(), scroll_bar->maximum()));
  }
  if (type == QEvent::MouseButtonRelease && event->button() == Qt::LeftButton) {
    flush_widget_drag_move();  // the rows stop where the pointer is
    active_redirect_scroll_bar_.clear();
    scroll_bar_drag_travel_ = 0;
  }
  event->accept();
  return true;
}

void LayerListWidget::install_scroll_bar_container_event_filters() {
  for (auto* scroll_bar : {verticalScrollBar(), horizontalScrollBar()}) {
    if (scroll_bar == nullptr) {
      continue;
    }
    if (!scroll_bar->property(kLayerScrollBarContainerFilterProperty).toBool()) {
      scroll_bar->setProperty(kLayerScrollBarContainerFilterProperty, true);
      scroll_bar->installEventFilter(this);
    }
    auto* container = scroll_bar->parentWidget();
    if (container == nullptr || container == this || container == viewport() ||
        container->property(kLayerScrollBarContainerFilterProperty).toBool()) {
      continue;
    }
    container->setProperty(kLayerScrollBarContainerFilterProperty, true);
    container->installEventFilter(this);
  }
}

bool LayerListWidget::event(QEvent* event) {
  switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove:
    case QEvent::MouseButtonRelease:
      if (redirect_mouse_event_to_scroll_bar(this, static_cast<QMouseEvent*>(event))) {
        return true;
      }
      break;
    default:
      break;
  }
  if (event->type() == QEvent::Drop) {
    drop_event_uses_viewport_coordinates_ = false;
    dropEvent(static_cast<QDropEvent*>(event));
    drop_event_uses_viewport_coordinates_ = true;
    return event->isAccepted();
  }
  if (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Show ||
      event->type() == QEvent::WindowActivate || event->type() == QEvent::ActivationChange) {
    schedule_row_viewport_mask_update();
  }
  return QListWidget::event(event);
}

bool LayerListWidget::eventFilter(QObject* watched, QEvent* event) {
  // This is an application-wide event filter, so it runs before Qt's
  // disabled-widget gate. When the list is disabled (e.g. a preview dialog holds
  // the document edit lock) we must ignore mouse/wheel interaction ourselves --
  // otherwise clicks still drive selection and double-clicks reopen dialogs,
  // defeating the lock and crashing via reentrant list rebuilds.
  if (!isEnabled()) {
    switch (event->type()) {
      case QEvent::MouseButtonPress:
      case QEvent::MouseButtonDblClick:
      case QEvent::MouseMove:
      case QEvent::MouseButtonRelease:
      case QEvent::Wheel:
        return QListWidget::eventFilter(watched, event);
      default:
        break;
    }
  }
  if (visibility_only_) {
    auto* target = qobject_cast<QWidget*>(watched);
    const bool in_list = target != nullptr && (target == this || isAncestorOf(target));
    const bool scroll_bar = target != nullptr && (qobject_cast<QScrollBar*>(target) != nullptr ||
                                                  qobject_cast<QScrollBar*>(target->parentWidget()) != nullptr);
    if (in_list && !scroll_bar) {
      switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick: {
          auto* mouse_event = static_cast<QMouseEvent*>(event);
          if (redirect_mouse_event_to_scroll_bar(watched, mouse_event)) {
            return true;
          }
          end_visibility_sweep();
          // Plain click and drag-sweep, or Alt-click isolation; nothing else.
          if (mouse_event->button() == Qt::LeftButton &&
              (mouse_event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) == 0) {
            const auto viewport_pos = viewport()->mapFromGlobal(target->mapToGlobal(mouse_event->pos()));
            if (auto* eye = layer_eye_column_hit(target, viewport_pos); eye != nullptr) {
              (void)handle_visibility_eye_press(eye, viewport_pos, mouse_event->modifiers());
            }
          }
          event->accept();
          return true;
        }
        case QEvent::MouseMove: {
          auto* mouse_event = static_cast<QMouseEvent*>(event);
          if (redirect_mouse_event_to_scroll_bar(watched, mouse_event)) {
            return true;
          }
          (void)handle_visibility_sweep_move(viewport()->mapFromGlobal(target->mapToGlobal(mouse_event->pos())),
                                             mouse_event);
          return true;
        }
        case QEvent::MouseButtonRelease:
          if (redirect_mouse_event_to_scroll_bar(watched, static_cast<QMouseEvent*>(event))) {
            return true;
          }
          end_visibility_sweep();
          return true;
        case QEvent::KeyPress:
        case QEvent::KeyRelease:
        case QEvent::ContextMenu:
        case QEvent::DragEnter:
        case QEvent::DragMove:
        case QEvent::Drop:
          event->ignore();
          return true;
        default:
          break;  // wheel scrolling, hover, paint and the rest as usual
      }
    }
  }
  if (!inline_rename_edit_.isNull() && watched == inline_rename_edit_.data()) {
    // The inline rename editor owns its own mouse input (caret placement, text
    // selection): none of the row selection or drag branches below may see it.
    if (event->type() == QEvent::KeyPress) {
      auto* key_event = static_cast<QKeyEvent*>(event);
      if (key_event->key() == Qt::Key_Escape) {
        finish_inline_rename(/*commit=*/false);
        event->accept();
        return true;
      }
      if (key_event->key() == Qt::Key_Return || key_event->key() == Qt::Key_Enter) {
        finish_inline_rename(/*commit=*/true);
        event->accept();
        return true;
      }
    } else if (event->type() == QEvent::FocusOut) {
      // A popup (the edit's own context menu) hands focus back when it closes;
      // every other focus loss is the click-elsewhere commit.
      if (static_cast<QFocusEvent*>(event)->reason() != Qt::PopupFocusReason) {
        finish_inline_rename(/*commit=*/true);
      }
    }
    return false;
  }
  switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove:
    case QEvent::MouseButtonRelease:
      if (redirect_mouse_event_to_scroll_bar(watched, static_cast<QMouseEvent*>(event))) {
        return true;
      }
      break;
    default:
      break;
  }
  if (event->type() == QEvent::Wheel) {
    auto* wheel_event = static_cast<QWheelEvent*>(event);
    if (wheel_event_targets_list(watched, *wheel_event) && handle_wheel_event(wheel_event)) {
      return true;
    }
  }
  if (event->type() == QEvent::ToolTip) {
    // The eye's tooltip covers its whole column, like its press (local-076).
    auto* widget = qobject_cast<QWidget*>(watched);
    if (widget != nullptr && widget->objectName() != QLatin1String("layerVisibilityCheck")) {
      auto* help_event = static_cast<QHelpEvent*>(event);
      const auto viewport_pos = viewport()->mapFromGlobal(help_event->globalPos());
      QRect column;
      if (auto* eye = layer_eye_column_hit(widget, viewport_pos, &column); eye != nullptr) {
        const QRect widget_column(widget->mapFromGlobal(viewport()->mapToGlobal(column.topLeft())), column.size());
        QToolTip::showText(help_event->globalPos(), eye->toolTip(), widget, widget_column);
        return true;
      }
    }
  }
  if (event->type() == QEvent::MouseButtonPress) {
    auto* mouse_event = static_cast<QMouseEvent*>(event);
    auto* widget = qobject_cast<QWidget*>(watched);
    end_visibility_sweep();
    if (widget != nullptr && mouse_event->button() == Qt::LeftButton &&
        handle_clip_boundary_press(viewport()->mapFromGlobal(widget->mapToGlobal(mouse_event->pos())),
                                   mouse_event->modifiers())) {
      event->accept();
      return true;
    }
    if (widget != nullptr && mouse_event->button() == Qt::LeftButton &&
        (mouse_event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) == 0) {
      // The whole eye column toggles, not just the button (local-076).
      const auto viewport_pos = viewport()->mapFromGlobal(widget->mapToGlobal(mouse_event->pos()));
      if (auto* eye = layer_eye_column_hit(widget, viewport_pos);
          eye != nullptr && handle_visibility_eye_press(eye, viewport_pos, mouse_event->modifiers())) {
        event->accept();
        return true;
      }
    }
    if (widget != nullptr && mouse_event->button() == Qt::LeftButton &&
        widget->objectName() == QLatin1String("layerEffectVisibilityButton") &&
        (mouse_event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) == 0 &&
        handle_effect_eye_press(widget, mouse_event)) {
      event->accept();
      return true;
    }
    if (widget != nullptr && mouse_event->button() == Qt::LeftButton &&
        (mouse_event->modifiers() & Qt::ControlModifier) != 0 &&
        widget->objectName() != QStringLiteral("layerMaskLinkButton") &&
        widget->objectName() != QStringLiteral("layerVectorMaskLinkButton")) {
      const auto viewport_pos = viewport()->mapFromGlobal(widget->mapToGlobal(mouse_event->pos()));
      auto* item = itemAt(viewport_pos);
      const auto target = item != nullptr ? ctrl_click_target(item, viewport_pos) : std::nullopt;
      if (item != nullptr && target.has_value() && ctrl_click_callback_) {
        suppress_drag_select_until_release_ = true;
        ctrl_click_callback_(item, *target, mouse_event->modifiers());
        event->accept();
        return true;
      }
      if (item != nullptr) {
        if ((mouse_event->modifiers() & Qt::ShiftModifier) != 0) {
          select_range_to_item(item, /*additive=*/true);
        } else {
          toggle_ctrl_selection(item);
        }
        event->accept();
        return true;
      }
    } else if (widget != nullptr && mouse_event->button() == Qt::LeftButton &&
               (mouse_event->modifiers() & Qt::ShiftModifier) != 0 &&
               !layer_row_button_owns_clicks(widget->objectName())) {
      const auto viewport_pos = viewport()->mapFromGlobal(widget->mapToGlobal(mouse_event->pos()));
      if (auto* item = itemAt(viewport_pos); item != nullptr) {
        if (const auto target = ctrl_click_target(item, viewport_pos);
            target.has_value() && *target != LayerCtrlClickTarget::ContentThumbnail &&
            thumbnail_click_callback_) {
          suppress_drag_select_until_release_ = true;
          thumbnail_click_callback_(item, *target, mouse_event->modifiers());
          event->accept();
          return true;
        }
        select_range_to_item(item);
        event->accept();
        return true;
      }
    } else if (widget != nullptr && mouse_event->button() == Qt::LeftButton &&
               (mouse_event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) == 0 &&
               !layer_row_button_owns_clicks(widget->objectName()) &&
               !widget->property("layerBackgroundBadge").toBool()) {
      const auto viewport_pos = viewport()->mapFromGlobal(widget->mapToGlobal(mouse_event->pos()));
      if (auto* item = itemAt(viewport_pos); item != nullptr) {
        begin_single_drag_item(item);
        if (const auto target = ctrl_click_target(item, viewport_pos); target.has_value() && thumbnail_click_callback_) {
          thumbnail_click_callback_(item, *target, mouse_event->modifiers());
        }
        drag_start_position_ = viewport_pos;
        row_widget_drag_candidate_ = true;
        event->accept();
        return true;
      }
    }
  } else if (event->type() == QEvent::MouseButtonDblClick) {
    auto* mouse_event = static_cast<QMouseEvent*>(event);
    auto* widget = qobject_cast<QWidget*>(watched);
    end_visibility_sweep();
    if (widget != nullptr && mouse_event->button() == Qt::LeftButton) {
      // Rapid eye clicks arrive as press/dblclick pairs; treat the dblclick as
      // another press so every click toggles.
      if ((mouse_event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) == 0) {
        const auto viewport_pos = viewport()->mapFromGlobal(widget->mapToGlobal(mouse_event->pos()));
        if (auto* eye = layer_eye_column_hit(widget, viewport_pos);
            eye != nullptr && handle_visibility_eye_press(eye, viewport_pos, mouse_event->modifiers())) {
          event->accept();
          return true;
        }
      }
      if (widget->objectName() == QLatin1String("layerEffectVisibilityButton") &&
          (mouse_event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) == 0 &&
          handle_effect_eye_press(widget, mouse_event)) {
        event->accept();
        return true;
      }
      if (!layer_row_button_owns_clicks(widget->objectName()) &&
          !widget->property("layerBackgroundBadge").toBool()) {
        const auto viewport_pos = viewport()->mapFromGlobal(widget->mapToGlobal(mouse_event->pos()));
        if (handle_item_double_click(itemAt(viewport_pos), viewport_pos)) {
          event->accept();
          return true;
        }
      }
    }
  } else if (event->type() == QEvent::MouseMove) {
    auto* mouse_event = static_cast<QMouseEvent*>(event);
    auto* widget = qobject_cast<QWidget*>(watched);
    if (widget != nullptr &&
        handle_visibility_sweep_move(viewport()->mapFromGlobal(widget->mapToGlobal(mouse_event->pos())),
                                     mouse_event)) {
      event->accept();
      return true;
    }
    if (widget != nullptr && mouse_event->buttons() == Qt::NoButton) {
      update_clip_boundary_cursor(widget, viewport()->mapFromGlobal(widget->mapToGlobal(mouse_event->pos())),
                                  mouse_event->modifiers());
    }
    if (widget != nullptr && (widget == viewport() || viewport()->isAncestorOf(widget))) {
      selection_load_cursor_.watch_modifier_keys(true);
      selection_load_cursor_.update(widget->mapToGlobal(mouse_event->pos()),
                                    mouse_event->buttons() == Qt::NoButton ? mouse_event->modifiers()
                                                                           : Qt::NoModifier);
    } else if (selection_load_cursor_.widget() != nullptr) {
      selection_load_cursor_.clear();
    }
    if (row_widget_drag_candidate_ && widget != nullptr && (mouse_event->buttons() & Qt::LeftButton) != 0) {
      const auto viewport_pos = viewport()->mapFromGlobal(widget->mapToGlobal(mouse_event->pos()));
      if ((viewport_pos - drag_start_position_).manhattanLength() >= QApplication::startDragDistance()) {
        row_widget_drag_candidate_ = false;
        startDrag(Qt::MoveAction);
        event->accept();
        return true;
      }
    }
  } else if (event->type() == QEvent::MouseButtonRelease) {
    end_visibility_sweep();
    row_widget_drag_candidate_ = false;
    suppress_drag_select_until_release_ = false;
    finish_pending_single_select();
    drag_anchor_layer_id_.reset();
  } else if (event->type() == QEvent::Leave) {
    if (!clip_cursor_widget_.isNull() && watched == clip_cursor_widget_) {
      clear_clip_boundary_cursor();
    }
  }
  return QListWidget::eventFilter(watched, event);
}

bool LayerListWidget::nativeEventFilter(const QByteArray& event_type, void* message, qintptr* result) {
  Q_UNUSED(event_type);

#ifdef Q_OS_WIN
  if (message == nullptr || dragged_layer_ids_.empty()) {
    return false;
  }

  const auto* native_message = static_cast<MSG*>(message);
  if (native_message->message != WM_MOUSEWHEEL && native_message->message != WM_MOUSEHWHEEL) {
    return false;
  }
  if (!global_position_targets_list(QCursor::pos())) {
    return false;
  }

  const auto primary_delta = GET_WHEEL_DELTA_WPARAM(native_message->wParam);
  if (primary_delta == 0 || !scroll_by_wheel_delta(primary_delta, false)) {
    return false;
  }
  if (result != nullptr) {
    *result = 0;
  }
  return true;
#else
  Q_UNUSED(message);
  Q_UNUSED(result);
  return false;
#endif
}

void LayerListWidget::setSelection(const QRect& rect, QItemSelectionModel::SelectionFlags command) {
  // An eye sweep owns the whole press-drag; the base view must not turn the
  // held button into a rubber-band selection.
  if (visibility_sweep_active_) {
    return;
  }
  if (drag_selection_locked()) {
    keep_drag_anchor_selected();
    return;
  }
  if (suppress_drag_select_until_release_) {
    return;
  }
  QListWidget::setSelection(rect, command);
}

bool LayerListWidget::viewportEvent(QEvent* event) {
  if (event->type() == QEvent::UngrabMouse || event->type() == QEvent::Hide ||
      event->type() == QEvent::WindowDeactivate ||
      (event->type() == QEvent::EnabledChange && !viewport()->isEnabled())) {
    end_visibility_sweep();
  }
  switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::MouseMove:
    case QEvent::MouseButtonRelease:
      if (redirect_mouse_event_to_scroll_bar(viewport(), static_cast<QMouseEvent*>(event))) {
        return true;
      }
      break;
    default:
      break;
  }
  if (event->type() == QEvent::Drop) {
    drop_event_uses_viewport_coordinates_ = true;
    dropEvent(static_cast<QDropEvent*>(event));
    return event->isAccepted();
  }
  if (event->type() == QEvent::Wheel) {
    if (handle_wheel_event(static_cast<QWheelEvent*>(event))) {
      return true;
    }
  }
  if (event->type() == QEvent::MouseButtonPress) {
    auto* mouse_event = static_cast<QMouseEvent*>(event);
    end_visibility_sweep();
    if (mouse_event->button() == Qt::LeftButton &&
        handle_clip_boundary_press(mouse_event->pos(), mouse_event->modifiers())) {
      event->accept();
      return true;
    }
    if (mouse_event->button() == Qt::LeftButton && (mouse_event->modifiers() & Qt::ControlModifier) != 0) {
      auto* item = itemAt(mouse_event->pos());
      const auto target = item != nullptr ? ctrl_click_target(item, mouse_event->pos()) : std::nullopt;
      if (item != nullptr && target.has_value() && ctrl_click_callback_) {
        suppress_drag_select_until_release_ = true;
        ctrl_click_callback_(item, *target, mouse_event->modifiers());
        event->accept();
        return true;
      }
      if (item != nullptr && (mouse_event->modifiers() & Qt::ShiftModifier) != 0) {
        select_range_to_item(item, /*additive=*/true);
        event->accept();
        return true;
      }
    } else if (mouse_event->button() == Qt::LeftButton && (mouse_event->modifiers() & Qt::ShiftModifier) != 0) {
      if (auto* item = itemAt(mouse_event->pos()); item != nullptr) {
        if (const auto target = ctrl_click_target(item, mouse_event->pos());
            target.has_value() && *target != LayerCtrlClickTarget::ContentThumbnail &&
            thumbnail_click_callback_) {
          suppress_drag_select_until_release_ = true;
          thumbnail_click_callback_(item, *target, mouse_event->modifiers());
          event->accept();
          return true;
        }
        select_range_to_item(item);
        event->accept();
        return true;
      }
    } else if (mouse_event->button() == Qt::LeftButton &&
               (mouse_event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) == 0) {
      if (auto* item = itemAt(mouse_event->pos()); item != nullptr) {
        begin_single_drag_item(item);
        if (const auto target = ctrl_click_target(item, mouse_event->pos()); target.has_value() &&
            thumbnail_click_callback_) {
          thumbnail_click_callback_(item, *target, mouse_event->modifiers());
        }
        drag_start_position_ = mouse_event->pos();
        row_widget_drag_candidate_ = true;
        event->accept();
        return true;
      }
    }
  } else if (event->type() == QEvent::MouseButtonDblClick) {
    auto* mouse_event = static_cast<QMouseEvent*>(event);
    end_visibility_sweep();
    if (mouse_event->button() == Qt::LeftButton &&
        handle_item_double_click(itemAt(mouse_event->pos()), mouse_event->pos())) {
      event->accept();
      return true;
    }
  } else if (event->type() == QEvent::MouseMove) {
    auto* mouse_event = static_cast<QMouseEvent*>(event);
    if (handle_visibility_sweep_move(mouse_event->pos(), mouse_event)) {
      event->accept();
      return true;
    }
    if (mouse_event->buttons() == Qt::NoButton) {
      update_clip_boundary_cursor(nullptr, mouse_event->pos(), mouse_event->modifiers());
    }
    if (suppress_drag_select_until_release_ && (mouse_event->buttons() & Qt::LeftButton) != 0) {
      event->accept();
      return true;
    }
    if (row_widget_drag_candidate_ && (mouse_event->buttons() & Qt::LeftButton) != 0) {
      if ((mouse_event->pos() - drag_start_position_).manhattanLength() >= QApplication::startDragDistance()) {
        row_widget_drag_candidate_ = false;
        startDrag(Qt::MoveAction);
        event->accept();
        return true;
      }
    }
  } else if (event->type() == QEvent::MouseButtonRelease) {
    end_visibility_sweep();
    row_widget_drag_candidate_ = false;
    suppress_drag_select_until_release_ = false;
    finish_pending_single_select();
    drag_anchor_layer_id_.reset();
  } else if (event->type() == QEvent::Leave) {
    // Off the list: the Ctrl key no longer matters here.
    selection_load_cursor_.watch_modifier_keys(false);
    selection_load_cursor_.clear();
    if ((QApplication::mouseButtons() & Qt::LeftButton) == 0) {
      end_visibility_sweep();
      row_widget_drag_candidate_ = false;
      suppress_drag_select_until_release_ = false;
      pending_single_select_on_release_ = false;
      drag_anchor_layer_id_.reset();
    }
  }
  return QListWidget::viewportEvent(event);
}

std::optional<LayerCtrlClickTarget> LayerListWidget::ctrl_click_target(QListWidgetItem* item,
                                                                       QPoint viewport_pos) const {
  const auto hit = ctrl_click_hit(item, viewport_pos);
  return hit.has_value() ? std::optional<LayerCtrlClickTarget>(hit->first) : std::nullopt;
}

std::optional<std::pair<LayerCtrlClickTarget, QWidget*>> LayerListWidget::ctrl_click_hit(QListWidgetItem* item,
                                                                                         QPoint viewport_pos) const {
  auto* row = itemWidget(item);
  if (row == nullptr) {
    return std::nullopt;
  }
  const auto global_pos = viewport()->mapToGlobal(viewport_pos);
  const auto contains_global_point = [global_pos](const QWidget* widget) {
    return widget != nullptr && widget->isVisible() &&
           widget->rect().contains(widget->mapFromGlobal(global_pos));
  };
  for (const auto& [name, target] :
       {std::pair{"layerContentThumbnail", LayerCtrlClickTarget::ContentThumbnail},
        std::pair{"layerMaskThumbnail", LayerCtrlClickTarget::MaskThumbnail},
        std::pair{"layerVectorMaskThumbnail", LayerCtrlClickTarget::VectorMaskThumbnail},
        std::pair{"layerSmartFilterMaskThumbnail", LayerCtrlClickTarget::SmartFilterMaskThumbnail}}) {
    if (auto* thumbnail = row->findChild<QWidget*>(QLatin1String(name)); contains_global_point(thumbnail)) {
      return std::pair{target, thumbnail};
    }
  }
  return std::nullopt;
}

void LayerListWidget::set_drag_source_session_id(std::int64_t session_id) {
  drag_source_session_id_ = session_id;
}

QMimeData* LayerListWidget::mimeData(const QList<QListWidgetItem*>& items) const {
  auto* mime_data = QListWidget::mimeData(items);
  auto ids = selected_layer_ids_top_to_bottom();
  if (ids.empty()) {
    ids.reserve(static_cast<std::size_t>(items.size()));
    for (int row = 0; row < count(); ++row) {
      auto* layer_item = item(row);
      if (layer_item != nullptr && items.contains(layer_item)) {
        ids.push_back(static_cast<LayerId>(layer_item->data(kLayerIdRole).toULongLong()));
      }
    }
  }
  mime_data->setData(QString::fromLatin1(kLayerDragMimeType), layer_ids_to_mime_data(ids));
  if (drag_source_session_id_ > 0) {
    mime_data->setData(QString::fromLatin1(kLayerDragSourceSessionMimeType),
                       layer_drag_source_session_to_mime_data(drag_source_session_id_));
  }
  return mime_data;
}

void LayerListWidget::toggle_ctrl_selection(QListWidgetItem* item) {
  if (item == nullptr) {
    return;
  }
  row_widget_drag_candidate_ = false;
  pending_single_select_on_release_ = false;
  drag_anchor_layer_id_.reset();
  // The base view never saw this press: a pointer moving before release must not
  // drag-select from an older press position (GitHub issue 594).
  suppress_drag_select_until_release_ = true;
  range_anchor_layer_id_ = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
  const auto selected = !item->isSelected();
  item->setSelected(selected);
  if (selected) {
    set_current_item_preserving_scroll(item, QItemSelectionModel::NoUpdate);
  }
  if (row_pick_callback_) {
    row_pick_callback_();
  }
}

void LayerListWidget::select_range_to_item(QListWidgetItem* target_item, bool additive) {
  if (target_item == nullptr || selectionModel() == nullptr || model() == nullptr) {
    return;
  }
  row_widget_drag_candidate_ = false;
  pending_single_select_on_release_ = false;
  drag_anchor_layer_id_.reset();
  // A pointer moving before release would otherwise reach the base view's
  // drag-selection sweep, which starts at a press it never saw and so took in
  // rows outside the range (GitHub issue 594).
  suppress_drag_select_until_release_ = true;
  if (row_pick_callback_) {
    row_pick_callback_();
  }

  const auto target_row = row(target_item);
  // The range runs from the layer last plain- or Ctrl-clicked, not the current
  // row, which other code moves; a selection made elsewhere (canvas, keys,
  // a rebuild that collapsed the selection) leaves that layer unselected, and
  // then the current row (the active layer) starts the range.
  auto* anchor_item = range_anchor_layer_id_.has_value() ? item_for_layer_id(*range_anchor_layer_id_) : nullptr;
  if (anchor_item == nullptr || !anchor_item->isSelected()) {
    anchor_item = currentItem();
    range_anchor_layer_id_.reset();
    if (anchor_item != nullptr) {
      range_anchor_layer_id_ = static_cast<LayerId>(anchor_item->data(kLayerIdRole).toULongLong());
    }
  }
  const auto anchor_row = anchor_item != nullptr ? row(anchor_item) : target_row;
  const auto first_row = std::min(anchor_row, target_row);
  const auto last_row = std::max(anchor_row, target_row);
  const auto target_index = model()->index(target_row, 0);
  const QItemSelection range(model()->index(first_row, 0), model()->index(last_row, 0));
  const auto vertical_scroll_value = verticalScrollBar() != nullptr ? verticalScrollBar()->value() : 0;
  const auto horizontal_scroll_value = horizontalScrollBar() != nullptr ? horizontalScrollBar()->value() : 0;
  selectionModel()->setCurrentIndex(target_index, QItemSelectionModel::NoUpdate);
  selectionModel()->select(range, additive ? QItemSelectionModel::Select : QItemSelectionModel::ClearAndSelect);
  if (auto* scroll_bar = verticalScrollBar(); scroll_bar != nullptr) {
    scroll_bar->setValue(std::clamp(vertical_scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
  }
  if (auto* scroll_bar = horizontalScrollBar(); scroll_bar != nullptr) {
    scroll_bar->setValue(std::clamp(horizontal_scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
  }
  viewport()->update();
}

void LayerListWidget::begin_single_drag_item(QListWidgetItem* item) {
  if (item == nullptr) {
    return;
  }

  if (row_pick_callback_) {
    row_pick_callback_();
  }
  editor_click_selection_ = selected_layer_ids_top_to_bottom();
  editor_click_layer_ = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
  if (!item->isSelected()) editor_click_selection_.clear();
  editor_click_time_.start();
  drag_anchor_layer_id_ = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
  range_anchor_layer_id_ = drag_anchor_layer_id_;
  pending_single_select_on_release_ = item->isSelected();
  if (!pending_single_select_on_release_) {
    set_single_drag_item(item);
    return;
  }

  const auto list_updates_enabled = updatesEnabled();
  const auto viewport_updates_enabled = viewport()->updatesEnabled();
  setUpdatesEnabled(false);
  viewport()->setUpdatesEnabled(false);
  set_current_item_preserving_scroll(item, QItemSelectionModel::NoUpdate);
  viewport()->setUpdatesEnabled(viewport_updates_enabled);
  setUpdatesEnabled(list_updates_enabled);
  viewport()->update();
}

void LayerListWidget::set_single_drag_item(QListWidgetItem* item) {
  if (item == nullptr) {
    return;
  }
  pending_single_select_on_release_ = false;
  drag_anchor_layer_id_ = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
  const auto list_updates_enabled = updatesEnabled();
  const auto viewport_updates_enabled = viewport()->updatesEnabled();
  setUpdatesEnabled(false);
  viewport()->setUpdatesEnabled(false);
  set_current_item_preserving_scroll(item, QItemSelectionModel::ClearAndSelect);
  viewport()->setUpdatesEnabled(viewport_updates_enabled);
  setUpdatesEnabled(list_updates_enabled);
  viewport()->update();
}

void LayerListWidget::set_current_item_preserving_scroll(QListWidgetItem* item,
                                                         QItemSelectionModel::SelectionFlags command) {
  if (item == nullptr) {
    return;
  }
  const auto vertical_scroll_value = verticalScrollBar() != nullptr ? verticalScrollBar()->value() : 0;
  const auto horizontal_scroll_value = horizontalScrollBar() != nullptr ? horizontalScrollBar()->value() : 0;
  setCurrentItem(item, command);
  if (auto* scroll_bar = verticalScrollBar(); scroll_bar != nullptr) {
    scroll_bar->setValue(std::clamp(vertical_scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
  }
  if (auto* scroll_bar = horizontalScrollBar(); scroll_bar != nullptr) {
    scroll_bar->setValue(std::clamp(horizontal_scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
  }
}

void LayerListWidget::finish_pending_single_select() {
  if (!pending_single_select_on_release_) {
    return;
  }
  pending_single_select_on_release_ = false;
  if (!drag_anchor_layer_id_.has_value()) {
    return;
  }
  if (auto* anchor = item_for_layer_id(*drag_anchor_layer_id_); anchor != nullptr) {
    set_single_drag_item(anchor);
  }
}

void LayerListWidget::startDrag(Qt::DropActions supported_actions) {
  if (drag_blocked_) {
    // Both row-widget eventFilter paths call startDrag directly, so this gate
    // covers every initiation path, not just Qt's dragEnabled one.
    drag_anchor_layer_id_.reset();
    dragged_layer_ids_.clear();
    pending_single_select_on_release_ = false;
    suppress_drag_select_until_release_ = true;
    if (drag_blocked_callback_) {
      drag_blocked_callback_();
    }
    return;
  }
  if (drag_anchor_layer_id_.has_value()) {
    keep_drag_anchor_selected();
  }
  pending_single_select_on_release_ = false;
  dragged_layer_ids_ = selected_layer_ids_top_to_bottom();
  if (dragged_layer_ids_.empty()) {
    drag_anchor_layer_id_.reset();
    return;
  }

  set_layer_row_buttons_drag_active(true);
  QDrag drag(this);
  drag.setMimeData(mimeData(selectedItems()));
  qApp->installEventFilter(this);
#ifdef Q_OS_WIN
  qApp->installNativeEventFilter(this);
#endif
  install_drag_wheel_hook();
  // Copy joins the offered actions so a drop on ANOTHER document can report
  // CopyAction (the cursor shows the copy badge there); the panel's own
  // reorder and the footer buttons keep forcing Move.
  drag.exec(supported_actions | Qt::CopyAction, Qt::MoveAction);
  remove_drag_wheel_hook();
#ifdef Q_OS_WIN
  qApp->removeNativeEventFilter(this);
#endif
  qApp->removeEventFilter(this);
  stop_auto_scroll();
  clear_drop_preview();
  mask_drop_source_.reset();
  set_layer_row_buttons_drag_active(false);
  dragged_layer_ids_.clear();
  drag_anchor_layer_id_.reset();
}

void LayerListWidget::dragEnterEvent(QDragEnterEvent* event) {
  if (drag_blocked_) {
    event->ignore();
    return;
  }
  if (!is_layer_drag(event->mimeData())) {
    // Not a layer drag: only OS files the owner can turn into layers are
    // welcome (computed once here; the check may open files). Anything else,
    // text say, is refused so it can never reach the reorder path.
    file_drag_paths_ = file_drop_paths_callback_ ? file_drop_paths_callback_(event->mimeData()) : QStringList{};
    if (file_drag_paths_.isEmpty()) {
      event->ignore();
      return;
    }
    mask_drop_source_.reset();
    update_drop_preview(event->position().toPoint());
    update_auto_scroll(event->position().toPoint());
    accept_file_drag(event);
    return;
  }
  keep_drag_anchor_selected();
  track_mask_drop_source(*event);
  update_drop_preview(event->position().toPoint());
  update_auto_scroll(event->position().toPoint());
  // Alt turns the reorder into a duplicate (Photoshop's Alt-drag); the copy
  // badge on the cursor says so, and over a mask it says the layer stays put.
  // Modifiers come from the event, never the global keyboard state.
  event->setDropAction((event->modifiers() & Qt::AltModifier) != 0 || drop_preview_->on_mask ? Qt::CopyAction
                                                                                              : Qt::MoveAction);
  event->accept();
}

void LayerListWidget::dragMoveEvent(QDragMoveEvent* event) {
  if (drag_blocked_) {
    event->ignore();
    return;
  }
  if (!is_layer_drag(event->mimeData())) {
    if (file_drag_paths_.isEmpty()) {
      event->ignore();
      return;
    }
    update_drop_preview(event->position().toPoint());
    update_auto_scroll(event->position().toPoint());
    accept_file_drag(event);
    return;
  }
  keep_drag_anchor_selected();
  track_mask_drop_source(*event);
  update_drop_preview(event->position().toPoint());
  update_auto_scroll(event->position().toPoint());
  // The cursor's badge, as in dragEnterEvent.
  event->setDropAction((event->modifiers() & Qt::AltModifier) != 0 || drop_preview_->on_mask ? Qt::CopyAction
                                                                                              : Qt::MoveAction);
  event->accept();
}

void LayerListWidget::dragLeaveEvent(QDragLeaveEvent* event) {
  file_drag_paths_.clear();
  mask_drop_source_.reset();
  keep_drag_anchor_selected();
  stop_auto_scroll();
  clear_drop_preview();
  event->accept();
}

void LayerListWidget::dropEvent(QDropEvent* event) {
  if (drag_blocked_) {
    // The empty-ids fallback below reorders from the selection, so an external
    // drop while filtered must be refused outright.
    event->ignore();
    return;
  }
  stop_auto_scroll();
  clear_drop_preview();
  if (!is_layer_drag(event->mimeData())) {
    // An OS file drop becomes a Files as Layers request at the previewed
    // target; the selected-rows fallback below is for layer drags only.
    auto paths = file_drag_paths_;
    if (paths.isEmpty() && file_drop_paths_callback_) {
      paths = file_drop_paths_callback_(event->mimeData());
    }
    file_drag_paths_.clear();
    mask_drop_source_.reset();
    if (paths.isEmpty()) {
      event->ignore();
      return;
    }
    const auto target = drop_target_at(drop_viewport_position(*event));
    pending_file_drop_request_ = LayerFileDropRequest{std::move(paths), target.layer_id, target.position};
    accept_file_drag(event);
    if (drop_finished_callback_) {
      QTimer::singleShot(0, this, [this] {
        if (drop_finished_callback_) {
          drop_finished_callback_();
        }
      });
    }
    return;
  }
  auto ids = !dragged_layer_ids_.empty() ? dragged_layer_ids_ : layer_ids_from_mime_data(event->mimeData());
  if (ids.empty()) {
    ids = selected_layer_ids_top_to_bottom();
  }
  track_mask_drop_source(*event);
  const auto mask_source = std::exchange(mask_drop_source_, std::nullopt);
  if (const auto mask_target = mask_drop_target_at(drop_viewport_position(*event), mask_source);
      mask_target.has_value()) {
    pending_mask_drop_request_ = LayerMaskDropRequest{*mask_source, *mask_target};
    event->setDropAction(Qt::CopyAction);
    event->accept();
  } else if (!ids.empty()) {
    const auto target = drop_target_at(drop_viewport_position(*event));
    const bool copy = (event->modifiers() & Qt::AltModifier) != 0;
    pending_drop_request_ = LayerDropRequest{
        std::move(ids),
        target.layer_id,
        target.position,
        copy};
    drop_in_progress_ = true;
    event->setDropAction(copy ? Qt::CopyAction : Qt::MoveAction);
    event->accept();
    drop_in_progress_ = false;
  } else {
    drop_in_progress_ = true;
    QListWidget::dropEvent(event);
    drop_in_progress_ = false;
  }
  if (drop_finished_callback_) {
    QTimer::singleShot(0, this, [this] {
      if (drop_finished_callback_) {
        drop_finished_callback_();
      }
    });
  }
}

std::vector<LayerId> LayerListWidget::selected_layer_ids_top_to_bottom() const {
  std::vector<LayerId> ids;
  ids.reserve(static_cast<std::size_t>(selectedItems().size()));
  for (int row = 0; row < count(); ++row) {
    const auto* layer_item = item(row);
    if (layer_item != nullptr && layer_item->isSelected()) {
      ids.push_back(static_cast<LayerId>(layer_item->data(kLayerIdRole).toULongLong()));
    }
  }
  return ids;
}

QListWidgetItem* LayerListWidget::item_for_layer_id(LayerId id) const {
  for (int row = 0; row < count(); ++row) {
    auto* layer_item = item(row);
    if (layer_item != nullptr && static_cast<LayerId>(layer_item->data(kLayerIdRole).toULongLong()) == id) {
      return layer_item;
    }
  }
  return nullptr;
}

QListWidgetItem* LayerListWidget::parent_item_for(QListWidgetItem* item) const {
  if (item == nullptr) {
    return nullptr;
  }
  const auto item_depth = item->data(kLayerDepthRole).toInt();
  if (item_depth <= 0) {
    return nullptr;
  }
  for (int row_index = row(item) - 1; row_index >= 0; --row_index) {
    auto* candidate = this->item(row_index);
    if (candidate != nullptr && candidate->data(kLayerDepthRole).toInt() == item_depth - 1) {
      return candidate;
    }
  }
  return nullptr;
}

void LayerListWidget::track_mask_drop_source(const QDropEvent& event) {
  mask_drop_source_.reset();
  // Layer ids restart per document: only a drag of the listed document names a layer here.
  if ((event.modifiers() & Qt::AltModifier) != 0 || drag_source_session_id_ <= 0 ||
      layer_drag_source_session_from_mime_data(event.mimeData()) != drag_source_session_id_) {
    return;
  }
  const auto ids = !dragged_layer_ids_.empty() ? dragged_layer_ids_ : layer_ids_from_mime_data(event.mimeData());
  if (ids.size() == 1U) {
    mask_drop_source_ = ids.front();
  }
}

std::optional<LayerId> LayerListWidget::mask_drop_target_at(QPoint viewport_position,
                                                            std::optional<LayerId> source) const {
  auto* target_item = source.has_value() ? itemAt(viewport_position) : nullptr;
  if (target_item == nullptr || ctrl_click_target(target_item, viewport_position) != LayerCtrlClickTarget::MaskThumbnail) {
    return std::nullopt;
  }
  const auto id = static_cast<LayerId>(target_item->data(kLayerIdRole).toULongLong());
  // A press on a mask thumbnail that slips into a small drag must not overwrite that mask.
  return id != *source ? std::optional<LayerId>(id) : std::nullopt;
}

LayerListWidget::DropTarget LayerListWidget::drop_target_at(QPoint viewport_position) const {
  if (count() <= 0) {
    return DropTarget{std::nullopt, LayerDropPosition::OnViewport};
  }
  if (const auto mask_layer = mask_drop_target_at(viewport_position, mask_drop_source_); mask_layer.has_value()) {
    return DropTarget{mask_layer, LayerDropPosition::OnItem, true};
  }

  auto* target_item = itemAt(viewport_position);
  if (target_item == nullptr) {
    auto* first = item(0);
    auto* last = item(count() - 1);
    if (first != nullptr && viewport_position.y() < visualItemRect(first).top()) {
      return DropTarget{static_cast<LayerId>(first->data(kLayerIdRole).toULongLong()),
                        LayerDropPosition::AboveItem};
    }
    if (last != nullptr && viewport_position.y() > visualItemRect(last).bottom()) {
      return DropTarget{static_cast<LayerId>(last->data(kLayerIdRole).toULongLong()),
                        LayerDropPosition::BelowItem};
    }
    return DropTarget{std::nullopt, LayerDropPosition::OnViewport};
  }

  const auto depth = target_item->data(kLayerDepthRole).toInt();
  const auto target_position = inferred_drop_position(target_item, viewport_position);
  if (target_item->data(kLayerIsGroupRole).toBool() && target_position == LayerDropPosition::BelowItem) {
    const auto target_row = row(target_item);
    auto* next_item = target_row + 1 < count() ? item(target_row + 1) : nullptr;
    if (next_item != nullptr && next_item->data(kLayerDepthRole).toInt() > depth) {
      return DropTarget{static_cast<LayerId>(next_item->data(kLayerIdRole).toULongLong()),
                        LayerDropPosition::AboveItem};
    }
  }
  if (depth > 0 && viewport_position.x() < row_content_left(target_item) - 4) {
    if (auto* parent = parent_item_for(target_item); parent != nullptr) {
      const auto rect = visualItemRect(target_item);
      return DropTarget{static_cast<LayerId>(parent->data(kLayerIdRole).toULongLong()),
                        viewport_position.y() < rect.center().y() ? LayerDropPosition::AboveItem
                                                                  : LayerDropPosition::BelowItem};
    }
  }

  return DropTarget{static_cast<LayerId>(target_item->data(kLayerIdRole).toULongLong()),
                    target_position};
}

LayerDropPosition LayerListWidget::inferred_drop_position(QListWidgetItem* target_item,
                                                          QPoint viewport_position) const {
  if (target_item == nullptr) {
    return LayerDropPosition::OnViewport;
  }

  const auto rect = visualItemRect(target_item);
  if (!item_accepts_on_drop(target_item)) {
    return viewport_position.y() < rect.center().y() ? LayerDropPosition::AboveItem : LayerDropPosition::BelowItem;
  }

  const auto edge_band = std::max(8, rect.height() / 3);
  if (viewport_position.y() < rect.top() + edge_band) {
    return LayerDropPosition::AboveItem;
  }
  if (viewport_position.y() >= rect.bottom() - edge_band) {
    return LayerDropPosition::BelowItem;
  }
  return LayerDropPosition::OnItem;
}

int LayerListWidget::row_content_left(QListWidgetItem* item) const {
  auto* row_widget = itemWidget(item);
  if (row_widget == nullptr) {
    return visualItemRect(item).left();
  }
  if (auto* thumbnail = row_widget->findChild<QWidget*>(QStringLiteral("layerContentThumbnail"));
      thumbnail != nullptr) {
    return row_widget->mapTo(viewport(), thumbnail->pos()).x();
  }
  // Thumbnail size None (GitHub issue 386) builds no content tile: the name starts the content.
  if (auto* name = row_widget->findChild<QWidget*>(QStringLiteral("layerRowName")); name != nullptr) {
    return name->mapTo(viewport(), QPoint()).x();
  }
  return row_widget->mapTo(viewport(), QPoint()).x();
}

bool LayerListWidget::item_accepts_on_drop(QListWidgetItem* item) const {
  return item != nullptr && item->data(kLayerIsGroupRole).toBool() &&
         item->data(kLayerGroupExpandedRole).toBool();
}

void LayerListWidget::update_drop_preview(QPoint viewport_position) {
  last_drag_viewport_position_ = viewport_position;
  const auto target = drop_target_at(viewport_position);
  if (drop_preview_ == target) {
    return;
  }
  drop_preview_ = target;
  update_drop_preview_widgets();
  viewport()->update();
}

void LayerListWidget::clear_drop_preview() {
  if (!drop_preview_.has_value()) {
    return;
  }
  drop_preview_.reset();
  update_drop_preview_widgets();
  viewport()->update();
}

QWidget* LayerListWidget::ensure_insertion_indicator() {
  if (insertion_indicator_ == nullptr) {
    insertion_indicator_ = new QWidget(viewport());
    insertion_indicator_->setObjectName(QStringLiteral("layerDropInsertionIndicator"));
    insertion_indicator_->setAttribute(Qt::WA_TransparentForMouseEvents);
    set_themed_style(*insertion_indicator_, QStringLiteral(
        "QWidget#layerDropInsertionIndicator { background: @drop_indicator_bg; "
        "border: 1px solid @drop_indicator_border; border-radius: 2px; }"));
    insertion_indicator_->hide();
  }
  return insertion_indicator_;
}

QWidget* LayerListWidget::ensure_folder_highlight_indicator() {
  if (folder_highlight_indicator_ == nullptr) {
    folder_highlight_indicator_ = new QWidget(viewport());
    folder_highlight_indicator_->setObjectName(QStringLiteral("layerDropFolderHighlightIndicator"));
    folder_highlight_indicator_->setAttribute(Qt::WA_TransparentForMouseEvents);
    set_themed_style(*folder_highlight_indicator_, QStringLiteral(
        "QWidget#layerDropFolderHighlightIndicator { background: rgba(49, 168, 255, 36); "
        "border: 2px solid @drop_indicator_bg; border-radius: 3px; }"));
    folder_highlight_indicator_->hide();
  }
  return folder_highlight_indicator_;
}

QWidget* LayerListWidget::ensure_mask_highlight_indicator() {
  if (mask_highlight_indicator_ == nullptr) {
    mask_highlight_indicator_ = new MaskDropHighlight(viewport());
    // The application sheet would paint a panel background over the mask it frames.
    set_themed_style(*mask_highlight_indicator_, QStringLiteral(
        "QWidget#layerDropMaskHighlightIndicator { background: transparent; border: none; }"));
    mask_highlight_indicator_->hide();
  }
  return mask_highlight_indicator_;
}

void LayerListWidget::update_drop_preview_widgets() {
  auto* insertion = ensure_insertion_indicator();
  auto* folder_highlight = ensure_folder_highlight_indicator();
  auto* mask_highlight = ensure_mask_highlight_indicator();
  insertion->hide();
  folder_highlight->hide();
  mask_highlight->hide();

  if (!drop_preview_.has_value() || !drop_preview_->layer_id.has_value()) {
    return;
  }
  auto* target_item = item_for_layer_id(*drop_preview_->layer_id);
  if (target_item == nullptr) {
    return;
  }
  const auto rect = visualItemRect(target_item);
  if (!rect.isValid()) {
    return;
  }

  if (drop_preview_->on_mask) {
    auto* row_widget = itemWidget(target_item);
    const auto* thumbnail =
        row_widget != nullptr ? row_widget->findChild<QWidget*>(QStringLiteral("layerMaskThumbnail")) : nullptr;
    if (thumbnail != nullptr) {
      mask_highlight->setGeometry(MaskDropHighlight::geometry_around(
          QRect(thumbnail->mapTo(viewport(), QPoint(0, 0)), thumbnail->size())));
      mask_highlight->raise();
      mask_highlight->show();
    }
    return;
  }
  if (drop_preview_->position == LayerDropPosition::OnItem && item_accepts_on_drop(target_item)) {
    folder_highlight->setGeometry(rect.adjusted(2, 2, -3, -3));
    folder_highlight->raise();
    folder_highlight->show();
    return;
  }

  if (drop_preview_->position != LayerDropPosition::AboveItem &&
      drop_preview_->position != LayerDropPosition::BelowItem) {
    return;
  }
  const auto y = drop_preview_->position == LayerDropPosition::AboveItem ? rect.top() : rect.bottom() + 1;
  insertion->setGeometry(QRect(6, y - 2, std::max(1, viewport()->width() - 12), 5));
  insertion->raise();
  insertion->show();
}

void LayerListWidget::update_auto_scroll(QPoint viewport_position) {
  last_drag_viewport_position_ = viewport_position;
  auto* scroll_bar = verticalScrollBar();
  if (scroll_bar == nullptr || scroll_bar->maximum() <= scroll_bar->minimum()) {
    stop_auto_scroll();
    return;
  }

  constexpr int kAutoScrollMargin = 24;
  int direction = 0;
  if (viewport_position.y() < kAutoScrollMargin && scroll_bar->value() > scroll_bar->minimum()) {
    direction = -1;
  } else if (viewport_position.y() > viewport()->height() - kAutoScrollMargin &&
             scroll_bar->value() < scroll_bar->maximum()) {
    direction = 1;
  }

  if (direction == 0) {
    stop_auto_scroll();
    return;
  }
  auto_scroll_direction_ = direction;
  if (!auto_scroll_timer_.isActive()) {
    auto_scroll_timer_.start(90, this);
  }
}

void LayerListWidget::stop_auto_scroll() {
  auto_scroll_direction_ = 0;
  if (auto_scroll_timer_.isActive()) {
    auto_scroll_timer_.stop();
  }
}

void LayerListWidget::apply_auto_scroll_step() {
  auto* scroll_bar = verticalScrollBar();
  if (scroll_bar == nullptr || auto_scroll_direction_ == 0) {
    stop_auto_scroll();
    return;
  }
  const auto before = scroll_bar->value();
  const auto first_row_top_before = count() > 0 ? visualItemRect(item(0)).top() : 0;
  const auto step = std::max(1, scroll_bar->singleStep());
  scroll_bar->setValue(std::clamp(before + auto_scroll_direction_ * step, scroll_bar->minimum(),
                                  scroll_bar->maximum()));
  if (scroll_bar->value() == before) {
    stop_auto_scroll();
    return;
  }
  if (visibility_sweep_active_) {
    // The rows moved under a still pointer: carry the last swept point with its
    // content, then sweep to the pointer so every row scrolled past is crossed.
    const auto first_row_top_after = count() > 0 ? visualItemRect(item(0)).top() : 0;
    visibility_sweep_last_viewport_pos_.ry() += first_row_top_after - first_row_top_before;
    sweep_visibility_to(visibility_sweep_pointer_);
    return;
  }
  update_drop_preview(last_drag_viewport_position_);
  update_drop_preview_widgets();
}

void LayerListWidget::install_drag_wheel_hook() {
#ifdef Q_OS_WIN
  active_drag_wheel_target = this;
  if (active_drag_wheel_hook == nullptr) {
    active_drag_wheel_hook = SetWindowsHookExW(WH_MOUSE_LL, layer_drag_mouse_hook, GetModuleHandleW(nullptr), 0);
  }
#endif
}

void LayerListWidget::remove_drag_wheel_hook() {
#ifdef Q_OS_WIN
  if (active_drag_wheel_hook != nullptr) {
    UnhookWindowsHookEx(active_drag_wheel_hook);
    active_drag_wheel_hook = nullptr;
  }
  if (active_drag_wheel_target == this) {
    active_drag_wheel_target.clear();
  }
#endif
}

bool LayerListWidget::handle_drag_wheel_at_global_position(QPoint global_position, int primary_delta) {
  if (dragged_layer_ids_.empty() || !global_position_targets_list(global_position)) {
    return false;
  }
  return scroll_by_wheel_delta(primary_delta, false);
}

bool LayerListWidget::handle_wheel_event(QWheelEvent* event) {
  if (event == nullptr) {
    return false;
  }
  const auto delta = !event->pixelDelta().isNull() ? event->pixelDelta() : event->angleDelta();
  const auto primary_delta = delta.y() != 0 ? delta.y() : delta.x();
  if (primary_delta == 0) {
    return false;
  }
  if (!scroll_by_wheel_delta(primary_delta, !event->pixelDelta().isNull())) {
    return false;
  }
  event->accept();
  return true;
}

bool LayerListWidget::wheel_event_targets_list(QObject* watched, const QWheelEvent& event) const {
  if (global_position_targets_list(event.globalPosition().toPoint())) {
    return true;
  }

  auto* widget = qobject_cast<QWidget*>(watched);
  return widget != nullptr && (widget == this || widget == viewport() || isAncestorOf(widget));
}

bool LayerListWidget::global_position_targets_list(QPoint global_position) const {
  if (!isVisible() || viewport() == nullptr) {
    return false;
  }
  return rect().contains(mapFromGlobal(global_position)) ||
         viewport()->rect().contains(viewport()->mapFromGlobal(global_position));
}

bool LayerListWidget::scroll_by_wheel_delta(int primary_delta, bool pixel_delta) {
  auto* scroll_bar = verticalScrollBar();
  if (scroll_bar == nullptr || scroll_bar->maximum() <= scroll_bar->minimum()) {
    return false;
  }

  int wheel_units = 0;
  if (pixel_delta && verticalScrollMode() != QAbstractItemView::ScrollPerPixel) {
    // The vertical scrollbar counts rows, not pixels, so pixel deltas (wasm and
    // trackpads deliver these) must go through the row height; applied raw, one
    // browser wheel notch (~120 px) jumps ~120 rows. Carry the sub-row
    // remainder so slow trackpad scrolls still accumulate into steps.
    const auto row_height = wheel_scroll_row_height();
    wheel_pixel_remainder_ += primary_delta;
    wheel_units = wheel_pixel_remainder_ / row_height;
    wheel_pixel_remainder_ -= wheel_units * row_height;
    if (wheel_units == 0) {
      return true;
    }
  } else if (pixel_delta) {
    wheel_units = primary_delta;
  } else {
    wheel_units = primary_delta * scroll_bar->singleStep() / 120;
  }
  if (wheel_units == 0) {
    return false;
  }
  scroll_bar->setValue(std::clamp(scroll_bar->value() - wheel_units, scroll_bar->minimum(), scroll_bar->maximum()));
  if (drop_preview_.has_value()) {
    update_drop_preview(last_drag_viewport_position_);
  }
  return true;
}

int LayerListWidget::wheel_scroll_row_height() const {
  for (int row = 0; row < count(); ++row) {
    const auto* row_item = item(row);
    if (row_item == nullptr || row_item->isHidden()) {
      continue;
    }
    const auto height = visualItemRect(row_item).height();
    if (height > 0) {
      return height;
    }
  }
  return 44;  // base layer-row height (main_window_layer_panel.cpp) if no row is measurable
}

void LayerListWidget::set_layer_row_buttons_drag_active(bool active) {
  for (auto* button : findChildren<QToolButton*>()) {
    if (button->objectName() != QStringLiteral("layerFolderDisclosureButton") &&
        button->objectName() != QStringLiteral("layerEffectsDisclosureButton") &&
        button->objectName() != QStringLiteral("layerSmartFiltersDisclosureButton") &&
        button->objectName() != QStringLiteral("layerVisibilityCheck")) {
      continue;
    }
    button->setProperty("layerDragActive", active);
    button->style()->unpolish(button);
    button->style()->polish(button);
  }
  viewport()->update();
}

void LayerListWidget::keep_drag_anchor_selected() {
  if (!drag_anchor_layer_id_.has_value()) {
    return;
  }
  auto* anchor = item_for_layer_id(*drag_anchor_layer_id_);
  if (anchor == nullptr) {
    return;
  }
  if (anchor->isSelected() && currentItem() == anchor) {
    return;
  }
  if (currentItem() != anchor) {
    setCurrentItem(anchor, QItemSelectionModel::NoUpdate);
  }
  if (!anchor->isSelected()) {
    anchor->setSelected(true);
  }
  viewport()->update();
}

bool LayerListWidget::drag_selection_locked() const noexcept {
  return drag_anchor_layer_id_.has_value() && (row_widget_drag_candidate_ || !dragged_layer_ids_.empty());
}

bool LayerListWidget::handle_item_double_click(QListWidgetItem* item, QPoint viewport_pos) {
  if (item == nullptr || !item_double_click_callback_) {
    return false;
  }

  row_widget_drag_candidate_ = false;
  pending_single_select_on_release_ = false;
  drag_anchor_layer_id_.reset();
  const auto layer_id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
  if (editor_click_layer_ == layer_id && editor_click_time_.isValid() &&
      editor_click_time_.elapsed() <= QApplication::doubleClickInterval() && editor_click_selection_.size() > 1) {
    QItemSelection selection;
    for (const auto id : editor_click_selection_) {
      if (const auto* selected = item_for_layer_id(id)) {
        const auto index = model()->index(row(selected), 0);
        selection.select(index, index);
      }
    }
    selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect);
  }
  editor_click_selection_.clear();
  if (currentItem() != item || !item->isSelected()) {
    set_current_item_preserving_scroll(item, item->isSelected() ? QItemSelectionModel::NoUpdate
                                                               : QItemSelectionModel::ClearAndSelect);
  }
  // A double-click inside a Smart Filter entry row edits that filter's
  // settings (the Photoshop behavior) instead of the layer's styles.
  if (smart_filter_double_click_callback_) {
    if (auto* row = itemWidget(item); row != nullptr) {
      const auto global_pos = viewport()->mapToGlobal(viewport_pos);
      for (auto* entry_row :
           row->findChildren<QWidget*>(QStringLiteral("layerSmartFilterEntryRow"))) {
        if (!entry_row->isVisible() ||
            !entry_row->rect().contains(entry_row->mapFromGlobal(global_pos))) {
          continue;
        }
        const auto execution_index = entry_row->property("smartFilterExecutionIndex");
        if (execution_index.isValid()) {
          smart_filter_double_click_callback_(
              item, static_cast<std::size_t>(execution_index.toULongLong()));
          return true;
        }
      }
    }
  }
  // A double-click inside an effect row opens the Layer Style dialog on that
  // effect (GitHub issue 256).
  if (layer_effect_double_click_callback_) {
    if (auto* row = itemWidget(item); row != nullptr) {
      const auto global_pos = viewport()->mapToGlobal(viewport_pos);
      for (auto* entry_row : row->findChildren<QWidget*>(QStringLiteral("layerEffectEntryRow"))) {
        if (!entry_row->isVisible() || !entry_row->rect().contains(entry_row->mapFromGlobal(global_pos))) {
          continue;
        }
        const auto kind = entry_row->property("layerEffectKind");
        const auto index = entry_row->property("layerEffectIndex");
        if (kind.isValid() && index.isValid()) {
          layer_effect_double_click_callback_(item, kind.toInt(), static_cast<std::size_t>(index.toULongLong()));
          return true;
        }
      }
    }
  }
  // The host chooses the thumbnail action for the layer kind (text editing,
  // adjustment settings, or zooming to content).
  if (content_thumbnail_double_click_callback_) {
    if (const auto target = ctrl_click_target(item, viewport_pos);
        target.has_value() && *target == LayerCtrlClickTarget::ContentThumbnail) {
      content_thumbnail_double_click_callback_(item);
      return true;
    }
  }
  if (mask_thumbnail_double_click_callback_) {
    if (const auto target = ctrl_click_target(item, viewport_pos);
        target.has_value() && (*target == LayerCtrlClickTarget::MaskThumbnail ||
                               *target == LayerCtrlClickTarget::VectorMaskThumbnail)) {
      mask_thumbnail_double_click_callback_(item, *target);
      return true;
    }
  }
  // Photoshop splits the row: the name's text edits in place, the rest of the
  // row (including the empty space right of a short name, since the label is
  // stretched across the row) opens the layer's editor dialog.
  if (inline_rename_callback_) {
    if (auto* row = itemWidget(item); row != nullptr) {
      auto* name = row->findChild<QLabel*>(QStringLiteral("layerRowName"));
      const auto global_pos = viewport()->mapToGlobal(viewport_pos);
      if (name != nullptr && name->isVisible()) {
        auto text_rect = name->contentsRect();
        text_rect.setWidth(std::min(text_rect.width(),
                                    name->fontMetrics().horizontalAdvance(name->text()) + 6));
        if (text_rect.contains(name->mapFromGlobal(global_pos)) && begin_inline_rename(item)) {
          return true;
        }
      }
    }
  }
  item_double_click_callback_(item);
  return true;
}

void LayerListWidget::set_inline_rename_callback(std::function<void(LayerId, const QString&)> callback) {
  inline_rename_callback_ = std::move(callback);
}

bool LayerListWidget::inline_rename_active() const noexcept {
  return !inline_rename_edit_.isNull();
}

bool LayerListWidget::begin_inline_rename(QListWidgetItem* item) {
  if (item == nullptr || !inline_rename_callback_) {
    return false;
  }
  const auto layer_id = static_cast<LayerId>(item->data(kLayerIdRole).toULongLong());
  if (layer_id == 0) {
    return false;
  }
  if (!inline_rename_edit_.isNull()) {
    if (inline_rename_layer_id_ == layer_id) {
      inline_rename_edit_->selectAll();
      inline_rename_edit_->setFocus(Qt::OtherFocusReason);
      return true;
    }
    finish_inline_rename(/*commit=*/true);
  }
  auto* row = itemWidget(item);
  auto* name = row != nullptr ? row->findChild<QLabel*>(QStringLiteral("layerRowName")) : nullptr;
  if (name == nullptr) {
    return false;
  }
  scrollToItem(item);

  auto* edit = new QLineEdit(name->text(), name->parentWidget());
  edit->setObjectName(QStringLiteral("layerRowNameEdit"));
  edit->setFont(name->font());
  edit->setContextMenuPolicy(Qt::DefaultContextMenu);
  const auto label_height = name->height() > 0 ? name->height() : name->sizeHint().height();
  edit->setFixedHeight(std::max(label_height, edit->fontMetrics().height() + 2));
  // The label sits in a sub-layout of the row; put the edit in its slot so the
  // row's geometry does not move. The overlay fallback covers a row whose
  // layout cannot be found (never expected, but cheaper than a crash).
  bool placed = false;
  for (auto* layout : row->findChildren<QLayout*>()) {
    auto* box = qobject_cast<QBoxLayout*>(layout);
    if (box == nullptr) {
      continue;
    }
    const auto index = box->indexOf(name);
    if (index >= 0) {
      box->insertWidget(index, edit);
      placed = true;
      break;
    }
  }
  if (!placed) {
    edit->setGeometry(name->geometry());
  }
  name->hide();
  edit->show();
  edit->selectAll();
  edit->installEventFilter(this);
  edit->setFocus(Qt::OtherFocusReason);

  inline_rename_edit_ = edit;
  inline_rename_label_ = name;
  inline_rename_layer_id_ = layer_id;
  inline_rename_finishing_ = false;
  return true;
}

void LayerListWidget::cancel_inline_rename() {
  if (!inline_rename_edit_.isNull()) {
    finish_inline_rename(/*commit=*/false);
  }
}

void LayerListWidget::finish_inline_rename(bool commit) {
  if (inline_rename_finishing_ || inline_rename_edit_.isNull()) {
    return;
  }
  inline_rename_finishing_ = true;
  auto* edit = inline_rename_edit_.data();
  const auto layer_id = inline_rename_layer_id_;
  const auto text = edit->text().trimmed();
  const auto original = !inline_rename_label_.isNull() ? inline_rename_label_->text() : QString();

  edit->removeEventFilter(this);
  edit->hide();
  if (!inline_rename_label_.isNull()) {
    inline_rename_label_->show();
  }
  // The edit may be inside its own key or focus event; deleteLater keeps the
  // event delivery alive. The QPointer clears when it goes.
  edit->deleteLater();
  inline_rename_edit_.clear();
  inline_rename_label_.clear();
  inline_rename_layer_id_ = 0;
  if (edit->hasFocus() || QApplication::focusWidget() == edit) {
    setFocus(Qt::OtherFocusReason);
  }
  inline_rename_finishing_ = false;

  if (!commit || text.isEmpty() || text == original || !inline_rename_callback_) {
    return;
  }
  // Deferred: the callback rebuilds every row, and a focus-out commit can run
  // inside the press that selects another row. Layer ids restart per document,
  // so a focus loss to another document's tab drops the commit instead of
  // renaming that document's layer with the same id (refresh_layer_list stamps
  // the session id on every rebuild).
  const auto session_id = drag_source_session_id_;
  QTimer::singleShot(0, this, [this, layer_id, text, session_id] {
    if (inline_rename_callback_ && session_id == drag_source_session_id_) {
      inline_rename_callback_(layer_id, text);
    }
  });
}

void LayerListWidget::paintEvent(QPaintEvent* event) {
  QListWidget::paintEvent(event);
  if (!drop_preview_.has_value() || !drop_preview_->layer_id.has_value() || drop_preview_->on_mask) {
    return;
  }

  auto* target_item = item_for_layer_id(*drop_preview_->layer_id);
  if (target_item == nullptr) {
    return;
  }
  const auto rect = visualItemRect(target_item);
  if (!rect.isValid()) {
    return;
  }

  QPainter painter(viewport());
  painter.setRenderHint(QPainter::Antialiasing);
  const auto& colors = theme();
  const auto indicator = colors.drop_indicator_bg;
  if (drop_preview_->position == LayerDropPosition::OnItem && item_accepts_on_drop(target_item)) {
    painter.setPen(QPen(indicator, 2));
    auto wash = indicator;
    wash.setAlpha(36);
    painter.setBrush(wash);
    painter.drawRoundedRect(rect.adjusted(2, 2, -3, -3), 3, 3);
    return;
  }

  if (drop_preview_->position != LayerDropPosition::AboveItem &&
      drop_preview_->position != LayerDropPosition::BelowItem) {
    return;
  }
  const auto y = drop_preview_->position == LayerDropPosition::AboveItem ? rect.top() : rect.bottom() + 1;
  const auto left = rect.left() + 5;
  const auto right = rect.right() - 5;
  auto halo = colors.drop_indicator_border;
  halo.setAlpha(180);
  painter.setPen(QPen(halo, 4, Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(QPoint(left, y), QPoint(right, y));
  painter.setPen(QPen(indicator, 2, Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(QPoint(left, y), QPoint(right, y));
  painter.setBrush(indicator);
  painter.setPen(Qt::NoPen);
  painter.drawEllipse(QPoint(left, y), 3, 3);
  painter.drawEllipse(QPoint(right, y), 3, 3);
}

void LayerListWidget::timerEvent(QTimerEvent* event) {
  if (event != nullptr && event->timerId() == auto_scroll_timer_.timerId()) {
    apply_auto_scroll_step();
    return;
  }
  QListWidget::timerEvent(event);
}

void LayerListWidget::resizeEvent(QResizeEvent* event) {
  QListWidget::resizeEvent(event);
  refresh_row_widths();
  schedule_row_viewport_mask_update();
}

void LayerListWidget::scrollContentsBy(int dx, int dy) {
  QListWidget::scrollContentsBy(dx, dy);
  update_row_viewport_masks();
  schedule_row_viewport_mask_update();
}

}  // namespace patchy::ui
