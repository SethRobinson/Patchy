#pragma once

// Telling a touchpad's two-finger scroll from a mouse wheel where the system sends both
// as plain wheel events with no scroll phase: Windows, X11 and browsers (GitHub issue 805).
// macOS and Wayland report a phase and never come here. docs/view-navigation.md,
// "Wheel and trackpad scrolling", has the rules and what was and was not measured.

#include <QPoint>
#include <QPointF>
#include <QString>

#include <chrono>

class QWheelEvent;

namespace patchy::ui {

// Preferences > Tools > Scrolling device (settings key input/scrollDevice). The stored
// tokens are a compatibility contract: "auto", "wheel", "trackpad".
enum class ScrollDevicePreference { Automatic, MouseWheel, Trackpad };

inline constexpr ScrollDevicePreference kScrollDeviceDefault = ScrollDevicePreference::Automatic;

[[nodiscard]] QString scroll_device_settings_token(ScrollDevicePreference preference);
[[nodiscard]] ScrollDevicePreference scroll_device_from_settings_token(const QString& token) noexcept;

// What the platform itself says about the device behind the newest wheel event.
enum class WheelSourceHint { Unknown, MouseWheel, Trackpad };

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
  void reset() noexcept;

  [[nodiscard]] static bool whole_notches(QPoint angle_delta) noexcept;

 private:
  bool in_burst_{false};
  bool trackpad_{false};
  Clock::time_point last_event_{};
};

// True when a wheel event with no scroll phase is a touchpad's scroll rather than a mouse
// wheel step. Automatic asks the platform first (the device type Qt reports, the Windows
// message source, the browser page hook), then the burst rule; on platforms that report
// scroll phases (macOS, Wayland) and in a browser that gives no hint it answers false.
// Stateful: call once per event.
[[nodiscard]] bool unphased_wheel_event_is_trackpad(const QWheelEvent& event, ScrollDevicePreference preference);

// The pan for such an event in widget pixels: the browser's exact pixels when the page
// hook has them, Qt's pixel delta when there is one, else the angle delta at the
// 100 px per 120 units a browser scrolls by. Call once per event: in the web build it
// takes the page hook's deltas, which serve one event only.
[[nodiscard]] QPointF unphased_scroll_pixel_delta(const QWheelEvent& event);

// The zoom factor for a pinch, which these platforms deliver as Ctrl plus such an event.
// `scroll_pixels` is unphased_scroll_pixel_delta's answer for the same event.
[[nodiscard]] double unphased_pinch_zoom_factor(const QWheelEvent& event, QPointF scroll_pixels);

// Starts the platform hints: the native event filter on Windows, the page's wheel
// listener in the web build. Safe to call more than once; needs the application object.
void install_wheel_source_hints();

// The hint for the newest native wheel event, for PATCHY_WHEEL_TRACE.
[[nodiscard]] WheelSourceHint current_wheel_source_hint();

// Tests: forget the running burst so the next event starts a new one.
void reset_wheel_burst_for_testing();

}  // namespace patchy::ui
