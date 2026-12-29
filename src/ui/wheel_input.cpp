// Touchpad-versus-mouse-wheel detection for wheel events with no scroll phase
// (see wheel_input.hpp and docs/view-navigation-wheel.md, "Telling a trackpad from a
// mouse wheel").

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

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <optional>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

#include <map>
#include <vector>
#endif

#ifdef Q_OS_WASM
#include <emscripten.h>

// The wasm plugin hands Qt a wheel event with rounded deltas and nothing about the
// device. This capture-phase listener runs first in the same DOM dispatch and keeps the
// newest wheel event's own fields; classify_browser_wheel_event reads the device from
// them. deltaMode is read before the deltas, as Qt does: Firefox reports a mouse wheel in
// lines only to a page that asks for the mode first. `fresh` holds until the canvas has
// used the exact deltas once.
EM_JS(void, patchy_js_install_wheel_source_hook, (), {
  if (window.__patchyWheelSource) {
    return;
  }
  const state = { mode: 0, x: 0, y: 0, wx: 0, wy: 0, legacy: 0, ctrl: 0, fresh: false, scale: 1, lines: 0, onLinux: 0, onChromeOs: 0, onAndroid: 0, onWindows: 0, afterEmpty: 0, clock: 0, stamp: 0, seen: 0 };
  window.__patchyWheelSource = state;
  // At an interface scale other than 100% the shell page runs Patchy in an iframe it
  // shrinks or enlarges (packaging/web/patchy.html.in, "embedded"): a finger's pixels on
  // screen are then 100 / percent widget pixels.
  const embedded = parseInt(new URLSearchParams(window.location.search).get("embedded"), 10);
  if (embedded >= 25 && embedded <= 400) {
    state.scale = 100 / embedded;
  }
  // Only Gecko has this property. It reports every mouse wheel in lines.
  state.lines = "mozInnerScreenX" in window ? 1 : 0;
  // ChromeOS and Android report the platform "Linux ..." too; the user agent names them,
  // except on an Android tablet that asks for desktop sites (large ones do by default): its
  // user agent is Linux's or ChromeOS's, and only the platform string Chromium keeps for
  // Android is left.
  state.onAndroid = /Android/.test(navigator.userAgent) || navigator.platform === "Linux armv81" ? 1 : 0;
  state.onChromeOs = /CrOS/.test(navigator.userAgent) && !state.onAndroid ? 1 : 0;
  state.onLinux = /Linux/.test(navigator.platform) && !state.onChromeOs && !state.onAndroid ? 1 : 0;
  state.onWindows = /^Win/.test(navigator.platform) ? 1 : 0;
  if (state.onAndroid || state.onChromeOs) {
    // The pointer moved: the two fingers that scrolled are off the touchpad.
    const pointerMoved = () => { state.afterEmpty = 0; };
    window.addEventListener("pointermove", pointerMoved, { capture: true, passive: true });
    window.addEventListener("pointerdown", pointerMoved, { capture: true, passive: true });
  }
  window.addEventListener("wheel", (ev) => {
    // The burst rule's clock moves by the smaller of two gaps: between the events' own times
    // and between their arrivals. A page that was busy gets the waiting event late, and then
    // one with everything that followed summed up and stamped with the newest time (Chrome
    // 159: 709 ms by either gap alone, 17 ms by the smaller). Only a real pause has both.
    const seen = performance.now();
    state.clock += Math.max(0, Math.min(ev.timeStamp - state.stamp, seen - state.seen));
    state.stamp = ev.timeStamp;
    state.seen = seen;
    state.mode = ev.deltaMode;
    state.x = ev.deltaX;
    state.y = ev.deltaY;
    if (state.mode === 0 && state.x === 0 && state.y === 0) {
      state.afterEmpty = 1;
    }
    const wx = ev.wheelDeltaX;
    const wy = ev.wheelDeltaY;
    state.legacy = typeof wx === "number" && typeof wy === "number" ? 1 : 0;
    state.wx = state.legacy ? wx : 0;
    state.wy = state.legacy ? wy : 0;
    state.ctrl = ev.ctrlKey ? 1 : 0;
    state.fresh = state.mode === 0;
  }, { capture: true, passive: true });
  // Safari reports a trackpad pinch as gesture events with a running scale, not as wheel
  // events. Each change is passed on as the wheel event Chromium sends for a pinch (Ctrl,
  // 100 * ln(scale step), one whole wheel tick), to the element the gesture is over, so
  // Qt and the listener above handle it like any other. Preventing the default keeps
  // Safari from zooming the page itself.
  let pinchScale = 1;
  window.addEventListener("gesturestart", (ev) => {
    pinchScale = 1;
    ev.preventDefault();
  }, { capture: true });
  window.addEventListener("gesturechange", (ev) => {
    ev.preventDefault();
    const scale = ev.scale;
    if (!(scale > 0)) {
      return;
    }
    const step = scale / pinchScale;
    pinchScale = scale;
    const path = typeof ev.composedPath === "function" ? ev.composedPath() : [];
    const target = path.length > 0 ? path[0] : ev.target;
    if (step === 1 || !target || typeof target.dispatchEvent !== "function") {
      return;
    }
    target.dispatchEvent(new WheelEvent("wheel", {
      bubbles: true, cancelable: true, composed: true, clientX: ev.clientX, clientY: ev.clientY,
      deltaMode: 0, deltaX: 0, deltaY: -100 * Math.log(step), wheelDeltaX: 0,
      wheelDeltaY: step > 1 ? 120 : -120, ctrlKey: true
    }));
  }, { capture: true });
  window.addEventListener("gestureend", (ev) => {
    ev.preventDefault();
  }, { capture: true });
});

// Field 0 deltaMode, 1 deltaX, 2 deltaY, 3 wheelDeltaX, 4 wheelDeltaY, 5 has wheelDelta,
// 6 ctrlKey, 7 widget pixels per screen pixel, 8 mouse wheels come in lines, 9 on Linux,
// 10 burst clock (ms), 11 on ChromeOS, 12 on Windows, 13 on Android, 14 after an empty event.
EM_JS(double, patchy_js_wheel_source_field, (int field), {
  const state = window.__patchyWheelSource;
  if (!state) {
    return 0;
  }
  switch (field) {
    case 0: return state.mode;
    case 1: return state.x;
    case 2: return state.y;
    case 3: return state.wx;
    case 4: return state.wy;
    case 5: return state.legacy;
    case 6: return state.ctrl;
    case 7: return state.scale;
    case 8: return state.lines;
    case 9: return state.onLinux;
    case 11: return state.onChromeOs;
    case 12: return state.onWindows;
    case 13: return state.onAndroid;
    case 14: return state.afterEmpty;
    default: return state.clock;
  }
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

// A pinch that arrives in wheel units (Windows, X11): 120 units are one 10% zoom step,
// like a wheel notch. Windows sends a precision touchpad's pinch as whole notches with
// Ctrl, 8 to 15 for one spread of the fingers (measured on a 2024 ASUS laptop, December
// 2026), which makes a full pinch about two to four times.
constexpr double kPinchZoomPerNotch = 1.1;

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

// Windows sends a precision touchpad's scroll and pinch to an application like this one as
// plain wheel messages, and (measured on a 2024 ASUS laptop, December 2026)
// GetCurrentInputMessageSource does not call them a touchpad's. The touchpad's own HID
// reports say it: registered for raw input (digitizer page, touch pad usage), they arrive
// as WM_INPUT while fingers are down, each frame with its contact count. A wheel message
// right after a frame with two or more fingers is the touchpad's. One with no such frame
// starts a mouse wheel's burst, so a high-resolution wheel's partial notches stay wheel
// steps; it does not end a touchpad's burst, because a flick keeps sending wheel messages
// after the fingers lift. Qt delivers the QWheelEvent a little after the message, so a
// native filter keeps the newest message's evidence.
struct WindowsWheelState {
  bool registered{false};
  ULONGLONG last_two_contacts_tick{0};
  bool saw_two_contacts{false};
  WheelEvidence evidence;
  ULONGLONG evidence_tick{0};
  std::vector<BYTE> buffer;
  // Per device: its preparsed HID data, empty for a device that is not a touchpad.
  std::map<HANDLE, std::vector<BYTE>> preparsed;
};

WindowsWheelState& windows_wheel_state() {
  static WindowsWheelState state;
  return state;
}

// How long recorded evidence may stand for the wheel events Qt delivers after it.
constexpr ULONGLONG kWheelEvidenceLifetimeMs = 1000;

constexpr USHORT kHidDigitizerPage = 0x0D;
constexpr USHORT kHidTouchPadUsage = 0x05;
constexpr USHORT kHidContactCountUsage = 0x54;

const std::vector<BYTE>& touchpad_preparsed_data(WindowsWheelState& state, HANDLE device) {
  const auto found = state.preparsed.find(device);
  if (found != state.preparsed.end()) {
    return found->second;
  }
  auto& data = state.preparsed[device];
  RID_DEVICE_INFO info{};
  info.cbSize = sizeof(info);
  UINT info_size = sizeof(info);
  if (GetRawInputDeviceInfoW(device, RIDI_DEVICEINFO, &info, &info_size) == static_cast<UINT>(-1) ||
      info.dwType != RIM_TYPEHID || info.hid.usUsagePage != kHidDigitizerPage ||
      info.hid.usUsage != kHidTouchPadUsage) {
    return data;
  }
  UINT size = 0;
  if (GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, nullptr, &size) != 0 || size == 0) {
    return data;
  }
  data.resize(size);
  if (GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, data.data(), &size) == static_cast<UINT>(-1)) {
    data.clear();
  }
  return data;
}

void note_touchpad_report(WindowsWheelState& state, HRAWINPUT input) {
  UINT size = 0;
  if (GetRawInputData(input, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size < sizeof(RAWINPUTHEADER)) {
    return;
  }
  state.buffer.resize(size);
  if (GetRawInputData(input, RID_INPUT, state.buffer.data(), &size, sizeof(RAWINPUTHEADER)) != size) {
    return;
  }
  const auto* raw = reinterpret_cast<const RAWINPUT*>(state.buffer.data());
  if (raw->header.dwType != RIM_TYPEHID) {
    return;
  }
  const auto& preparsed = touchpad_preparsed_data(state, raw->header.hDevice);
  if (preparsed.empty()) {
    return;
  }
  const auto& hid = raw->data.hid;
  for (DWORD index = 0; index < hid.dwCount; ++index) {
    // One frame may span several reports; the first carries the count, the rest zero.
    auto* report = const_cast<BYTE*>(hid.bRawData) + static_cast<size_t>(index) * hid.dwSizeHid;
    ULONG contacts = 0;
    if (HidP_GetUsageValue(HidP_Input, kHidDigitizerPage, 0, kHidContactCountUsage, &contacts,
                           reinterpret_cast<PHIDP_PREPARSED_DATA>(const_cast<BYTE*>(preparsed.data())),
                           reinterpret_cast<PCHAR>(report), hid.dwSizeHid) == HIDP_STATUS_SUCCESS &&
        contacts >= 2) {
      state.last_two_contacts_tick = GetTickCount64();
      state.saw_two_contacts = true;
    }
  }
}

bool patchy_has_keyboard_focus() {
  const auto foreground = GetForegroundWindow();
  DWORD process = 0;
  return foreground != nullptr && GetWindowThreadProcessId(foreground, &process) != 0 &&
         process == GetCurrentProcessId();
}

class WheelMessageSourceFilter final : public QAbstractNativeEventFilter {
 public:
  bool nativeEventFilter(const QByteArray& event_type, void* message, qintptr* result) override {
    Q_UNUSED(event_type);
    Q_UNUSED(result);
    const auto* native_message = static_cast<const MSG*>(message);
    if (native_message == nullptr) {
      return false;
    }
    auto& state = windows_wheel_state();
    switch (native_message->message) {
      case WM_INPUT:
        note_touchpad_report(state, reinterpret_cast<HRAWINPUT>(native_message->lParam));
        break;
      case WM_MOUSEWHEEL:
      case WM_MOUSEHWHEEL:
      case WM_POINTERWHEEL:
      case WM_POINTERHWHEEL: {
        const auto now = GetTickCount64();
        INPUT_MESSAGE_SOURCE source{};
        const bool source_is_touchpad =
            GetCurrentInputMessageSource(&source) != FALSE && source.deviceType == IMDT_TOUCHPAD;
        const auto since_two_contacts =
            state.saw_two_contacts ? static_cast<long long>(now - state.last_two_contacts_tick) : -1LL;
        state.evidence =
            windows_wheel_evidence(state.registered, patchy_has_keyboard_focus(), since_two_contacts, source_is_touchpad);
        state.evidence_tick = now;
        break;
      }
      default:
        break;
    }
    return false;
  }
};

void apply_windows_wheel_evidence(WheelEvidence& evidence) {
  const auto& state = windows_wheel_state();
  if (state.evidence_tick == 0 || GetTickCount64() - state.evidence_tick > kWheelEvidenceLifetimeMs) {
    return;
  }
  evidence.hint = state.evidence.hint;
  evidence.start_hint = state.evidence.start_hint;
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
  const QPointF exact(-patchy_js_wheel_source_field(1), -patchy_js_wheel_source_field(2));
  if (exact.toPoint() != event.pixelDelta()) {
    return std::nullopt;
  }
  patchy_js_wheel_source_use_delta();
  return exact;
}

BrowserWheelEvent latest_browser_wheel_event() {
  BrowserWheelEvent browser;
  browser.delta_mode = static_cast<int>(patchy_js_wheel_source_field(0));
  browser.delta_x = patchy_js_wheel_source_field(1);
  browser.delta_y = patchy_js_wheel_source_field(2);
  browser.wheel_delta_x = patchy_js_wheel_source_field(3);
  browser.wheel_delta_y = patchy_js_wheel_source_field(4);
  browser.has_wheel_delta = patchy_js_wheel_source_field(5) != 0.0;
  browser.ctrl = patchy_js_wheel_source_field(6) != 0.0;
  browser.wheel_comes_in_lines = patchy_js_wheel_source_field(8) != 0.0;
  browser.on_linux = patchy_js_wheel_source_field(9) != 0.0;
  browser.on_chromeos = patchy_js_wheel_source_field(11) != 0.0;
  browser.on_windows = patchy_js_wheel_source_field(12) != 0.0;
  browser.on_android = patchy_js_wheel_source_field(13) != 0.0;
  browser.after_empty_event = patchy_js_wheel_source_field(14) != 0.0;
  return browser;
}

#endif

// When the event happened, for the burst rule. In a browser the page listener keeps the
// clock, so that a busy page does not split a scroll.
WheelBurstClassifier::Clock::time_point wheel_event_time() {
  using Clock = WheelBurstClassifier::Clock;
#ifdef Q_OS_WASM
  return Clock::time_point{} + std::chrono::duration_cast<Clock::duration>(
                                   std::chrono::duration<double, std::milli>(patchy_js_wheel_source_field(10)));
#else
  return Clock::now();
#endif
}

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
  WheelEvidence evidence;
  evidence.hint = hint;
  evidence.whole_notch = whole_notches(angle_delta);
  evidence.has_delta = !angle_delta.isNull();
  return is_trackpad(evidence, now);
}

bool WheelBurstClassifier::is_trackpad(const WheelEvidence& evidence, Clock::time_point now) noexcept {
  const bool continues = in_burst_ && now - last_event_ <= kBurstGap;
  if (evidence.hint != WheelSourceHint::Unknown) {
    trackpad_ = evidence.hint == WheelSourceHint::Trackpad;
    in_burst_ = true;
    last_event_ = now;
    return trackpad_;
  }
  if (!evidence.has_delta) {
    // Nothing to judge by: keep the running burst's kind, and do not start one.
    if (continues) {
      last_event_ = now;
      return trackpad_;
    }
    return false;
  }
  if (!continues) {
    trackpad_ = evidence.start_hint != WheelSourceHint::Unknown ? evidence.start_hint == WheelSourceHint::Trackpad
                                                                 : !evidence.whole_notch;
    in_burst_ = true;
  }
  last_event_ = now;
  return trackpad_;
}

void WheelBurstClassifier::reset() noexcept {
  in_burst_ = false;
  trackpad_ = false;
}

WheelEvidence windows_wheel_evidence(bool touchpad_reports_available, bool foreground,
                                     long long since_two_contacts_ms, bool message_source_is_touchpad) noexcept {
  // Two fingers lift a moment before the last wheel message they caused.
  constexpr long long kTwoContactsWindowMs = 150;
  WheelEvidence evidence;
  if (message_source_is_touchpad) {
    evidence.hint = WheelSourceHint::Trackpad;
    return evidence;
  }
  if (!touchpad_reports_available || !foreground) {
    // No reports to go by (they come only with the keyboard focus): the burst rule.
    return evidence;
  }
  if (since_two_contacts_ms >= 0 && since_two_contacts_ms <= kTwoContactsWindowMs) {
    evidence.hint = WheelSourceHint::Trackpad;
    return evidence;
  }
  evidence.start_hint = WheelSourceHint::MouseWheel;
  return evidence;
}

bool is_linux_chromium_wheel_notch(double css_pixels) noexcept {
  // A notch is 120 px. A Wayland desktop without wl_pointer version 8 gives Chromium only a
  // distance for it, at 12 px a unit: 10 units are 120 px again, 15 units 180 px.
  constexpr std::array kNotches{120.0, 180.0};
  // Chromium's page zoom presets, and the steps of 10% other Chromium browsers offer. The
  // page cannot ask for its own zoom (devicePixelRatio includes the display scale), so a
  // notch at any of them counts. A touchpad's distance comes in steps of 1/21 px or finer,
  // so at 100% about one step in 200 lands on one of these values.
  constexpr std::array kPageZooms{0.25, 0.3, 1.0 / 3.0, 0.4, 0.5, 0.6, 2.0 / 3.0, 0.7, 0.75, 0.8, 0.9, 1.0, 1.1, 1.2,
                                  1.25, 1.3, 1.4,       1.5, 1.6, 1.7, 1.75,      1.8, 1.9,  2.0, 2.5, 3.0, 4.0, 5.0};
  // The delta went through single precision: 120 px at 110% is 109.0909 give or take 1e-5.
  constexpr double kTolerance = 0.002;
  const double travel = std::abs(css_pixels);
  for (const double pixels : kNotches) {
    for (const double zoom : kPageZooms) {
      const double notch = pixels / zoom;
      const double count = std::round(travel / notch);
      if (count >= 1.0 && std::abs(travel - count * notch) <= kTolerance) {
        return true;
      }
    }
  }
  return false;
}

bool is_chromeos_wheel_step(double css_pixels) noexcept {
  // Chrome's page zoom presets (ChromeOS has no other browser of this kind). The page cannot
  // ask for its own zoom, so a whole pixel at any of them counts.
  constexpr std::array kPageZooms{0.25, 1.0 / 3.0, 0.5,  2.0 / 3.0, 0.75, 0.8, 0.9, 1.0, 1.1,
                                  1.25, 1.5,       1.75, 2.0,       2.5,  3.0, 4.0, 5.0};
  const double travel = std::abs(css_pixels);
  for (const double zoom : kPageZooms) {
    const double pixels = travel * zoom;
    const double whole = std::round(pixels);
    // The delta went through single precision twice, an error of 1.4e-7 of its size.
    if (whole >= 1.0 && std::abs(pixels - whole) <= 1e-4 + 1e-6 * whole) {
      return true;
    }
  }
  return false;
}

WheelEvidence classify_browser_wheel_event(const BrowserWheelEvent& event) noexcept {
  WheelEvidence evidence;
  evidence.has_delta = event.delta_x != 0.0 || event.delta_y != 0.0;
  if (event.delta_mode != 0) {
    // Lines or pages: only a wheel is reported that way (every Firefox mouse wheel).
    evidence.hint = WheelSourceHint::MouseWheel;
    evidence.certain_mouse = true;
    evidence.whole_notch = true;
    return evidence;
  }
  if (!evidence.has_delta) {
    return evidence;
  }
  if (!event.has_wheel_delta) {
    // No legacy field to compare: a wheel step, as before the device was looked at.
    evidence.hint = WheelSourceHint::MouseWheel;
    evidence.whole_notch = true;
    return evidence;
  }
  // No wheel tick at all beside a real distance: the scroll Chromium goes on with by
  // itself after the fingers leave a touchpad (its fling controller fills in no ticks;
  // measured in Chrome 159). Every mouse wheel event carries ticks.
  if (event.wheel_comes_in_lines || (event.wheel_delta_x == 0.0 && event.wheel_delta_y == 0.0)) {
    evidence.hint = WheelSourceHint::Trackpad;
    return evidence;
  }
  // How an engine fills wheelDelta beside the delta tells the device apart:
  //   3 times the delta: precise scrolling in WebKit, Gecko and Chromium on macOS (a
  //     touchpad; in Safari a mouse wheel too);
  //   the delta itself: Chromium's own scroll events on Windows and Linux (a touchpad;
  //     on Linux a wheel notch too, which is a whole 120 px there);
  //   anything else: wheel ticks of 120 beside a delta in lines of pixels (a mouse wheel
  //     in Chromium on Windows and macOS, a high-resolution one included).
  // Chromium truncates wheelDelta (through a single-precision tick count: 62 beside a
  // delta of 63 was measured) and Gecko rounds it, so the tests allow one unit, and a
  // little more for the delta's own rounding: at a display scale of 110% a touchpad step
  // is 21.0000016 beside 20 (Chrome 159), which a slack of 1 + 1e-6 called a mouse wheel.
  constexpr double kWheelDeltaSlack = 1.01;
  if (event.on_chromeos) {
    // ChromeOS counts 53 px as one wheel tick (MouseWheelEvent::kWheelDelta) for a touchpad
    // and a mouse wheel alike, so the ratio, 120 / 53, does not tell them apart. The size
    // does: a wheel's distance is cut to whole pixels, on one axis per event, and a
    // touchpad's is not (libgestures and gesture_interpreter_libevdev_cros.cc). About one
    // straight touchpad step in a hundred is whole at some page zoom, so such a step only
    // starts a wheel burst. It is no `whole_notch`: with the Trackpad setting it pans, and
    // the setting stays a way out should a touchpad report whole pixels after all.
    constexpr double kWheelDeltaPerPixel = 120.0 / 53.0;
    const auto chromeos_ratio = [](double delta, double wheel_delta) {
      return std::abs(wheel_delta + kWheelDeltaPerPixel * delta) <= kWheelDeltaSlack;
    };
    if (chromeos_ratio(event.delta_x, event.wheel_delta_x) && chromeos_ratio(event.delta_y, event.wheel_delta_y)) {
      const bool one_axis = event.delta_x == 0.0 || event.delta_y == 0.0;
      if (one_axis && is_chromeos_wheel_step(event.delta_x + event.delta_y)) {
        evidence.start_hint = WheelSourceHint::MouseWheel;
      } else {
        evidence.hint = WheelSourceHint::Trackpad;
      }
      return evidence;
    }
    // Any other ratio is a pinch, or Chrome on Android calling itself ChromeOS (both below).
  }
  enum class Ratio { None, One, Three, Other };
  const auto ratio = [](double delta, double wheel_delta) {
    if (delta == 0.0 && wheel_delta == 0.0) {
      return Ratio::None;
    }
    if (std::abs(wheel_delta + delta) <= kWheelDeltaSlack) {
      return Ratio::One;
    }
    if (std::abs(wheel_delta + 3.0 * delta) <= kWheelDeltaSlack) {
      return Ratio::Three;
    }
    return Ratio::Other;
  };
  const auto x = ratio(event.delta_x, event.wheel_delta_x);
  const auto y = ratio(event.delta_y, event.wheel_delta_y);
  // Chromium's pinch: Ctrl, a small delta of 100 * ln(scale) and one whole wheel tick.
  // Measured in Brave on Windows: up to 39 in a fast pinch. A wheel notch is 100 px.
  constexpr double kPinchDeltaLimit = 60.0;
  if (event.ctrl && event.delta_x == 0.0 && y == Ratio::Other && std::abs(event.delta_y) < kPinchDeltaLimit) {
    evidence.hint = WheelSourceHint::Trackpad;
    return evidence;
  }
  const bool wheel_ticks = x == Ratio::Other || y == Ratio::Other;
  if (event.on_android || (event.on_chromeos && wheel_ticks)) {
    // Chromium on Android counts both devices in the system's scroll distance (120 beside 64
    // px by default), and whole ticks do not name the wheel: Android accelerates a fast one,
    // and since Android 16 a high-resolution one sends fractions. What differs is the start.
    // A touchpad's scroll opens with an event of no distance (the fingers going down), and a
    // mouse wheel sends none (EventForwarder.java, web_input_event_builders_android.cc). The
    // wheel is not `certain_mouse`: with the Trackpad setting everything pans, the way out for
    // a touchpad that poses as a mouse. Chrome on an Android desktop device can call itself
    // ChromeOS, whose own two devices never get here.
    evidence.hint = event.after_empty_event ? WheelSourceHint::Trackpad : WheelSourceHint::MouseWheel;
    return evidence;
  }
  if (wheel_ticks) {
    evidence.hint = WheelSourceHint::MouseWheel;
    evidence.certain_mouse = true;
    evidence.whole_notch = true;
    return evidence;
  }
  // What is left is a precise delta: three times it (WebKit, Chromium on macOS) or the
  // delta itself (Chromium on Windows and Linux). A touchpad, except that some mouse
  // wheels arrive the same way. In Chromium on Linux a notch is exactly 120 px (or 180),
  // divided by the page zoom. In Safari a wheel sends one large vertical step per event (110 px
  // measured) of no fixed size, and in Chromium on macOS a wheel step whose accelerated
  // distance equals its tick count has the same ratio (three lines: 120 px beside 360). A
  // touchpad can send either in the middle of a scroll, so such a step only starts a wheel
  // burst and never ends a touchpad's. Size alone says nothing on Linux: on Wayland Chromium
  // multiplies a touchpad's distance by 12, so an ordinary first step passes 90 px. The notch
  // test stays on Linux: a Windows touchpad moves in whole pixels, and one small step in ten
  // would be a notch at some page zoom. On Windows no step of that ratio is a wheel's: a
  // wheel's is 3.6 / scroll-lines, which is never 1.
  constexpr double kWheelStepFloor = 90.0;
  const bool single_axis = (x == Ratio::None) != (y == Ratio::None);
  const auto travel = std::abs(y == Ratio::None ? event.delta_x : event.delta_y);
  const auto kind = y == Ratio::None ? x : y;
  const auto may_be_a_wheel_step = [&] {
    if (kind == Ratio::One && event.on_linux) {
      return is_linux_chromium_wheel_notch(travel);
    }
    return travel >= kWheelStepFloor && !(kind == Ratio::One && event.on_windows);
  };
  if (single_axis && may_be_a_wheel_step()) {
    evidence.whole_notch = true;
    return evidence;
  }
  evidence.hint = WheelSourceHint::Trackpad;
  return evidence;
}

WheelEvidence current_wheel_evidence(const QWheelEvent& event) {
#if defined(Q_OS_WASM)
  Q_UNUSED(event);
  return classify_browser_wheel_event(latest_browser_wheel_event());
#else
  WheelEvidence evidence;
  evidence.whole_notch = WheelBurstClassifier::whole_notches(event.angleDelta());
  evidence.has_delta = !event.angleDelta().isNull() || !event.pixelDelta().isNull();
#if defined(Q_OS_WIN)
  apply_windows_wheel_evidence(evidence);
#endif
  if (evidence.hint == WheelSourceHint::Unknown && event.pointingDevice() != nullptr &&
      event.pointingDevice()->type() == QInputDevice::DeviceType::TouchPad) {
    // X11 names a touchpad that exposes its touch points.
    evidence.hint = WheelSourceHint::Trackpad;
  }
  return evidence;
#endif
}

WheelSourceHint current_wheel_source_hint() {
#if defined(Q_OS_WASM)
  return classify_browser_wheel_event(latest_browser_wheel_event()).hint;
#elif defined(Q_OS_WIN)
  WheelEvidence evidence;
  apply_windows_wheel_evidence(evidence);
  return evidence.hint;
#else
  return WheelSourceHint::Unknown;
#endif
}

bool wheel_evidence_is_trackpad(WheelBurstClassifier& classifier, WheelEvidence evidence,
                                ScrollDevicePreference preference, bool platform_reports_phases,
                                WheelBurstClassifier::Clock::time_point now) noexcept {
  switch (preference) {
    case ScrollDevicePreference::MouseWheel:
      return false;
    case ScrollDevicePreference::Trackpad:
      // The setting overrides a platform that calls a touchpad a mouse, so only a mouse
      // named for certain keeps its word; the rest goes by the burst rule, where whole
      // notches at the start of a burst are still a wheel.
      if (!evidence.certain_mouse) {
        if (evidence.hint == WheelSourceHint::MouseWheel) {
          evidence.hint = WheelSourceHint::Unknown;
        }
        if (evidence.start_hint == WheelSourceHint::MouseWheel) {
          evidence.start_hint = WheelSourceHint::Unknown;
        }
      }
      break;
    case ScrollDevicePreference::Automatic:
      if (platform_reports_phases) {
        return false;
      }
      break;
  }
  return classifier.is_trackpad(evidence, now);
}

bool unphased_wheel_event_is_trackpad(const QWheelEvent& event, ScrollDevicePreference preference) {
  if (preference == ScrollDevicePreference::MouseWheel) {
    return false;
  }
  return wheel_evidence_is_trackpad(shared_classifier(), current_wheel_evidence(event), preference,
                                    platform_reports_scroll_phases(), wheel_event_time());
}

double stepped_wheel_zoom_factor(const QWheelEvent& event, int primary_delta) noexcept {
  const double step = primary_delta > 0 ? 1.1 : 0.9;
#ifdef Q_OS_WASM
  // Chromium can combine several notches while the view paints. Qt carries their
  // pixels; the matching DOM report also carries the mouse's ticks in units of 120.
  const auto browser = latest_browser_wheel_event();
  const double ticks = std::abs(event.pixelDelta().y() != 0 ? browser.wheel_delta_y : browser.wheel_delta_x) / 120.0;
  if (browser.delta_mode == 0 && browser.has_wheel_delta && ticks >= 2.0 && ticks == std::floor(ticks) &&
      QPointF(-browser.delta_x, -browser.delta_y).toPoint() == event.pixelDelta() &&
      classify_browser_wheel_event(browser).hint == WheelSourceHint::MouseWheel) {
    // Long before this exponent the view has reached either zoom limit.
    return std::pow(step, std::min(ticks, 1024.0));
  }
#else
  Q_UNUSED(event);
#endif
  return step;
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

double unphased_scroll_pan_scale() {
#ifdef Q_OS_WASM
  const auto scale = patchy_js_wheel_source_field(7);
  return scale > 0.0 ? scale : 1.0;
#else
  return 1.0;
#endif
}

bool unphased_scroll_is_pinch(const QWheelEvent& event) {
#ifdef Q_OS_WASM
  // Qt's wasm plugin swaps Ctrl and Meta when the browser runs on a Mac (qwasmevent.cpp).
  if (patchy_js_wheel_source_field(6) != 0.0) {
    return true;
  }
#endif
  return event.modifiers().testFlag(Qt::ControlModifier);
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
  // The touchpad's reports, to whichever of Patchy's windows has the keyboard focus (no
  // target window, no background delivery): the filter above sees them on the way.
  // Offscreen there are no native windows to receive any.
  auto& state = windows_wheel_state();
  if (!state.registered &&
      QGuiApplication::platformName().compare(QStringLiteral("windows"), Qt::CaseInsensitive) == 0) {
    RAWINPUTDEVICE touchpad{};
    touchpad.usUsagePage = kHidDigitizerPage;
    touchpad.usUsage = kHidTouchPadUsage;
    state.registered = RegisterRawInputDevices(&touchpad, 1, sizeof(touchpad)) != FALSE;
  }
#endif
}

void reset_wheel_burst_for_testing() {
  shared_classifier().reset();
}

}  // namespace patchy::ui
