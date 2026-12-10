// Direct Manipulation for a precision touchpad over the canvas (see touchpad_manipulation.hpp
// and docs/view-navigation-wheel.md, "Windows: Direct Manipulation").

#include "ui/touchpad_manipulation.hpp"

#include "ui/canvas_widget.hpp"

#include <QAbstractNativeEventFilter>
#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <QWindow>
#include <QtGlobal>

#include <cmath>
#include <cstdio>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <directmanipulation.h>
#include <wrl/client.h>

#include <map>
#endif

namespace patchy::ui {

void TouchpadManipulationTracker::reset() noexcept {
  last_x_ = 0.0;
  last_y_ = 0.0;
  last_scale_ = 1.0;
}

TouchpadManipulationTracker::Step TouchpadManipulationTracker::update(double x, double y, double scale,
                                                                      double device_pixel_ratio) noexcept {
  Step step;
  if (!(scale > 0.0) || !std::isfinite(scale) || !std::isfinite(x) || !std::isfinite(y)) {
    return step;
  }
  // Direct Manipulation reports single-precision values: a pure pan holds its scale to
  // within this.
  constexpr double kScaleEpsilon = 3e-5;
  const auto ratio = scale / last_scale_;
  if (std::abs(ratio - 1.0) > kScaleEpsilon) {
    step.zoom = ratio;
  } else {
    const auto pixel_ratio = device_pixel_ratio > 0.0 ? device_pixel_ratio : 1.0;
    step.pan = QPointF((x - last_x_) / pixel_ratio, (y - last_y_) / pixel_ratio);
  }
  last_x_ = x;
  last_y_ = y;
  last_scale_ = scale;
  return step;
}

#ifdef Q_OS_WIN

namespace {

using Microsoft::WRL::ComPtr;

bool manipulation_trace_enabled() noexcept {
  static const bool enabled = qEnvironmentVariableIsSet("PATCHY_WHEEL_TRACE");
  return enabled;
}

// Set to 0 to leave the touchpad to the wheel-message path (for comparing the two).
bool manipulation_allowed() noexcept {
  static const bool allowed = qEnvironmentVariable("PATCHY_TOUCHPAD_DIRECT_MANIPULATION") != QStringLiteral("0");
  return allowed;
}

// The viewport is only a surface for the gesture: its size never matters, and it is put
// back to this rectangle after each gesture so the transform starts from identity.
constexpr float kViewportSize = 10000.0f;

class ManipulationController;

class ViewportHandler final : public IDirectManipulationViewportEventHandler {
 public:
  ViewportHandler(ManipulationController* controller, HWND window) : controller_(controller), window_(window) {}

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) {
      return E_POINTER;
    }
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IDirectManipulationViewportEventHandler)) {
      *object = static_cast<IDirectManipulationViewportEventHandler*>(this);
      AddRef();
      return S_OK;
    }
    *object = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&references_)); }
  ULONG STDMETHODCALLTYPE Release() override {
    const auto remaining = InterlockedDecrement(&references_);
    if (remaining == 0) {
      delete this;
    }
    return static_cast<ULONG>(remaining);
  }

  HRESULT STDMETHODCALLTYPE OnViewportStatusChanged(IDirectManipulationViewport* viewport,
                                                    DIRECTMANIPULATION_STATUS current,
                                                    DIRECTMANIPULATION_STATUS previous) override;
  HRESULT STDMETHODCALLTYPE OnViewportUpdated(IDirectManipulationViewport* viewport) override {
    Q_UNUSED(viewport);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnContentUpdated(IDirectManipulationViewport* viewport,
                                             IDirectManipulationContent* content) override;

  void detach() noexcept { controller_ = nullptr; }
  [[nodiscard]] DIRECTMANIPULATION_STATUS status() const noexcept { return status_; }

 private:
  ~ViewportHandler() = default;

  LONG references_{1};
  ManipulationController* controller_;
  HWND window_;
  DIRECTMANIPULATION_STATUS status_{DIRECTMANIPULATION_BUILDING};
  TouchpadManipulationTracker tracker_;
};

struct WindowManipulation {
  ComPtr<IDirectManipulationManager> manager;
  ComPtr<IDirectManipulationUpdateManager> update_manager;
  ComPtr<IDirectManipulationViewport> viewport;
  ComPtr<ViewportHandler> handler;
  DWORD handler_cookie{0};
  bool usable{false};
};

class ManipulationController final : public QObject, public QAbstractNativeEventFilter {
 public:
  ManipulationController() {
    update_timer_.setInterval(8);
    update_timer_.setTimerType(Qt::PreciseTimer);
    QObject::connect(&update_timer_, &QTimer::timeout, this, [this] { pump(); });
  }

  bool nativeEventFilter(const QByteArray& event_type, void* message, qintptr* result) override {
    Q_UNUSED(event_type);
    Q_UNUSED(result);
    const auto* native_message = static_cast<const MSG*>(message);
    if (native_message == nullptr) {
      return false;
    }
    if (native_message->message == DM_POINTERHITTEST) {
      on_pointer_hit_test(native_message->hwnd, GET_POINTERID_WPARAM(native_message->wParam));
    } else if (native_message->message == WM_NCDESTROY) {
      forget(native_message->hwnd);
    }
    return false;
  }

  void ensure(HWND window) {
    if (window == nullptr || windows_.find(window) != windows_.end()) {
      return;
    }
    auto& state = windows_[window];
    const auto step = [&](const char* what, HRESULT result) {
      if (FAILED(result) && manipulation_trace_enabled()) {
        std::fprintf(stderr, "[touchpad] %s failed 0x%08lX\n", what, static_cast<unsigned long>(result));
      }
      return SUCCEEDED(result);
    };
    if (!step("create manager", CoCreateInstance(__uuidof(DirectManipulationManager), nullptr, CLSCTX_INPROC_SERVER,
                                                 IID_PPV_ARGS(&state.manager))) ||
        !step("update manager", state.manager->GetUpdateManager(IID_PPV_ARGS(&state.update_manager))) ||
        !step("create viewport", state.manager->CreateViewport(nullptr, window, IID_PPV_ARGS(&state.viewport)))) {
      return;
    }
    // Pan on both axes with no rails (a gesture may start diagonally), inertia after the
    // fingers lift, and pinch scaling.
    const auto configuration = DIRECTMANIPULATION_CONFIGURATION_INTERACTION |
                               DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_X |
                               DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_Y |
                               DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_INERTIA |
                               DIRECTMANIPULATION_CONFIGURATION_SCALING;
    state.handler.Attach(new ViewportHandler(this, window));
    const RECT viewport_rect{0, 0, static_cast<LONG>(kViewportSize), static_cast<LONG>(kViewportSize)};
    if (!step("configuration", state.viewport->ActivateConfiguration(configuration)) ||
        !step("manual update", state.viewport->SetViewportOptions(DIRECTMANIPULATION_VIEWPORT_OPTIONS_MANUALUPDATE)) ||
        !step("event handler", state.viewport->AddEventHandler(window, state.handler.Get(), &state.handler_cookie)) ||
        !step("viewport rect", state.viewport->SetViewportRect(&viewport_rect)) ||
        !step("activate", state.manager->Activate(window)) || !step("enable", state.viewport->Enable()) ||
        !step("first update", state.update_manager->Update(nullptr))) {
      return;
    }
    state.usable = true;
    if (manipulation_trace_enabled()) {
      std::fprintf(stderr, "[touchpad] viewport ready for window %p\n", static_cast<void*>(window));
    }
  }

  void on_status_changed(HWND window, DIRECTMANIPULATION_STATUS current) {
    if (manipulation_trace_enabled()) {
      std::fprintf(stderr, "[touchpad] window %p status %d\n", static_cast<void*>(window), static_cast<int>(current));
    }
    if (current == DIRECTMANIPULATION_RUNNING || current == DIRECTMANIPULATION_INERTIA) {
      if (!update_timer_.isActive()) {
        update_timer_.start();
      }
    }
  }

  void on_step(const TouchpadManipulationTracker::Step& step) {
    if (step.empty() || target_.isNull()) {
      return;
    }
    if (manipulation_trace_enabled()) {
      std::fprintf(stderr, "[touchpad] pan=(%.2f,%.2f) zoom=%.5f\n", step.pan.x(), step.pan.y(), step.zoom);
    }
    target_->apply_touchpad_manipulation(step.pan, step.zoom, QPointF(target_->mapFromGlobal(QCursor::pos())));
  }

  [[nodiscard]] double target_device_pixel_ratio() const {
    return target_.isNull() ? 1.0 : target_->devicePixelRatioF();
  }

  // Lets go of every viewport while COM is still up (Qt shuts it down with the platform
  // plugin, before the application object's children are deleted).
  void shutdown() {
    update_timer_.stop();
    while (!windows_.empty()) {
      forget(windows_.begin()->first);
    }
  }

 private:
  void on_pointer_hit_test(HWND window, UINT32 pointer_id) {
    POINTER_INPUT_TYPE type = PT_POINTER;
    if (GetPointerType(pointer_id, &type) == FALSE || type != PT_TOUCHPAD) {
      return;
    }
    // Only a contact over a canvas is taken; over a panel or a list the touchpad stays a
    // wheel, which is what scrolls those. A dialog that blocks the canvas blocks this too.
    auto* canvas = qobject_cast<CanvasWidget*>(QApplication::widgetAt(QCursor::pos()));
    if (canvas != nullptr) {
      if (const auto* modal = QApplication::activeModalWidget();
          modal != nullptr && modal != canvas->window() && !modal->isAncestorOf(canvas)) {
        canvas = nullptr;
      }
    }
    if (canvas == nullptr || !canvas->accepts_touchpad_manipulation()) {
      if (manipulation_trace_enabled()) {
        std::fprintf(stderr, "[touchpad] contact %u not over a free canvas\n", pointer_id);
      }
      return;
    }
    ensure(window);
    const auto found = windows_.find(window);
    if (found == windows_.end() || !found->second.usable) {
      return;
    }
    const auto result = found->second.viewport->SetContact(pointer_id);
    if (manipulation_trace_enabled()) {
      std::fprintf(stderr, "[touchpad] contact %u taken for window %p: 0x%08lX\n", pointer_id,
                   static_cast<void*>(window), static_cast<unsigned long>(result));
    }
    if (SUCCEEDED(result)) {
      target_ = canvas;
    }
  }

  void pump() {
    bool active = false;
    for (auto& [window, state] : windows_) {
      if (!state.usable) {
        continue;
      }
      const auto status = state.handler->status();
      if (status == DIRECTMANIPULATION_RUNNING || status == DIRECTMANIPULATION_INERTIA) {
        active = true;
        state.update_manager->Update(nullptr);
      }
    }
    if (!active) {
      update_timer_.stop();
    }
  }

  void forget(HWND window) {
    const auto found = windows_.find(window);
    if (found == windows_.end()) {
      return;
    }
    auto& state = found->second;
    if (state.handler != nullptr) {
      state.handler->detach();
    }
    if (state.viewport != nullptr) {
      state.viewport->Stop();
      if (state.handler_cookie != 0) {
        state.viewport->RemoveEventHandler(state.handler_cookie);
      }
      state.viewport->Abandon();
    }
    if (state.manager != nullptr) {
      state.manager->Deactivate(window);
    }
    windows_.erase(found);
  }

  std::map<HWND, WindowManipulation> windows_;
  QPointer<CanvasWidget> target_;
  QTimer update_timer_;
};

HRESULT STDMETHODCALLTYPE ViewportHandler::OnViewportStatusChanged(IDirectManipulationViewport* viewport,
                                                                   DIRECTMANIPULATION_STATUS current,
                                                                   DIRECTMANIPULATION_STATUS previous) {
  status_ = current;
  if (current == previous) {
    return S_OK;
  }
  if (previous == DIRECTMANIPULATION_ENABLED || current == DIRECTMANIPULATION_READY ||
      (previous == DIRECTMANIPULATION_INERTIA && current != DIRECTMANIPULATION_INERTIA)) {
    // A gesture begins or has ended: back to identity, so the next transform is its own.
    viewport->ZoomToRect(0.0f, 0.0f, kViewportSize, kViewportSize, FALSE);
    tracker_.reset();
  }
  if (controller_ != nullptr) {
    controller_->on_status_changed(window_, current);
  }
  return S_OK;
}

HRESULT STDMETHODCALLTYPE ViewportHandler::OnContentUpdated(IDirectManipulationViewport* viewport,
                                                            IDirectManipulationContent* content) {
  Q_UNUSED(viewport);
  float transform[6] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
  const auto result = content->GetContentTransform(transform, 6);
  if (FAILED(result) || controller_ == nullptr) {
    return result;
  }
  controller_->on_step(tracker_.update(transform[4], transform[5], transform[0],
                                       controller_->target_device_pixel_ratio()));
  return S_OK;
}

ManipulationController* manipulation_controller() {
  // Lives as long as the application: it filters native events and owns COM objects that
  // must go before COM does.
  static QPointer<QCoreApplication> installed_for;
  static ManipulationController* controller = nullptr;
  auto* app = QCoreApplication::instance();
  if (app == nullptr || !manipulation_allowed() ||
      QGuiApplication::platformName().compare(QStringLiteral("windows"), Qt::CaseInsensitive) != 0) {
    return nullptr;
  }
  if (installed_for != app) {
    controller = new ManipulationController();
    controller->setParent(app);
    app->installNativeEventFilter(controller);
    QObject::connect(app, &QCoreApplication::aboutToQuit, controller, [filter = controller] {
      if (auto* current = QCoreApplication::instance()) {
        current->removeNativeEventFilter(filter);
      }
      filter->shutdown();
    });
    installed_for = app;
  }
  return controller;
}

}  // namespace

void install_touchpad_direct_manipulation() {
  manipulation_controller();
}

void ensure_touchpad_direct_manipulation(QWidget* widget) {
  auto* controller = manipulation_controller();
  if (controller == nullptr || widget == nullptr) {
    return;
  }
  const auto* top_level = widget->window();
  if (top_level == nullptr || top_level->windowHandle() == nullptr || top_level->windowHandle()->handle() == nullptr) {
    return;  // no native window yet: the first contact creates the viewport
  }
  controller->ensure(reinterpret_cast<HWND>(top_level->winId()));
}

#else

void install_touchpad_direct_manipulation() {}

void ensure_touchpad_direct_manipulation(QWidget* widget) {
  Q_UNUSED(widget);
}

#endif

}  // namespace patchy::ui
