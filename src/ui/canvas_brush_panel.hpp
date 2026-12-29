#pragma once

#include <QList>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QWidget>

#include <functional>
#include <optional>

class QAction;
class QMenu;

namespace patchy::ui {

// The brush settings a right-click on the canvas opens with a footprint painting tool (GitHub
// issue 734, desk card local-100): the host's rows (MainWindow::add_brush_context_rows), then the
// commands the canvas menu has for that spot, drawn as menu items. The first press beside it
// paints, and it can stay open for more strokes (closes_on_draw), so it is no popup: a popup
// grabs the pointer and closes on any press outside.
//
// It is a plain child of the canvas's window, above everything in it, and not a tool window: a
// child never takes the activation from the window, never floats over other programs, and the
// application places and moves it itself on every platform (a Wayland client cannot place a
// top-level window or move a popup). The canvas keeps the keyboard until a field is clicked.
// The canvas owns when it closes (CanvasWidget::close_brush_panel); it deletes itself then.
class CanvasBrushPanel final : public QWidget {
  Q_OBJECT

public:
  // A child of `canvas`'s window, hidden until open_at.
  explicit CanvasBrushPanel(QWidget& canvas);

  // The settings rows. Their background moves the panel, as do the panel's own frame and
  // separators; presses the rows' controls take never get here.
  void set_rows(QWidget& rows);
  [[nodiscard]] bool has_rows() const noexcept { return rows_ != nullptr; }
  // Lists the actions of `menu`, a child of this panel, as rows below the settings. The menu is
  // never shown: it holds the actions made for this panel and lends the rows its look.
  // `available` says whether an enabled action would do anything now (refresh_commands asks
  // again); the shared action itself is left alone, so its hotkey keeps working while the panel
  // stays open.
  void set_commands(QMenu& menu, std::function<bool(const QAction&)> available);
  // The commands gray and come back with what they act on (the selection).
  void refresh_commands();
  // The row that runs `action`, or nullptr.
  [[nodiscard]] QWidget* command_row(const QAction* action) const;
  // The commands in order, separators included (the canvas menu's sections).
  [[nodiscard]] QList<QAction*> commands() const;

  // Shows the panel with a corner at the screen point, inside the window.
  void open_at(QPoint global_position);
  // "Auto close when you draw", the host's setting: whether the canvas closes the panel when a
  // stroke starts beside it. The press paints either way.
  void set_closes_on_draw(bool closes) noexcept { closes_on_draw_ = closes; }
  [[nodiscard]] bool closes_on_draw() const noexcept { return closes_on_draw_; }
  // Something the rows show changed on the canvas or the options bar: brush_changed follows
  // once the current event is done, so a tip pick or a preset is read as a whole.
  void schedule_brush_refresh();

signals:
  void brush_changed();
  // A right-click on the panel or anything in it, once its button is up. Nothing else sees the
  // click. `pen_button` when a pen's side button made it. The canvas decides whether it closes.
  void right_clicked(bool pen_button);
  // Closed by its own doing (Escape in a field, a command) or by the canvas.
  void closed();

protected:
  bool event(QEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;
  bool focusNextPrevChild(bool next) override;
  void changeEvent(QEvent* event) override;
  void closeEvent(QCloseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void paintEvent(QPaintEvent* event) override;

private:
  // Where the panel may stand, in its window's coordinates.
  [[nodiscard]] QRect allowed_area() const;
  [[nodiscard]] QPoint clamped(QPoint position) const;
  void refresh_command(QWidget& row);
  // Takes every right-button event of the panel and its controls, whatever they are.
  bool take_right_click(QEvent& event);
  // Gives the keyboard back to the canvas when a control in the panel has it.
  void return_keyboard();

  QPointer<QWidget> canvas_;
  QWidget* rows_{nullptr};
  QMenu* menu_{nullptr};
  std::function<bool(const QAction&)> command_available_;
  QPointer<QWidget> handle_;  // what the drag was pressed on: a child, or the panel itself
  std::optional<QPoint> press_global_;
  QPoint press_position_;
  bool moving_{false};
  bool right_pressed_{false};       // a right-click is under way, pressed here on its own
  bool right_press_by_pen_{false};
  Qt::MouseButtons pen_buttons_;    // what the pen last reported, wherever it was
  bool refresh_scheduled_{false};
  bool closes_on_draw_{true};
};

}  // namespace patchy::ui
