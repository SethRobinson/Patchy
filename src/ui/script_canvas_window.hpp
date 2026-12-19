#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QJSValue>
#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QSet>
#include <QSize>
#include <QString>

#include <deque>
#include <optional>

class QDialog;
class QTimer;
class QWidget;

namespace patchy::ui {

class ScriptEngineHost;
class ScriptCanvasWindow;

// The 2D drawing surface of a script canvas window: a QPainter-over-QImage
// wrapper with a deliberately small, color-string based API. C++-owned (child
// of its window object).
class ScriptCanvasGraphics : public QObject {
  Q_OBJECT

public:
  explicit ScriptCanvasGraphics(ScriptCanvasWindow& window);

  Q_INVOKABLE void clear(const QString& color);
  Q_INVOKABLE void fillRect(double x, double y, double width, double height, const QString& color);
  Q_INVOKABLE void strokeRect(double x, double y, double width, double height, const QString& color,
                              double lineWidth = 1.0);
  Q_INVOKABLE void line(double x1, double y1, double x2, double y2, const QString& color,
                        double lineWidth = 1.0);
  Q_INVOKABLE void circle(double centerX, double centerY, double radius, const QString& color,
                          bool filled = true, double lineWidth = 1.0);
  Q_INVOKABLE void text(double x, double y, const QString& value, const QString& color,
                        double sizePt = 14.0);
  // Draws layer pixels (a ScriptLayerObject) or a getPixels()-style
  // {width, height, data} object at the given surface position.
  Q_INVOKABLE void drawImage(const QJSValue& source, double x, double y);

private:
  ScriptCanvasWindow& window_;
};

// createCanvas options after validation (script_api.cpp parses the JS object).
struct ScriptCanvasOptions {
  int width{640};
  int height{480};
  QString title;
  // The surface follows the window size (onResize); otherwise the window is fixed size.
  bool resizable{false};
  // Requested frame position in screen coordinates; a missing one keeps the default placement.
  std::optional<int> x;
  std::optional<int> y;
  // Restore and save the position under script_window_position_key(script_id, title).
  bool remember_position{false};
  // The running script's identity for rememberPosition: its path relative to the
  // bundled or user scripts folder, else its absolute path, else the run name.
  QString script_id;
};

// Persisted identifier (settings key, never change its form): where rememberPosition keeps a
// script window's frame position. "scriptWindowPositions/" + percent-encoded script id + "|" +
// percent-encoded title; the encoding leaves no "/" inside the key, so it opens no group.
[[nodiscard]] QString script_window_position_key(const QString& script_id, const QString& title);

// Smallest surface a resizable script window can be dragged to.
inline constexpr int kScriptCanvasMinimumSize = 64;
inline constexpr int kScriptCanvasMaximumSize = 4096;

// An interactive window a script can open (games, demos): a QImage surface in a
// non-modal dialog, an ~60fps onFrame callback, and keyboard/mouse callbacks
// plus an isKeyDown poll for held keys. The QObject exposed to JS deliberately
// is NOT the dialog itself, so scripts only see this surface. The host owns the
// object (scripts may drop their reference mid-game); an open window keeps the
// script run alive, and the run's teardown closes it.
class ScriptCanvasWindow : public QObject {
  Q_OBJECT
  Q_PROPERTY(int width READ surface_width NOTIFY surfaceSizeChanged)
  Q_PROPERTY(int height READ surface_height NOTIFY surfaceSizeChanged)
  Q_PROPERTY(int x READ window_x NOTIFY windowMoved)
  Q_PROPERTY(int y READ window_y NOTIFY windowMoved)
  Q_PROPERTY(QString screen READ screen_name NOTIFY windowMoved)
  Q_PROPERTY(bool resizable READ resizable CONSTANT)
  Q_PROPERTY(QJSValue graphics READ graphics CONSTANT)
  Q_PROPERTY(QJSValue onFrame READ on_frame WRITE set_on_frame)
  Q_PROPERTY(QJSValue onKeyDown READ on_key_down WRITE set_on_key_down)
  Q_PROPERTY(QJSValue onKeyUp READ on_key_up WRITE set_on_key_up)
  Q_PROPERTY(QJSValue onMouseDown READ on_mouse_down WRITE set_on_mouse_down)
  Q_PROPERTY(QJSValue onMouseMove READ on_mouse_move WRITE set_on_mouse_move)
  Q_PROPERTY(QJSValue onMouseUp READ on_mouse_up WRITE set_on_mouse_up)
  Q_PROPERTY(QJSValue onWheel READ on_wheel WRITE set_on_wheel)
  Q_PROPERTY(QJSValue onResize READ on_resize WRITE set_on_resize)
  Q_PROPERTY(QJSValue onMove READ on_move WRITE set_on_move)
  Q_PROPERTY(QJSValue onClose READ on_close WRITE set_on_close)

public:
  ScriptCanvasWindow(ScriptEngineHost& host, const ScriptCanvasOptions& options);
  ~ScriptCanvasWindow() override;

  [[nodiscard]] int surface_width() const noexcept;
  [[nodiscard]] int surface_height() const noexcept;
  [[nodiscard]] int window_x() const;
  [[nodiscard]] int window_y() const;
  [[nodiscard]] QString screen_name() const;
  [[nodiscard]] bool resizable() const noexcept { return options_.resizable; }
  [[nodiscard]] QJSValue graphics() const;
  [[nodiscard]] QJSValue on_frame() const { return on_frame_; }
  void set_on_frame(const QJSValue& callback);
  [[nodiscard]] QJSValue on_key_down() const { return on_key_down_; }
  void set_on_key_down(const QJSValue& callback) { on_key_down_ = callback; }
  [[nodiscard]] QJSValue on_key_up() const { return on_key_up_; }
  void set_on_key_up(const QJSValue& callback) { on_key_up_ = callback; }
  [[nodiscard]] QJSValue on_mouse_down() const { return on_mouse_down_; }
  void set_on_mouse_down(const QJSValue& callback) { on_mouse_down_ = callback; }
  [[nodiscard]] QJSValue on_mouse_move() const { return on_mouse_move_; }
  void set_on_mouse_move(const QJSValue& callback) { on_mouse_move_ = callback; }
  [[nodiscard]] QJSValue on_mouse_up() const { return on_mouse_up_; }
  void set_on_mouse_up(const QJSValue& callback) { on_mouse_up_ = callback; }
  [[nodiscard]] QJSValue on_wheel() const { return on_wheel_; }
  void set_on_wheel(const QJSValue& callback) { on_wheel_ = callback; }
  [[nodiscard]] QJSValue on_resize() const { return on_resize_; }
  void set_on_resize(const QJSValue& callback) { on_resize_ = callback; }
  [[nodiscard]] QJSValue on_move() const { return on_move_; }
  void set_on_move(const QJSValue& callback) { on_move_ = callback; }
  [[nodiscard]] QJSValue on_close() const { return on_close_; }
  void set_on_close(const QJSValue& callback) { on_close_ = callback; }

  Q_INVOKABLE void close();
  // Moves the window frame's top-left corner to a screen position, kept on a connected screen.
  Q_INVOKABLE void moveTo(double x, double y);
  Q_INVOKABLE void present();
  // Key names follow QKeySequence::toString: "Left", "Space", "A", ...
  Q_INVOKABLE bool isKeyDown(const QString& key) const;

  [[nodiscard]] QImage& surface() noexcept { return surface_; }
  [[nodiscard]] ScriptEngineHost& host() noexcept { return host_; }
  [[nodiscard]] bool is_open() const;
  // Open, or closed with its onClose still to run: the run stays alive for either.
  [[nodiscard]] bool keeps_run_alive() const;
  // Run teardown: drop stored JS callbacks (they must not outlive the engine)
  // and close the dialog without re-entering the host.
  void release_script_state();

  bool eventFilter(QObject* watched, QEvent* event) override;

signals:
  void surfaceSizeChanged();
  void windowMoved();

private:
  void fire_frame();
  void handle_closed();
  void place_initial_position();
  void follow_surface_widget_size(QSize size);
  void schedule_notifications();
  void deliver_notifications();
  void deliver_close();
  enum class InputKind { KeyDown, KeyUp, MouseDown, MouseMove, MouseUp };
  struct PendingInput {
    InputKind kind{InputKind::KeyDown};
    QString key;
    QPointF position;
    int buttons{0};
  };
  void deliver_input(PendingInput input);
  void deliver_pending_input();
  void call_input_callback(const PendingInput& input);
  void save_remembered_position() const;
  [[nodiscard]] QPoint on_screen_position(QPoint position) const;
  [[nodiscard]] static QString key_name(int key);

  ScriptEngineHost& host_;
  ScriptCanvasOptions options_;
  QPointer<QDialog> dialog_;
  QWidget* surface_widget_{nullptr};
  QImage surface_;
  ScriptCanvasGraphics* graphics_{nullptr};
  QTimer* frame_timer_{nullptr};
  QElapsedTimer frame_clock_;
  qint64 last_frame_ms_{0};
  QSet<QString> keys_down_;
  QJSValue on_frame_;
  QJSValue on_key_down_;
  QJSValue on_key_up_;
  QJSValue on_mouse_down_;
  QJSValue on_mouse_move_;
  QJSValue on_mouse_up_;
  QJSValue on_wheel_;
  QJSValue on_resize_;
  QJSValue on_move_;
  QJSValue on_close_;
  // Wheel, resize and move reach the script coalesced: the events only record what
  // happened, and one pass of notify_timer_ delivers it (a trackpad or a window drag
  // sends a stream of events). A delivery the engine refuses (script code already on
  // the stack) stays pending for the next pass.
  QTimer* notify_timer_{nullptr};
  QPointF wheel_position_;
  QPointF wheel_steps_;
  bool wheel_pending_{false};
  QSize reported_size_;
  QPoint reported_position_;
  bool position_known_{false};
  bool closing_{false};
  // onClose runs from close_timer_ once no script code is on the stack (the window can
  // close from inside a callback, through close()); until then the run stays alive.
  QTimer* close_timer_{nullptr};
  bool close_pending_{false};
  // Keys and clicks that arrive while script code is on the stack (a busy callback pumping
  // events, a pause, a processing wait) wait here in arrival order and reach the script once
  // it is free; a queued move gives way to a newer one. Dropped when the window closes or
  // the run ends.
  std::deque<PendingInput> pending_input_;
  QTimer* input_timer_{nullptr};
};

}  // namespace patchy::ui
