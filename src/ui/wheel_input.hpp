#pragma once

// Telling a touchpad's two-finger scroll from a mouse wheel where the system sends both
// as plain wheel events with no scroll phase: Windows, X11 and browsers (GitHub issue 805).
// macOS and Wayland report a phase and never come here. docs/view-navigation-wheel.md,
// "Telling a trackpad from a mouse wheel", has the rules and what was measured.

#include <QPoint>
#include <QPointF>
#include <QString>

#include <chrono>

class QWheelEvent;

namespace patchy::ui {

// Preferences > Tools > Scrolling device (settings key input/scrollDevice). The stored
// tokens are a compatibility contract: "auto", "wheel", "trackpad".
//   Automatic: the platform's word on the device, else the burst rule.
//   MouseWheel: every event with no scroll phase is a wheel step.
//   Trackpad: every such event is a touchpad's scroll, except what is plainly a mouse
//     wheel: input from a device known to be a mouse, or a burst that starts with whole
//     notches. So a laptop set to Trackpad keeps its external mouse's wheel.
enum class ScrollDevicePreference { Automatic, MouseWheel, Trackpad };

inline constexpr ScrollDevicePreference kScrollDeviceDefault = ScrollDevicePreference::Automatic;

[[nodiscard]] QString scroll_device_settings_token(ScrollDevicePreference preference);
[[nodiscard]] ScrollDevicePreference scroll_device_from_settings_token(const QString& token) noexcept;

// What the platform itself says about the device behind the newest wheel event.
enum class WheelSourceHint { Unknown, MouseWheel, Trackpad };

// Everything known about one wheel event before the burst rule runs.
struct WheelEvidence {
  // Decides the burst this event is in, whatever it was.
  WheelSourceHint hint{WheelSourceHint::Unknown};
  // Decides only a burst this event starts: Windows knows a touchpad by its fingers,
  // and a flick keeps sending wheel messages after they lift.
  WheelSourceHint start_hint{WheelSourceHint::Unknown};
  // A MouseWheel hint that names the device itself (the mouse that sent the input, a
  // browser's line-mode or wheel-tick delta) and not only the absence of a touchpad.
  bool certain_mouse{false};
  // The event is one or more whole wheel notches.
  bool whole_notch{false};
  bool has_delta{false};
  bool operator==(const WheelEvidence&) const = default;
};

// The fields of a DOM wheel event the web build's page listener keeps.
struct BrowserWheelEvent {
  int delta_mode{0};  // 0 pixels, 1 lines, 2 pages
  double delta_x{0.0};
  double delta_y{0.0};
  // The legacy wheelDeltaX and wheelDeltaY; false in a browser that has neither.
  bool has_wheel_delta{true};
  double wheel_delta_x{0.0};
  double wheel_delta_y{0.0};
  bool ctrl{false};
  // The browser reports every mouse wheel in lines (Firefox), so pixels are a touchpad's.
  bool wheel_comes_in_lines{false};
  // The browser runs on Linux (not ChromeOS or Android, which call themselves Linux too),
  // where Chromium's mouse wheel has a touchpad's ratio.
  bool on_linux{false};
  // Chrome on ChromeOS, where a touchpad and a mouse wheel share a ratio of their own.
  bool on_chromeos{false};
  // A browser on Android, where Chromium gives a touchpad's scroll a mouse wheel's fields.
  bool on_android{false};
  // An event with no distance arrived and the pointer has not moved since: Chromium on
  // Android opens every touchpad scroll with one, and never a mouse wheel's.
  bool after_empty_event{false};
  // The browser runs on Windows, where only a touchpad has a wheelDelta equal to the delta.
  bool on_windows{false};
};

// What a browser's wheel event says about its device, from how each engine fills
// wheelDelta beside the delta (docs/view-navigation-wheel.md has the table and its sources).
[[nodiscard]] WheelEvidence classify_browser_wheel_event(const BrowserWheelEvent& event) noexcept;

// Whether a one-axis delta in CSS pixels is one or more whole mouse wheel notches of
// Chromium on Linux: 120 px each (180 on some Wayland desktops), divided by the browser's
// page zoom.
[[nodiscard]] bool is_linux_chromium_wheel_notch(double css_pixels) noexcept;

// Whether a one-axis delta in CSS pixels can be a mouse wheel step of Chrome on ChromeOS:
// a whole number of pixels, divided by the browser's page zoom.
[[nodiscard]] bool is_chromeos_wheel_step(double css_pixels) noexcept;

// The fallback rule where no platform hint exists. Wheel events that arrive close together
// are one burst, and a burst keeps the kind of its first event: one that starts with whole
// 120-unit notches is a mouse wheel and stays one (a free-spinning wheel may follow with
// partial steps), one that starts with a partial step is a touchpad and stays one (a fast
// flick may land on a whole 120).
class WheelBurstClassifier {
 public:
  using Clock = std::chrono::steady_clock;

  // Events further apart than this start a new burst.
  static constexpr std::chrono::milliseconds kBurstGap{400};

  // True when the event belongs to a touchpad burst. `hint`, when known, decides the
  // burst outright. An event with no delta keeps the current burst's kind.
  [[nodiscard]] bool is_trackpad(QPoint angle_delta, Clock::time_point now, WheelSourceHint hint) noexcept;
  [[nodiscard]] bool is_trackpad(const WheelEvidence& evidence, Clock::time_point now) noexcept;
  void reset() noexcept;

  [[nodiscard]] static bool whole_notches(QPoint angle_delta) noexcept;

 private:
  bool in_burst_{false};
  bool trackpad_{false};
  Clock::time_point last_event_{};
};

// True when a wheel event with no scroll phase is a touchpad's scroll rather than a mouse
// wheel step. Automatic asks the platform first (the device type Qt reports, Windows raw
// input, the browser page hook), then the burst rule; on platforms that report scroll
// phases (macOS, Wayland) it answers false. Stateful: call once per event.
[[nodiscard]] bool unphased_wheel_event_is_trackpad(const QWheelEvent& event, ScrollDevicePreference preference);

// Windows: what a wheel message says about its device, from the precision touchpad's own
// reports (raw input). `since_two_contacts_ms` is how long ago the touchpad last reported
// two or more fingers, negative when it never did; `foreground` whether Patchy has the
// keyboard focus, which is when Windows sends it those reports.
[[nodiscard]] WheelEvidence windows_wheel_evidence(bool touchpad_reports_available, bool foreground,
                                                   long long since_two_contacts_ms,
                                                   bool message_source_is_touchpad) noexcept;

// The decision itself, for tests: `classifier` carries the burst.
[[nodiscard]] bool wheel_evidence_is_trackpad(WheelBurstClassifier& classifier, WheelEvidence evidence,
                                              ScrollDevicePreference preference, bool platform_reports_phases,
                                              WheelBurstClassifier::Clock::time_point now) noexcept;

// A stepped wheel zoom, including whole mouse ticks a browser combined in one report.
[[nodiscard]] double stepped_wheel_zoom_factor(const QWheelEvent& event, int primary_delta) noexcept;

// The pan for such an event in widget pixels: the browser's exact pixels when the page
// hook has them, Qt's pixel delta when there is one, else the angle delta at the
// 100 px per 120 units a browser scrolls by. Call once per event: in the web build it
// takes the page hook's deltas, which serve one event only.
[[nodiscard]] QPointF unphased_scroll_pixel_delta(const QWheelEvent& event);

// Widget pixels the view pans per pixel of that delta: 1, except in the web build at an
// interface scale other than 100%, where the page shows Patchy's pixels scaled.
[[nodiscard]] double unphased_scroll_pan_scale();

// Whether such an event zooms as a pinch: it carries Ctrl. In the web build on a Mac Qt
// turns the browser's Ctrl into Meta, so the page hook's own field counts too.
[[nodiscard]] bool unphased_scroll_is_pinch(const QWheelEvent& event);

// The zoom factor for a pinch, which these platforms deliver as Ctrl plus such an event.
// `scroll_pixels` is unphased_scroll_pixel_delta's answer for the same event.
[[nodiscard]] double unphased_pinch_zoom_factor(const QWheelEvent& event, QPointF scroll_pixels);

// Starts the platform hints: the native event filter on Windows, the page's wheel
// listener in the web build. Safe to call more than once; needs the application object.
void install_wheel_source_hints();

// The platform's evidence for the newest native wheel event (the hint, for
// PATCHY_WHEEL_TRACE); `event` supplies the notch test where the platform has none.
[[nodiscard]] WheelEvidence current_wheel_evidence(const QWheelEvent& event);
[[nodiscard]] WheelSourceHint current_wheel_source_hint();

// Tests: forget the running burst so the next event starts a new one.
void reset_wheel_burst_for_testing();

}  // namespace patchy::ui
