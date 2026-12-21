#include "ui/space_key_grab.hpp"

#include <QApplication>
#include <QCursor>
#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QWindow>

#include <utility>

namespace patchy::ui {

namespace {

// A held Space repeats many times a second on every usual keyboard setting; this long without
// one, the release was missed or the key does not repeat, and either way the grab has no use.
constexpr int kSilenceLimitMs = 5000;

SpaceKeyGrabBackend& test_backend() {
  static SpaceKeyGrabBackend backend;
  return backend;
}

int& test_silence_limit_ms() {
  static int limit = 0;
  return limit;
}

bool grab_available() {
  return static_cast<bool>(test_backend().grab) || QGuiApplication::platformName() == QLatin1String("xcb");
}

class SpaceKeyGrab final : public QObject {
 public:
  explicit SpaceKeyGrab(QObject* parent) : QObject(parent) {
    silence_.setSingleShot(true);
    connect(&silence_, &QTimer::timeout, this, [this] { end(); });
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
      if (state != Qt::ApplicationActive) {
        end();
      }
    });
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { end(); });
  }

  void begin(QWidget* widget) {
    auto* top = widget->window();
    if (active_ && window_ != top) {
      end();
    }
    if (!active_) {
      active_ = true;
      qApp->installEventFilter(this);
    }
    window_ = top;
    take();
    heard_space();
  }

  void end() {
    if (!active_) {
      return;
    }
    active_ = false;
    qApp->removeEventFilter(this);
    silence_.stop();
    // An open popup has the keyboard by Qt's own grab, which the same ungrab would drop: Qt
    // lets go of it when the popup closes.
    if (grabbed_ && !window_.isNull() && QApplication::activePopupWidget() == nullptr) {
      if (auto* handle = window_->windowHandle(); handle != nullptr) {
        if (const auto& backend = test_backend(); backend.ungrab) {
          backend.ungrab(handle);
        } else {
          handle->setKeyboardGrabEnabled(false);
          // Qt's xcb plug-in only queues the ungrab and sends its queue when it next reads X
          // events. Ended from a timer with the pointer still, that is the user's next key or
          // move, and the desktop's keys stay taken until then (seen on a KDE X11 session). A
          // request that waits for its answer sends the queue now; the pointer query is the one
          // Qt offers.
          if (const auto* screen = handle->screen(); screen != nullptr) {
            static_cast<void>(QCursor::pos(screen));
          }
        }
      }
    }
    grabbed_ = retake_ = false;
    window_.clear();
  }

  [[nodiscard]] bool active() const noexcept { return active_; }
  [[nodiscard]] bool holds(const QWidget* widget) const { return active_ && window_ == widget->window(); }

 protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    switch (event->type()) {
      case QEvent::KeyPress:
        if (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Space) {
          // A repeat of the held key. Ask again only when the grab may be gone: a popup that
          // closed in between took it along, or the first request was refused. The event comes
          // by here once for every widget it is offered to.
          if (!grabbed_ || retake_) {
            take();
          }
          heard_space();
        }
        break;
      case QEvent::KeyRelease:
        if (auto* key = static_cast<QKeyEvent*>(event); key->key() == Qt::Key_Space) {
          if (key->isAutoRepeat()) {
            heard_space();
          } else {
            end();
          }
        }
        break;
      case QEvent::WindowDeactivate:
      case QEvent::Hide:
      case QEvent::Close:
        if (watched == window_) {
          end();
        }
        break;
      case QEvent::ApplicationDeactivate:
        end();
        break;
      default:
        break;
    }
    return false;
  }

 private:
  void take() {
    if (window_.isNull()) {
      end();
      return;
    }
    if (QApplication::activePopupWidget() != nullptr) {
      // The popup's own grab keeps the desktop's shortcuts out, and goes when it closes.
      retake_ = true;
      return;
    }
    auto* handle = window_->windowHandle();
    if (handle == nullptr) {
      return;
    }
    const auto& backend = test_backend();
    if (backend.grab ? backend.grab(handle) : handle->setKeyboardGrabEnabled(true)) {
      grabbed_ = true;
      retake_ = false;
    }
  }

  void heard_space() {
    const auto limit = test_silence_limit_ms();
    silence_.start(limit > 0 ? limit : kSilenceLimitMs);
  }

  QPointer<QWidget> window_;
  QTimer silence_;
  bool active_{false};
  bool grabbed_{false};
  bool retake_{false};
};

// Owned by the application object, so it goes with it and a later application gets its own.
SpaceKeyGrab* shared_grab(bool create) {
  static QPointer<SpaceKeyGrab> grab;
  if (grab.isNull() && create && qApp != nullptr) {
    grab = new SpaceKeyGrab(qApp);
  }
  return grab.data();
}

}  // namespace

void begin_space_key_grab(QWidget* widget) {
  if (widget == nullptr || !grab_available()) {
    return;
  }
  if (auto* grab = shared_grab(true); grab != nullptr) {
    grab->begin(widget);
  }
}

void end_space_key_grab(const QWidget* widget) {
  auto* grab = shared_grab(false);
  if (grab == nullptr || (widget != nullptr && !grab->holds(widget))) {
    return;
  }
  grab->end();
}

bool space_key_grab_active() {
  const auto* grab = shared_grab(false);
  return grab != nullptr && grab->active();
}

void set_space_key_grab_backend_for_testing(SpaceKeyGrabBackend backend, int silence_limit_ms) {
  end_space_key_grab();
  test_backend() = std::move(backend);
  test_silence_limit_ms() = silence_limit_ms;
}

}  // namespace patchy::ui
