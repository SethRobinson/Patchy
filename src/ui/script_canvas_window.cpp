// Script canvas windows (docs/scripting.md): the interactive surface scripts
// draw games/demos into. The JS-visible QObject owns a non-modal QDialog (via
// run_non_modal_dialog, per the dialog rules) holding a 1:1 QImage blit widget;
// input events and the ~60fps frame tick enter script code exclusively through
// ScriptEngineHost::call_script_callback so every entry shares the watchdog and
// error handling. An open window keeps the script run alive. Wheel, resize and
// move notifications are coalesced into one delivery per notify_timer_ pass. Keys
// typed in the window go to the script, not to Patchy's hotkeys
// (script_window_claims_key), and onClose runs after any close but the run's own
// teardown, before the run ends. Keys and clicks that arrive while script code is on the
// stack wait in pending_input_ and reach the script, in order, once it is free.

#include "ui/script_canvas_window.hpp"

#include "ui/app_settings.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/main_window.hpp"
#include "ui/script_api.hpp"
#include "ui/script_engine.hpp"

#include <QDialog>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJSEngine>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QScreen>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace patchy::ui {

namespace {

// Plain (non-Q_OBJECT) widget that blits the window's surface image 1:1.
// A fixed window takes the surface's size; a resizable one starts there and follows the
// window between kScriptCanvasMinimumSize and kScriptCanvasMaximumSize.
class SurfaceWidget : public QWidget {
public:
  SurfaceWidget(QImage& surface, bool resizable, QWidget* parent) : QWidget(parent), surface_(surface) {
    if (resizable) {
      setMinimumSize(kScriptCanvasMinimumSize, kScriptCanvasMinimumSize);
      setMaximumSize(kScriptCanvasMaximumSize, kScriptCanvasMaximumSize);
      setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    } else {
      setFixedSize(surface_.size());
    }
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
  }

  [[nodiscard]] QSize sizeHint() const override { return surface_.size(); }

protected:
  void paintEvent(QPaintEvent* event) override {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.drawImage(0, 0, surface_);
  }

private:
  QImage& surface_;
};

// One wheel notch is 120 angle units (15 degrees in eighths). A device that reports only
// pixels (some trackpads) counts about 50 pixels of travel as one step.
constexpr double kWheelAngleUnitsPerStep = 120.0;
constexpr double kWheelPixelsPerStep = 50.0;

// Wheel, resize and move notifications wait this long, so a stream of them reaches
// the script as one call per pass with the latest values.
constexpr int kNotifyCoalesceMs = 16;

// How often onClose tries again while script code is on the stack.
constexpr int kCloseRetryMs = 16;

// How often queued input tries again while script code is on the stack, and how much of it
// waits at most: a script stuck in one callback cannot grow the queue without end.
constexpr int kInputRetryMs = 16;
constexpr std::size_t kMaxPendingInput = 64;

// Patchy's hotkeys are application shortcuts, so without this a key typed in a script
// window runs a main window command (Delete clears the active document's layer, P picks
// the Pen tool, Tab hides the panels) and never reaches the script. The window claims, at
// the ShortcutOverride, every key typed without Ctrl, Alt or Command (Shift and keypad keys
// included). With one of those held a Patchy hotkey still runs (Ctrl+S, Ctrl+Q), and a
// combination no hotkey uses reaches the script as before.
bool script_window_claims_key(const QKeyEvent& event) {
  return (event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == Qt::NoModifier;
}

bool frame_on_any_screen(const QRect& frame) {
  const auto screens = QGuiApplication::screens();
  return std::any_of(screens.begin(), screens.end(), [&frame](const QScreen* screen) {
    return screen != nullptr && screen->availableGeometry().intersects(frame);
  });
}

}  // namespace

QString script_window_position_key(const QString& script_id, const QString& title) {
  return QStringLiteral("scriptWindowPositions/") + QString::fromLatin1(QUrl::toPercentEncoding(script_id)) +
         QLatin1Char('|') + QString::fromLatin1(QUrl::toPercentEncoding(title));
}

// ---------------------------------------------------------------------------
// ScriptCanvasGraphics

ScriptCanvasGraphics::ScriptCanvasGraphics(ScriptCanvasWindow& window)
    : QObject(&window), window_(window) {}

void ScriptCanvasGraphics::clear(const QString& color) {
  window_.surface().fill(QColor(color));
}

void ScriptCanvasGraphics::fillRect(double x, double y, double width, double height,
                                    const QString& color) {
  QPainter painter(&window_.surface());
  painter.fillRect(QRectF(x, y, width, height), QColor(color));
}

void ScriptCanvasGraphics::strokeRect(double x, double y, double width, double height,
                                      const QString& color, double lineWidth) {
  QPainter painter(&window_.surface());
  painter.setPen(QPen(QColor(color), lineWidth));
  painter.drawRect(QRectF(x, y, width, height));
}

void ScriptCanvasGraphics::line(double x1, double y1, double x2, double y2, const QString& color,
                                double lineWidth) {
  QPainter painter(&window_.surface());
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(QColor(color), lineWidth));
  painter.drawLine(QPointF(x1, y1), QPointF(x2, y2));
}

void ScriptCanvasGraphics::circle(double centerX, double centerY, double radius,
                                  const QString& color, bool filled, double lineWidth) {
  QPainter painter(&window_.surface());
  painter.setRenderHint(QPainter::Antialiasing);
  if (filled) {
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(color));
  } else {
    painter.setPen(QPen(QColor(color), lineWidth));
    painter.setBrush(Qt::NoBrush);
  }
  painter.drawEllipse(QPointF(centerX, centerY), radius, radius);
}

void ScriptCanvasGraphics::text(double x, double y, const QString& value, const QString& color,
                                double sizePt) {
  QPainter painter(&window_.surface());
  painter.setRenderHint(QPainter::TextAntialiasing);
  QFont font = painter.font();
  font.setPointSizeF(std::max(1.0, sizePt));
  painter.setFont(font);
  painter.setPen(QColor(color));
  painter.drawText(QPointF(x, y), value);
}

void ScriptCanvasGraphics::drawImage(const QJSValue& source, double x, double y) {
  QImage image;
  if (auto* layer_wrapper = qobject_cast<ScriptLayerObject*>(source.toQObject())) {
    // Draw a document layer's pixels (const read; reads must not bump revisions).
    // The engine host resolves the layer; a stale wrapper throws there.
    ScriptEngineHost* host = &window_.host();
    const auto* document = host->session_document_const(layer_wrapper->session_id());
    const auto* layer = document != nullptr ? document->find_layer(layer_wrapper->layer_id()) : nullptr;
    if (layer == nullptr) {
      host->throw_js_error(ScriptEngineHost::tr("The layer no longer exists."));
      return;
    }
    const auto& pixels = layer->pixels();
    if (pixels.empty() || pixels.format().channels != 4 ||
        pixels.format().bit_depth != BitDepth::UInt8) {
      return;
    }
    image = QImage(pixels.data().data(), pixels.width(), pixels.height(),
                   static_cast<qsizetype>(pixels.stride_bytes()), QImage::Format_RGBA8888)
                .copy();
  } else if (source.isObject()) {
    const int width = source.property(QStringLiteral("width")).toInt();
    const int height = source.property(QStringLiteral("height")).toInt();
    const auto data = source.property(QStringLiteral("data")).toVariant().toByteArray();
    if (width < 1 || height < 1 ||
        data.size() != static_cast<qsizetype>(width) * height * 4) {
      return;
    }
    image = QImage(reinterpret_cast<const uchar*>(data.constData()), width, height,
                   static_cast<qsizetype>(width) * 4, QImage::Format_RGBA8888)
                .copy();
  }
  if (image.isNull()) {
    return;
  }
  QPainter painter(&window_.surface());
  painter.drawImage(QPointF(x, y), image);
}

// ---------------------------------------------------------------------------
// ScriptCanvasWindow

ScriptCanvasWindow::ScriptCanvasWindow(ScriptEngineHost& host, const ScriptCanvasOptions& options)
    : host_(host), options_(options), surface_(options.width, options.height, QImage::Format_RGBA8888) {
  surface_.fill(Qt::black);
  reported_size_ = surface_.size();
  graphics_ = new ScriptCanvasGraphics(*this);

  auto* dialog = new QDialog(&host_.window());
  dialog_ = dialog;
  dialog->setObjectName(QStringLiteral("scriptCanvasWindowDialog"));
  dialog->setWindowTitle(options_.title);
  dialog->setAttribute(Qt::WA_DeleteOnClose, false);
  auto* layout = new QVBoxLayout(dialog);
  layout->setContentsMargins(0, 0, 0, 0);
  // A fixed window is exactly the surface: no blank band when dragged larger (#791).
  layout->setSizeConstraint(options_.resizable ? QLayout::SetDefaultConstraint : QLayout::SetFixedSize);
  auto* surface_widget = new SurfaceWidget(surface_, options_.resizable, dialog);
  surface_widget_ = surface_widget;
  surface_widget->setObjectName(QStringLiteral("scriptCanvasSurface"));
  layout->addWidget(surface_widget);
  if (options_.resizable) {
    dialog->resize(dialog->sizeHint());
  }
  dialog->installEventFilter(this);
  surface_widget->installEventFilter(this);
  connect(dialog, &QDialog::finished, this, [this](int) { handle_closed(); });

  notify_timer_ = new QTimer(this);
  notify_timer_->setSingleShot(true);
  notify_timer_->setInterval(kNotifyCoalesceMs);
  connect(notify_timer_, &QTimer::timeout, this, &ScriptCanvasWindow::deliver_notifications);

  close_timer_ = new QTimer(this);
  close_timer_->setSingleShot(true);
  connect(close_timer_, &QTimer::timeout, this, &ScriptCanvasWindow::deliver_close);

  input_timer_ = new QTimer(this);
  input_timer_->setSingleShot(true);
  connect(input_timer_, &QTimer::timeout, this, &ScriptCanvasWindow::deliver_pending_input);

  frame_timer_ = new QTimer(this);
  frame_timer_->setInterval(16);
  // Single-shot, re-armed at the end of fire_frame: a frame whose handler
  // runs longer than the interval must never leave a permanently-expired
  // repeating timer in the queue, which any event dispatch mid-script would
  // fire forever (on wasm that froze the tab beyond recovery).
  frame_timer_->setSingleShot(true);
  connect(frame_timer_, &QTimer::timeout, this, &ScriptCanvasWindow::fire_frame);

  // Deliberately NOT run_non_modal_dialog: that helper parks the caller in a
  // nested event loop until the dialog finishes, and the calling script must
  // keep executing while its window is open. Its macOS above-parent anchoring
  // is still required for any bypassing path, so apply it directly; the
  // auto-reject-with-parent clause is moot (the parent is the main window).
  keep_dialog_above_parent_window(*dialog);
  dialog->setModal(false);
  dialog->setWindowModality(Qt::NonModal);
  place_initial_position();
  dialog->show();
  dialog->raise();
  dialog->activateWindow();
  surface_widget->setFocus();
  // The frame margins exist only once the window is shown: check the placement again
  // then, so the whole frame sits on the screen. Moves before this are not reported.
  QTimer::singleShot(0, this, [this] {
    if (dialog_ == nullptr || !dialog_->isVisible()) {
      return;
    }
    if (dialog_->testAttribute(Qt::WA_Moved)) {
      dialog_->move(on_screen_position(dialog_->pos()));
    }
    reported_position_ = dialog_->pos();
    position_known_ = true;
  });
}

void ScriptCanvasWindow::place_initial_position() {
  // A remembered position wins over the script's x/y; one that no connected screen shows
  // (a monitor unplugged) is dropped and the window opens as it would without it.
  if (options_.remember_position) {
    const auto stored = app_settings().value(script_window_position_key(options_.script_id, options_.title));
    if (stored.canConvert<QPoint>()) {
      const QPoint position = stored.toPoint();
      const QSize frame_size = dialog_->frameGeometry().size().expandedTo(dialog_->sizeHint());
      if (frame_on_any_screen(QRect(position, frame_size))) {
        dialog_->move(on_screen_position(position));
        return;
      }
    }
  }
  if (options_.x.has_value() || options_.y.has_value()) {
    // Qt centers a dialog on its parent at the first show unless it was moved: take
    // that center for a missing coordinate.
    const QRect owner = host_.window().frameGeometry();
    const QSize size = dialog_->sizeHint();
    const int x = options_.x.value_or(owner.center().x() - size.width() / 2);
    const int y = options_.y.value_or(owner.center().y() - size.height() / 2);
    dialog_->move(on_screen_position(QPoint(x, y)));
  }
}

QPoint ScriptCanvasWindow::on_screen_position(QPoint position) const {
  return dialog_ != nullptr ? keep_dialog_position_on_screen(*dialog_, position) : position;
}

ScriptCanvasWindow::~ScriptCanvasWindow() {
  if (dialog_ != nullptr) {
    dialog_->removeEventFilter(this);
    dialog_->deleteLater();
  }
}

int ScriptCanvasWindow::surface_width() const noexcept { return surface_.width(); }

int ScriptCanvasWindow::surface_height() const noexcept { return surface_.height(); }

int ScriptCanvasWindow::window_x() const { return dialog_ != nullptr ? dialog_->pos().x() : 0; }

int ScriptCanvasWindow::window_y() const { return dialog_ != nullptr ? dialog_->pos().y() : 0; }

QString ScriptCanvasWindow::screen_name() const {
  const QScreen* screen = dialog_ != nullptr ? dialog_->screen() : nullptr;
  return screen != nullptr ? screen->name() : QString();
}

void ScriptCanvasWindow::moveTo(double x, double y) {
  if (dialog_ == nullptr || !std::isfinite(x) || !std::isfinite(y)) {
    return;
  }
  const auto clamp_coordinate = [](double value) {
    return static_cast<int>(std::lround(std::clamp(value, -1.0e6, 1.0e6)));
  };
  dialog_->move(on_screen_position(QPoint(clamp_coordinate(x), clamp_coordinate(y))));
}

void ScriptCanvasWindow::follow_surface_widget_size(QSize size) {
  size = size.expandedTo(QSize(kScriptCanvasMinimumSize, kScriptCanvasMinimumSize))
             .boundedTo(QSize(kScriptCanvasMaximumSize, kScriptCanvasMaximumSize));
  if (size == surface_.size()) {
    return;
  }
  // The old pixels stay at the top left and new area starts black, so the window shows
  // the last frame until the script redraws in onResize or its next onFrame.
  QImage resized(size, QImage::Format_RGBA8888);
  resized.fill(Qt::black);  // color-literal-ok: the script's surface starts black, as at creation
  {
    QPainter painter(&resized);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.drawImage(0, 0, surface_);
  }
  surface_ = std::move(resized);
  emit surfaceSizeChanged();
  schedule_notifications();
}

void ScriptCanvasWindow::schedule_notifications() {
  if (!closing_ && !notify_timer_->isActive()) {
    notify_timer_->start();
  }
}

void ScriptCanvasWindow::deliver_notifications() {
  if (closing_ || !is_open()) {
    return;
  }
  if (!host_.script_callback_ready()) {
    notify_timer_->start();  // script code is on the stack: try again next pass
    return;
  }
  if (surface_.size() != reported_size_) {
    reported_size_ = surface_.size();
    if (on_resize_.isCallable() &&
        !host_.call_script_callback(on_resize_, QJSValueList{QJSValue(reported_size_.width()),
                                                             QJSValue(reported_size_.height())})) {
      return;
    }
    present();
  }
  if (closing_ || !is_open()) {
    return;
  }
  if (position_known_ && dialog_->pos() != reported_position_) {
    reported_position_ = dialog_->pos();
    if (on_move_.isCallable() &&
        !host_.call_script_callback(on_move_, QJSValueList{QJSValue(reported_position_.x()),
                                                           QJSValue(reported_position_.y())})) {
      return;
    }
  }
  if (closing_ || !is_open()) {
    return;
  }
  if (wheel_pending_) {
    wheel_pending_ = false;
    const QPointF steps = wheel_steps_;
    wheel_steps_ = QPointF();
    if (on_wheel_.isCallable()) {
      host_.call_script_callback(on_wheel_, QJSValueList{QJSValue(wheel_position_.x()), QJSValue(wheel_position_.y()),
                                                         QJSValue(steps.x()), QJSValue(steps.y())});
    }
  }
}

void ScriptCanvasWindow::save_remembered_position() const {
  if (!options_.remember_position || dialog_ == nullptr || !position_known_) {
    return;
  }
  auto settings = app_settings();
  settings.setValue(script_window_position_key(options_.script_id, options_.title), dialog_->pos());
}

QJSValue ScriptCanvasWindow::graphics() const {
  auto* engine = const_cast<ScriptEngineHost&>(host_).engine();
  return engine != nullptr ? engine->newQObject(graphics_) : QJSValue();
}

void ScriptCanvasWindow::set_on_frame(const QJSValue& callback) {
  on_frame_ = callback;
  if (on_frame_.isCallable() && is_open()) {
    last_frame_ms_ = 0;
    frame_timer_->start();
  } else {
    frame_timer_->stop();
  }
}

bool ScriptCanvasWindow::is_open() const { return dialog_ != nullptr && dialog_->isVisible(); }

bool ScriptCanvasWindow::keeps_run_alive() const { return close_pending_ || is_open(); }

void ScriptCanvasWindow::close() {
  if (dialog_ != nullptr && dialog_->isVisible()) {
    dialog_->close();
  }
}

void ScriptCanvasWindow::present() {
  if (dialog_ != nullptr) {
    if (auto* widget = dialog_->findChild<QWidget*>(QStringLiteral("scriptCanvasSurface"))) {
      widget->update();
    }
  }
}

bool ScriptCanvasWindow::isKeyDown(const QString& key) const {
  return keys_down_.contains(key.toLower());
}

void ScriptCanvasWindow::release_script_state() {
  if (dialog_ != nullptr && dialog_->isVisible()) {
    save_remembered_position();
  }
  closing_ = true;
  close_pending_ = false;
  frame_timer_->stop();
  notify_timer_->stop();
  close_timer_->stop();
  input_timer_->stop();
  pending_input_.clear();
  on_frame_ = QJSValue();
  on_key_down_ = QJSValue();
  on_key_up_ = QJSValue();
  on_mouse_down_ = QJSValue();
  on_mouse_move_ = QJSValue();
  on_mouse_up_ = QJSValue();
  on_wheel_ = QJSValue();
  on_resize_ = QJSValue();
  on_move_ = QJSValue();
  on_close_ = QJSValue();
  if (dialog_ != nullptr && dialog_->isVisible()) {
    dialog_->close();
  }
}

QString ScriptCanvasWindow::key_name(int key) {
  return QKeySequence(key).toString(QKeySequence::PortableText);
}

void ScriptCanvasWindow::fire_frame() {
  if (closing_ || !is_open() || !on_frame_.isCallable()) {
    frame_timer_->stop();
    return;
  }
  if (!frame_clock_.isValid()) {
    frame_clock_.start();
  }
  const qint64 now = frame_clock_.elapsed();
  const double dt_ms = last_frame_ms_ == 0 ? 16.0 : static_cast<double>(now - last_frame_ms_);
  last_frame_ms_ = now;
  // The call is refused (returns false) while script code is already on the
  // stack - the engine is not reentrant - and the re-arm below simply tries
  // again next interval.
  if (host_.call_script_callback(on_frame_, QJSValueList{QJSValue(dt_ms)})) {
    present();
  }
  // Re-check liveness before re-arming: the callback may have closed the
  // window or stopped the run.
  if (!closing_ && is_open() && on_frame_.isCallable()) {
    frame_timer_->start();
  }
}

void ScriptCanvasWindow::handle_closed() {
  if (!closing_) {
    save_remembered_position();
  }
  frame_timer_->stop();
  notify_timer_->stop();
  wheel_pending_ = false;
  keys_down_.clear();
  input_timer_->stop();
  pending_input_.clear();  // nothing queued runs after the window closed (or after onClose)
  if (closing_) {
    return;  // the run's teardown: no script code runs any more
  }
  if (on_close_.isCallable()) {
    // Deferred, also for the title-bar X: close() called from script code closes the
    // window with that code still on the stack, and the engine is not reentrant.
    close_pending_ = true;
    close_timer_->start(0);
  }
  host_.canvas_window_closed(this);
}

void ScriptCanvasWindow::deliver_close() {
  if (closing_ || !close_pending_) {
    return;
  }
  if (!host_.script_callback_ready()) {
    close_timer_->start(kCloseRetryMs);  // script code is on the stack: try again
    return;
  }
  close_pending_ = false;
  const QJSValue callback = on_close_;
  if (callback.isCallable()) {
    host_.call_script_callback(callback, QJSValueList{});
  }
  if (!closing_) {
    host_.canvas_window_closed(this);  // the run may end now
  }
}

void ScriptCanvasWindow::call_input_callback(const PendingInput& input) {
  QJSValue callback;
  switch (input.kind) {
    case InputKind::KeyDown: callback = on_key_down_; break;
    case InputKind::KeyUp: callback = on_key_up_; break;
    case InputKind::MouseDown: callback = on_mouse_down_; break;
    case InputKind::MouseMove: callback = on_mouse_move_; break;
    case InputKind::MouseUp: callback = on_mouse_up_; break;
  }
  if (!callback.isCallable()) {
    return;  // nothing to deliver to
  }
  if (input.kind == InputKind::KeyDown || input.kind == InputKind::KeyUp) {
    host_.call_script_callback(callback, QJSValueList{QJSValue(input.key)});
  } else {
    host_.call_script_callback(callback, QJSValueList{QJSValue(input.position.x()), QJSValue(input.position.y()),
                                                      QJSValue(input.buttons)});
  }
}

void ScriptCanvasWindow::deliver_input(PendingInput input) {
  if (closing_ || !is_open()) {
    return;
  }
  if (pending_input_.empty() && host_.script_callback_ready()) {
    call_input_callback(input);
    return;
  }
  // Script code is on the stack: the call would be refused, so the input waits its turn.
  if (input.kind == InputKind::MouseMove && !pending_input_.empty() &&
      pending_input_.back().kind == InputKind::MouseMove) {
    pending_input_.back() = std::move(input);  // only the latest position of a move run matters
  } else if (pending_input_.size() < kMaxPendingInput) {
    pending_input_.push_back(std::move(input));
  }
  if (!input_timer_->isActive()) {
    input_timer_->start(kInputRetryMs);
  }
}

void ScriptCanvasWindow::deliver_pending_input() {
  while (!pending_input_.empty()) {
    if (closing_ || !is_open()) {
      pending_input_.clear();
      return;
    }
    if (!host_.script_callback_ready()) {
      input_timer_->start(kInputRetryMs);  // still busy: try again
      return;
    }
    const PendingInput input = std::move(pending_input_.front());
    pending_input_.pop_front();
    // The callback may close the window (which clears the queue) or end the run.
    call_input_callback(input);
  }
}

bool ScriptCanvasWindow::eventFilter(QObject* watched, QEvent* event) {
  if (closing_) {
    return QObject::eventFilter(watched, event);
  }
  switch (event->type()) {
    case QEvent::ShortcutOverride: {
      auto* key_event = static_cast<QKeyEvent*>(event);
      if (script_window_claims_key(*key_event)) {
        key_event->accept();  // no hotkey: the press comes to this window as a KeyPress
        return true;
      }
      break;
    }
    case QEvent::KeyPress: {
      auto* key_event = static_cast<QKeyEvent*>(event);
      const auto name = key_name(key_event->key());
      if (!key_event->isAutoRepeat() && !name.isEmpty()) {
        keys_down_.insert(name.toLower());  // isKeyDown sees it at once, even while the script is busy
        if (on_key_down_.isCallable()) {
          deliver_input({InputKind::KeyDown, name, {}, 0});
        }
      }
      return true;
    }
    case QEvent::KeyRelease: {
      auto* key_event = static_cast<QKeyEvent*>(event);
      const auto name = key_name(key_event->key());
      if (!key_event->isAutoRepeat() && !name.isEmpty()) {
        keys_down_.remove(name.toLower());
        if (on_key_up_.isCallable()) {
          deliver_input({InputKind::KeyUp, name, {}, 0});
        }
      }
      return true;
    }
    case QEvent::MouseButtonPress:
    case QEvent::MouseMove:
    case QEvent::MouseButtonRelease: {
      if (qobject_cast<QDialog*>(watched) != nullptr) {
        break;  // surface-relative coordinates only
      }
      auto* mouse_event = static_cast<QMouseEvent*>(event);
      InputKind kind = InputKind::MouseUp;
      QJSValue callback = on_mouse_up_;
      if (event->type() == QEvent::MouseButtonPress) {
        kind = InputKind::MouseDown;
        callback = on_mouse_down_;
      } else if (event->type() == QEvent::MouseMove) {
        kind = InputKind::MouseMove;
        callback = on_mouse_move_;
      }
      if (callback.isCallable()) {
        // Press and release name the button that changed; a move has none, so it
        // reports every held button as a mask (#790).
        const auto buttons = event->type() == QEvent::MouseMove
                                 ? static_cast<int>(mouse_event->buttons().toInt())
                                 : static_cast<int>(mouse_event->button());
        deliver_input({kind, QString(), mouse_event->position(), buttons});
      }
      break;
    }
    case QEvent::Wheel: {
      if (watched != surface_widget_) {
        break;
      }
      // Consumed even without an onWheel: nothing behind the window scrolls (#790).
      auto* wheel_event = static_cast<QWheelEvent*>(event);
      QPointF steps = QPointF(wheel_event->angleDelta()) / kWheelAngleUnitsPerStep;
      if (wheel_event->angleDelta().isNull()) {
        steps = QPointF(wheel_event->pixelDelta()) / kWheelPixelsPerStep;
      }
      wheel_event->accept();
      if (!steps.isNull()) {
        wheel_position_ = wheel_event->position();
        wheel_steps_ += steps;
        wheel_pending_ = true;
        schedule_notifications();
      }
      return true;
    }
    case QEvent::Resize: {
      if (watched == surface_widget_ && options_.resizable) {
        follow_surface_widget_size(static_cast<QResizeEvent*>(event)->size());
      }
      break;
    }
    case QEvent::Move: {
      if (watched == dialog_.data() && position_known_) {
        emit windowMoved();
        schedule_notifications();
      }
      break;
    }
    default:
      break;
  }
  return QObject::eventFilter(watched, event);
}

}  // namespace patchy::ui
