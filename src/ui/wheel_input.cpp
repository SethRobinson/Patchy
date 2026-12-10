// Touchpad-versus-mouse-wheel detection for wheel events with no scroll phase
// (see wheel_input.hpp and docs/view-navigation.md, "Wheel and trackpad scrolling").

#include "ui/wheel_input.hpp"

#include <QAbstractNativeEventFilter>
#include <QByteArray>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QInputDevice>
#include <QPointer>
#include <QPointingDevice>
#include <QWheelEvent>
#include <QtGlobal>

#include <cmath>
#include <optional>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifdef Q_OS_WASM
#include <emscripten.h>

// The wasm plugin hands Qt a wheel event with rounded deltas and nothing about the
// device. This capture-phase listener runs first in the same DOM dispatch and keeps
// what the browser said about the newest wheel event:
//   kind 0 unknown, 1 mouse wheel, 2 touchpad; x and y its exact deltas (pixel mode);
//   fresh until the canvas has used those deltas once.
// deltaMode is read before the deltas, as Qt does: Firefox reports a mouse wheel in
// lines only to a page that asks for the mode first. A line or page delta is a wheel.
// A pixel delta is a touchpad when the legacy wheelDelta is three times the delta, the
// ratio Chromium, WebKit and Gecko use for precise scrolling; a mouse wheel reports 120
// per notch beside a delta of 100 or so. A pinch arrives as Ctrl plus a small delta
// whose wheelDelta is a whole 120. A mouse wheel on macOS reports the precise ratio too
// and reads as a touchpad: Preferences > Tools > Scrolling device is the way out.
EM_JS(void, patchy_js_install_wheel_source_hook, (), {
  if (window.__patchyWheelSource) {
    return;
  }
  const state = { kind: 0, x: 0, y: 0, fresh: false };
  window.__patchyWheelSource = state;
  const precise = (delta, wheelDelta) => Math.abs(wheelDelta + 3 * delta) <= 1.01;
  window.addEventListener("wheel", (ev) => {
    const mode = ev.deltaMode;
    const dx = ev.deltaX;
    const dy = ev.deltaY;
    let kind = 1;
    let exact = false;
    if (mode === 0) {
      exact = true;
      const wx = ev.wheelDeltaX;
      const wy = ev.wheelDeltaY;
      if (dx === 0 && dy === 0) {
        kind = state.kind;
      } else if (typeof wx !== "number" || typeof wy !== "number") {
        kind = 0;
      } else if ((dx === 0 || precise(dx, wx)) && (dy === 0 || precise(dy, wy))) {
        kind = 2;
      } else if (ev.ctrlKey && dx === 0 && Math.abs(dy) < 25 && wy !== 0 && wy % 120 === 0) {
        kind = 2;
      }
    }
    state.kind = kind;
    state.x = exact ? dx : 0;
    state.y = exact ? dy : 0;
    state.fresh = exact;
  }, { capture: true, passive: true });
});

EM_JS(int, patchy_js_wheel_source_kind, (), {
  const state = window.__patchyWheelSource;
  return state ? state.kind : 0;
});

EM_JS(double, patchy_js_wheel_source_delta, (int axis), {
  const state = window.__patchyWheelSource;
  if (!state) {
    return 0;
  }
  return axis === 0 ? state.x : state.y;
});

EM_JS(int, patchy_js_wheel_source_delta_is_fresh, (), {
  const state = window.__patchyWheelSource;
  return state && state.fresh ? 1 : 0;
});

EM_JS(void, patchy_js_wheel_source_use_delta, (), {
  const state = window.__patchyWheelSource;
  if (state) {
    state.fresh = false;
  }
});
#endif

namespace patchy::ui {

namespace {

// A browser scrolls 100 px for one 120-unit wheel notch, and a touchpad's wheel deltas
// are tuned for that, so this is finger speed where only angle deltas arrive.
constexpr double kPixelsPerNotch = 100.0;

// A browser pinch: the delta is 100 * ln(scale), the convention every engine follows.
constexpr double kPinchZoomPerPixel = 0.01;

// A pinch that arrives in wheel units (Windows, X11): 120 units zoom by a quarter.
// Not measured on a touchpad; a guess between one 10% wheel step and the browser rate.
constexpr double kPinchZoomPerNotch = 1.25;

WheelBurstClassifier& shared_classifier() {
  static WheelBurstClassifier classifier;
  return classifier;
}

// macOS and Wayland give a touchpad's scroll a phase, so an event without one is a wheel.
bool platform_reports_scroll_phases() {
  static const bool reports = [] {
    const auto platform = QGuiApplication::platformName();
    return platform.compare(QStringLiteral("cocoa"), Qt::CaseInsensitive) == 0 ||
           platform.startsWith(QLatin1String("wayland"), Qt::CaseInsensitive);
  }();
  return reports;
}

#ifdef Q_OS_WIN

// The newest wheel message's source. GetCurrentInputMessageSource answers only while the
// message is being handled, and Qt delivers the QWheelEvent a little later, so a native
// filter records it. A precision touchpad's scroll and pinch arrive as wheel messages
// whose source is IMDT_TOUCHPAD; a mouse, a high-resolution wheel included, is IMDT_MOUSE.
// Injected and remote-session input names no device and falls back to the burst rule.
struct WheelMessageSource {
  WheelSourceHint hint{WheelSourceHint::Unknown};
  ULONGLONG tick{0};
};

WheelMessageSource& last_wheel_message_source() {
  static WheelMessageSource source;
  return source;
}

// How long a recorded source may stand for the wheel events Qt delivers after it.
constexpr ULONGLONG kWheelMessageSourceLifetimeMs = 1000;

class WheelMessageSourceFilter final : public QAbstractNativeEventFilter {
 public:
  bool nativeEventFilter(const QByteArray& event_type, void* message, qintptr* result) override {
    Q_UNUSED(event_type);
    Q_UNUSED(result);
    const auto* native_message = static_cast<const MSG*>(message);
    if (native_message == nullptr) {
      return false;
    }
    switch (native_message->message) {
      case WM_MOUSEWHEEL:
      case WM_MOUSEHWHEEL:
      case WM_POINTERWHEEL:
      case WM_POINTERHWHEEL: {
        auto hint = WheelSourceHint::Unknown;
        INPUT_MESSAGE_SOURCE source{};
        if (GetCurrentInputMessageSource(&source) != FALSE) {
          if (source.deviceType == IMDT_TOUCHPAD) {
            hint = WheelSourceHint::Trackpad;
          } else if (source.deviceType == IMDT_MOUSE && source.originId == IMO_HARDWARE) {
            // Only a real mouse: a driver or a remote session that injects wheel input
            // says nothing about the device behind it.
            hint = WheelSourceHint::MouseWheel;
          }
        }
        last_wheel_message_source() = WheelMessageSource{hint, GetTickCount64()};
        break;
      }
      default:
        break;
    }
    return false;
  }
};

WheelSourceHint windows_wheel_source_hint() {
  const auto& source = last_wheel_message_source();
  if (source.tick == 0 || GetTickCount64() - source.tick > kWheelMessageSourceLifetimeMs) {
    return WheelSourceHint::Unknown;
  }
  return source.hint;
}

#endif

#ifdef Q_OS_WASM

// The page hook's exact deltas, in Qt's sign, when they belong to this event: Qt rounds
// each event to whole pixels, which stalls a slow scroll and a slow pinch. They are taken
// once: Qt delivers a second wheel event with no deltas for a DOM event that moved on both
// axes or rounded to nothing (measured in Chrome, Qt 6.10: a 0.4 px scroll panned 0.8),
// and events that queued up behind a busy main thread share the newest DOM event's deltas.
std::optional<QPointF> take_wasm_exact_pixel_delta(const QWheelEvent& event) {
  if (patchy_js_wheel_source_delta_is_fresh() == 0) {
    return std::nullopt;
  }
  const QPointF exact(-patchy_js_wheel_source_delta(0), -patchy_js_wheel_source_delta(1));
  if (exact.toPoint() != event.pixelDelta()) {
    return std::nullopt;
  }
  patchy_js_wheel_source_use_delta();
  return exact;
}

#endif

}  // namespace

QString scroll_device_settings_token(ScrollDevicePreference preference) {
  switch (preference) {
    case ScrollDevicePreference::MouseWheel:
      return QStringLiteral("wheel");
    case ScrollDevicePreference::Trackpad:
      return QStringLiteral("trackpad");
    case ScrollDevicePreference::Automatic:
      break;
  }
  return QStringLiteral("auto");
}

ScrollDevicePreference scroll_device_from_settings_token(const QString& token) noexcept {
  if (token == QLatin1String("wheel")) {
    return ScrollDevicePreference::MouseWheel;
  }
  if (token == QLatin1String("trackpad")) {
    return ScrollDevicePreference::Trackpad;
  }
  return ScrollDevicePreference::Automatic;
}

bool WheelBurstClassifier::whole_notches(QPoint angle_delta) noexcept {
  return !angle_delta.isNull() && angle_delta.x() % 120 == 0 && angle_delta.y() % 120 == 0;
}

bool WheelBurstClassifier::is_trackpad(QPoint angle_delta, Clock::time_point now, WheelSourceHint hint) noexcept {
  const bool continues = in_burst_ && now - last_event_ <= kBurstGap;
  if (hint != WheelSourceHint::Unknown) {
    trackpad_ = hint == WheelSourceHint::Trackpad;
    in_burst_ = true;
    last_event_ = now;
    return trackpad_;
  }
  if (angle_delta.isNull()) {
    // Nothing to judge by: keep the running burst's kind, and do not start one.
    if (continues) {
      last_event_ = now;
      return trackpad_;
    }
    return false;
  }
  if (!continues) {
    trackpad_ = !whole_notches(angle_delta);
    in_burst_ = true;
  }
  last_event_ = now;
  return trackpad_;
}

void WheelBurstClassifier::reset() noexcept {
  in_burst_ = false;
  trackpad_ = false;
}

WheelSourceHint current_wheel_source_hint() {
#if defined(Q_OS_WASM)
  switch (patchy_js_wheel_source_kind()) {
    case 1:
      return WheelSourceHint::MouseWheel;
    case 2:
      return WheelSourceHint::Trackpad;
    default:
      return WheelSourceHint::Unknown;
  }
#elif defined(Q_OS_WIN)
  return windows_wheel_source_hint();
#else
  return WheelSourceHint::Unknown;
#endif
}

bool unphased_wheel_event_is_trackpad(const QWheelEvent& event, ScrollDevicePreference preference) {
  switch (preference) {
    case ScrollDevicePreference::MouseWheel:
      return false;
    case ScrollDevicePreference::Trackpad:
      return true;
    case ScrollDevicePreference::Automatic:
      break;
  }
  if (platform_reports_scroll_phases()) {
    return false;
  }
  auto hint = current_wheel_source_hint();
  if (hint == WheelSourceHint::Unknown && event.pointingDevice() != nullptr &&
      event.pointingDevice()->type() == QInputDevice::DeviceType::TouchPad) {
    // X11 names a touchpad that exposes its touch points.
    hint = WheelSourceHint::Trackpad;
  }
#ifdef Q_OS_WASM
  // A browser's wheel notch is not 120 (docs/wasm.md), so the burst rule cannot run
  // here: without a hint from the page the event stays a wheel step.
  return hint == WheelSourceHint::Trackpad;
#else
  return shared_classifier().is_trackpad(event.angleDelta(), WheelBurstClassifier::Clock::now(), hint);
#endif
}

QPointF unphased_scroll_pixel_delta(const QWheelEvent& event) {
#ifdef Q_OS_WASM
  if (const auto exact = take_wasm_exact_pixel_delta(event)) {
    return *exact;
  }
#endif
  if (!event.pixelDelta().isNull()) {
    return QPointF(event.pixelDelta());
  }
  // Multiply first: the common deltas then land on whole pixels.
  return QPointF(event.angleDelta()) * kPixelsPerNotch / 120.0;
}

double unphased_pinch_zoom_factor(const QWheelEvent& event, QPointF scroll_pixels) {
  const auto primary = [](QPointF delta) { return delta.y() != 0.0 ? delta.y() : delta.x(); };
#ifdef Q_OS_WASM
  // Every browser delta is in pixels, also one that Qt rounded to nothing.
  const bool pixel_units = true;
#else
  const bool pixel_units = !event.pixelDelta().isNull();
#endif
  if (pixel_units) {
    return std::exp(primary(scroll_pixels) * kPinchZoomPerPixel);
  }
  return std::pow(kPinchZoomPerNotch, primary(QPointF(event.angleDelta())) / 120.0);
}

void install_wheel_source_hints() {
#if defined(Q_OS_WASM)
  patchy_js_install_wheel_source_hook();
#elif defined(Q_OS_WIN)
  // Re-install when a new QCoreApplication replaces the one the filter was registered
  // with, as install_alt_space_drag_filter does.
  static WheelMessageSourceFilter filter;
  static QPointer<QCoreApplication> installed_for;
  auto* app = QCoreApplication::instance();
  if (app == nullptr || installed_for == app) {
    return;
  }
  app->installNativeEventFilter(&filter);
  installed_for = app;
#endif
}

void reset_wheel_burst_for_testing() {
  shared_classifier().reset();
}

}  // namespace patchy::ui
