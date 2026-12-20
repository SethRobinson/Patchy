#pragma once

#include "core/palette.hpp"

#include <QString>
#include <QWidget>

#include <optional>
#include <vector>

class QColor;
class QComboBox;
class QLabel;
class QPainter;
class QRect;
class QScrollArea;
class QToolButton;

namespace patchy::ui {

// Interactive palette-file dialogs shared by the Palette panel commands
// (MainWindow) and the color picker's palette dropdown: one implementation of
// the file filters, the palettes/lastDirectory memory, and the error boxes.
struct LoadedPaletteFile {
  std::vector<RgbColor> colors;
  QString file_name;  // display name, e.g. "sweetie16.gpl"
  QString path;       // absolute path (the picker remembers it across sessions)
  std::vector<std::string> names{};
};
// nullopt = canceled or failed (failures show a warning box on parent). Also the file
// chooser of Convert to Indexed and of GIF and PNG Options' Palette row, each with its own
// chooser object name.
[[nodiscard]] std::optional<LoadedPaletteFile> prompt_load_palette_file(
    QWidget* parent, const QString& dialog_object_name = QStringLiteral("paletteLoadFileDialog"));
// Reads a palette file with no UI at all — the picker's remembered-file reload;
// nullopt on any error.
[[nodiscard]] std::optional<LoadedPaletteFile> read_palette_file_quietly(const QString& path);
// nullopt = canceled or failed (failures show a warning box on parent); value =
// the saved file's display name for status messages.
[[nodiscard]] std::optional<QString> prompt_save_palette_file(QWidget* parent,
                                                              const std::vector<RgbColor>& colors,
                                                              const std::vector<std::string>& names = {});
[[nodiscard]] std::optional<QString> prompt_palette_color_name(QWidget* parent, const QString& current);
[[nodiscard]] QString palette_color_description(RgbColor color, std::string_view name = {});

// Paints one cell of a custom-painted swatch grid (the Palette panel's and the color
// picker's): `fill`, with a `frame` edge inside the cell that is `frame_width` px wide at
// 100%. Both are snapped to device pixels together, so at every display scale the frame
// starts at the cell's edge and is as thick on one side as on the others. A pen stroked
// around the cell lands off it instead (GitHub issue 730).
void paint_swatch_cell(QPainter& painter, const QRect& cell, const QColor& fill, const QColor& frame,
                       int frame_width);

class PaletteSwatchGrid;

// Dockable palette panel: the document's palette-editing colors as a swatch grid
// plus preset/load/save/extract controls. The panel is a passive view; every
// mutation is emitted as a request and MainWindow owns the document edit, the
// undo snapshot, and the refresh round trip.
class PalettePanel final : public QWidget {
  Q_OBJECT

public:
  explicit PalettePanel(QWidget* parent = nullptr);

  // Replaces the displayed palette. mode_active = the document is in palette
  // (indexed) mode; when false the Convert button is offered instead of the
  // "editing constrained" hint.
  void set_palette(const std::vector<RgbColor>& colors, bool mode_active,
                   const std::vector<std::string>& names = {});
  // Ring-highlights the entry matching this color (foreground / eyedropper pick).
  void set_highlight_color(std::optional<RgbColor> color);
  [[nodiscard]] int selected_index() const noexcept;
  [[nodiscard]] int color_count() const noexcept;
  // The selected swatch color; nullopt when nothing is selected. Used by the
  // Edit > Copy/Paste handlers, which act on the palette while keyboard focus is
  // inside this panel.
  [[nodiscard]] std::optional<RgbColor> selected_color() const;

signals:
  void entry_clicked(int index);
  // An Alt-click (Option on macOS) on a swatch: it sets the background color (GitHub
  // issue 365). The grid shows the background cursor while Alt is held over it.
  void entry_background_requested(int index);
  void entry_edit_requested(int index);
  void entry_name_requested(int index);
  void entry_swap_requested(int from_index, int to_index);
  // Copy this entry's hex code to the clipboard (the readout's Copy button and
  // the context menu); MainWindow owns the clipboard write and status message.
  void copy_color_requested(int index);
  void add_from_foreground_requested();
  void remove_entry_requested(int index);
  void preset_requested(const QString& preset_id);
  void load_from_file_requested();
  void save_to_file_requested();
  void extract_from_image_requested();
  void convert_requested();

protected:
  void changeEvent(QEvent* event) override;

private:
  void show_grid_context_menu(const QPoint& grid_position);
  void update_selection_readout();

  PaletteSwatchGrid* grid_{nullptr};
  QScrollArea* grid_scroll_{nullptr};
  QComboBox* preset_combo_{nullptr};
  QLabel* count_label_{nullptr};
  QLabel* empty_hint_{nullptr};
  QToolButton* convert_button_{nullptr};
  QToolButton* remove_button_{nullptr};
  QToolButton* copy_button_{nullptr};
  std::vector<RgbColor> colors_;
  std::vector<std::string> names_;
  bool has_duplicate_colors_{false};
  bool mode_active_{false};
};

}  // namespace patchy::ui
