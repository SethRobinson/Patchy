#include "ui/palette_panel.hpp"

#include "core/palette_presets.hpp"
#include "formats/palette_io.hpp"
#include "ui/app_settings.hpp"
#include "ui/background_pick_cursor.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/image_document_io.hpp"
#include "ui/qt_paths.hpp"
#include "ui/theme_palette.hpp"
#include "ui/localization.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/ui_text_size.hpp"

#include <QEvent>
#include <QDialog>
#include <QSignalBlocker>

#include <QApplication>
#include <QComboBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QHelpEvent>
#include <QInputDialog>
#include <QToolTip>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QScrollArea>
#include <QToolButton>
#include <QTransform>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace patchy::ui {

QString palette_color_description(RgbColor color, std::string_view name) {
  const auto codes = QObject::tr("%1\nRGB: %2, %3, %4")
      .arg(QColor(color.red, color.green, color.blue).name().toUpper())
      .arg(color.red).arg(color.green).arg(color.blue);
  return name.empty() ? codes : QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())) + QLatin1Char('\n') + codes;
}

std::optional<QString> prompt_palette_color_name(QWidget* parent, const QString& current) {
  QInputDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("paletteColorNameDialog"));
  dialog.setWindowTitle(current.isEmpty() ? QObject::tr("Set Name") : QObject::tr("Rename"));
  dialog.setLabelText(QObject::tr("Color name (leave empty to clear):"));
  dialog.setTextValue(current);
  while (exec_dialog(dialog) == QDialog::Accepted) {
    const auto name = dialog.textValue().trimmed();
    if (name.toUtf8().size() <= static_cast<qsizetype>(kMaxPaletteColorNameBytes) &&
        !name.contains(QLatin1Char('\n')) && !name.contains(QLatin1Char('\r')) && !name.contains(QChar(0))) {
      return name;
    }
    QMessageBox::warning(parent, QObject::tr("Color name"),
                        QObject::tr("Use a single line of at most 4096 UTF-8 bytes."));
  }
  return std::nullopt;
}

namespace {

inline constexpr int kSwatchSize = 18;
inline constexpr int kSwatchGap = 2;
inline constexpr int kSwatchesPerRow = 12;

}  // namespace

void paint_swatch_cell(QPainter& painter, const QRect& cell, const QColor& fill, const QColor& frame,
                       int frame_width) {
  const QTransform to_device = painter.deviceTransform();
  if (to_device.type() > QTransform::TxScale || !to_device.isInvertible()) {
    // Rotated or sheared, which no screen does: there is no pixel grid to snap to.
    painter.fillRect(cell, frame);
    painter.fillRect(cell.adjusted(frame_width, frame_width, -frame_width, -frame_width), fill);
    return;
  }
  const QRectF mapped = to_device.mapRect(QRectF(cell));
  const int left = qRound(mapped.left());
  const int top = qRound(mapped.top());
  const QRect outer(left, top, qRound(mapped.right()) - left, qRound(mapped.bottom()) - top);
  if (outer.isEmpty()) {
    return;
  }
  // A half pixel rounds down (a 1 px border stays 1 px at 150%), so the frame never
  // grows faster than the swatch it surrounds.
  const int scaled = static_cast<int>(std::ceil(frame_width * std::abs(to_device.m11()) - 0.5));
  const int thickness = std::clamp(scaled, 1, std::max(1, std::min(outer.width(), outer.height()) / 2));
  painter.save();
  // Device pixels from here: the frame's edges fall on whole pixels by construction.
  painter.setWorldTransform(to_device.inverted(), /*combine=*/true);
  painter.fillRect(outer, frame);
  if (const QRect inner = outer.adjusted(thickness, thickness, -thickness, -thickness); !inner.isEmpty()) {
    painter.fillRect(inner, fill);
  }
  painter.restore();
}

// The swatch grid custom-paints up to 256 cells; item widgets would be needless
// churn at this scale and each cell is two fills (paint_swatch_cell).
class PaletteSwatchGrid final : public QWidget {
public:
  explicit PaletteSwatchGrid(PalettePanel* panel) : QWidget(panel), panel_(panel) {
    setObjectName(QStringLiteral("paletteSwatchGrid"));
    coalesce_widget_drag_moves(*this);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    // Clicking a swatch takes keyboard focus so Edit > Copy/Paste route to the
    // palette while the panel is focused.
    setFocusPolicy(Qt::ClickFocus);
    new BackgroundPickCursor(this);
  }

  void set_selection_changed_callback(std::function<void()> callback) {
    selection_changed_ = std::move(callback);
  }

  [[nodiscard]] const std::vector<RgbColor>& colors() const noexcept { return colors_; }

  void set_colors(std::vector<RgbColor> colors, std::vector<std::string> names) {
    colors_ = std::move(colors);
    names_ = std::move(names);
    const auto previous_selected = selected_;
    if (selected_ >= static_cast<int>(colors_.size())) {
      selected_ = colors_.empty() ? -1 : static_cast<int>(colors_.size()) - 1;
    }
    if (selected_ < 0 && !colors_.empty()) {
      selected_ = 0;
    }
    updateGeometry();
    update();
    if (selected_ != previous_selected && selection_changed_) {
      selection_changed_();
    }
  }

  void set_highlight(std::optional<RgbColor> color) {
    highlight_ = color;
    update();
  }

  [[nodiscard]] int selected_index() const noexcept { return selected_; }
  [[nodiscard]] int color_count() const noexcept { return static_cast<int>(colors_.size()); }

  [[nodiscard]] int index_at(QPoint position) const noexcept {
    const auto cell = kSwatchSize + kSwatchGap;
    const auto column = position.x() / cell;
    const auto row = position.y() / cell;
    if (column < 0 || column >= kSwatchesPerRow || row < 0) {
      return -1;
    }
    const auto index = row * kSwatchesPerRow + column;
    if (index >= static_cast<int>(colors_.size())) {
      return -1;
    }
    const auto local = QPoint(position.x() - column * cell, position.y() - row * cell);
    if (local.x() >= kSwatchSize || local.y() >= kSwatchSize) {
      return -1;
    }
    return index;
  }

  [[nodiscard]] QSize sizeHint() const override {
    const auto rows = colors_.empty() ? 0 : (static_cast<int>(colors_.size()) + kSwatchesPerRow - 1) / kSwatchesPerRow;
    const auto cell = kSwatchSize + kSwatchGap;
    return {kSwatchesPerRow * cell - kSwatchGap, rows == 0 ? 0 : rows * cell - kSwatchGap};
  }

  [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

protected:
  bool event(QEvent* event) override {
    if (event->type() == QEvent::ToolTip) {
      const auto* help = static_cast<QHelpEvent*>(event);
      const auto index = index_at(help->pos());
      if (index >= 0) {
        const auto i = static_cast<std::size_t>(index);
        const auto text = palette_color_description(colors_[i], i < names_.size() ? names_[i] : std::string());
        QToolTip::showText(help->globalPos(), QStringLiteral("<qt>%1</qt>").arg(text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"))), this);
      } else { QToolTip::hideText(); }
      return true;
    }
    return QWidget::event(event);
  }
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    const auto cell = kSwatchSize + kSwatchGap;
    for (int index = 0; index < static_cast<int>(colors_.size()); ++index) {
      const auto column = index % kSwatchesPerRow;
      const auto row = index / kSwatchesPerRow;
      const QRect rect(column * cell, row * cell, kSwatchSize, kSwatchSize);
      const auto& color = colors_[static_cast<std::size_t>(index)];
      const QColor fill(color.red, color.green, color.blue);
      const auto highlighted = highlight_.has_value() && highlight_->red == color.red &&
                               highlight_->green == color.green && highlight_->blue == color.blue;
      if (index == selected_) {
        paint_swatch_cell(painter, rect, fill, theme().accent_pressed_bg, 2);
      } else if (highlighted) {
        paint_swatch_cell(painter, rect, fill, QColor(245, 248, 252), 2);
      } else {
        paint_swatch_cell(painter, rect, fill, QColor(20, 22, 26), 1);
      }
      if (dragging_ && index == drag_target_ && index != selected_) {
        painter.setPen(QPen(QColor(245, 248, 252), 2, Qt::DashLine));
        painter.drawRect(rect.adjusted(1, 1, -2, -2));
      }
    }
  }

  void mousePressEvent(QMouseEvent* event) override {
    const auto index = index_at(event->pos());
    if (index < 0) {
      return;
    }
    const auto changed = selected_ != index;
    selected_ = index;
    if (event->button() == Qt::LeftButton) {
      press_position_ = event->pos();
      dragging_ = false;
      drag_target_ = -1;
    }
    update();
    if (changed && selection_changed_) {
      selection_changed_();
    }
    if (event->button() == Qt::LeftButton) {
      // Alt read from the press itself, as the Pick tool's Alt-click.
      if ((event->modifiers() & Qt::AltModifier) != 0) {
        emit panel_->entry_background_requested(index);
      } else {
        emit panel_->entry_clicked(index);
      }
    }
  }

  void mouseMoveEvent(QMouseEvent* event) override {
    if (!(event->buttons() & Qt::LeftButton) || selected_ < 0) {
      return;
    }
    if (!dragging_ &&
        (event->pos() - press_position_).manhattanLength() >= QApplication::startDragDistance()) {
      dragging_ = true;
    }
    if (dragging_) {
      const auto target = index_at(event->pos());
      if (target != drag_target_) {
        drag_target_ = target;
        update();
      }
    }
  }

  void mouseReleaseEvent(QMouseEvent* event) override {
    if (event->button() != Qt::LeftButton || !dragging_) {
      return;
    }
    const auto from = selected_;
    const auto to = index_at(event->pos());
    dragging_ = false;
    drag_target_ = -1;
    if (to >= 0 && to != from) {
      // The dragged color lands on the target cell; keep it selected there.
      selected_ = to;
      update();
      if (selection_changed_) {
        selection_changed_();
      }
      emit panel_->entry_swap_requested(from, to);
      return;
    }
    update();
  }

  void mouseDoubleClickEvent(QMouseEvent* event) override {
    const auto index = index_at(event->pos());
    if (index >= 0 && event->button() == Qt::LeftButton) {
      const auto changed = selected_ != index;
      selected_ = index;
      update();
      if (changed && selection_changed_) {
        selection_changed_();
      }
      emit panel_->entry_edit_requested(index);
    }
  }

private:
  PalettePanel* panel_{nullptr};
  std::vector<RgbColor> colors_;
  std::vector<std::string> names_;
  std::optional<RgbColor> highlight_;
  std::function<void()> selection_changed_;
  QPoint press_position_;
  int selected_{-1};
  int drag_target_{-1};
  bool dragging_{false};
};

PalettePanel::PalettePanel(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("palettePanel"));
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(6, 6, 6, 6);
  layout->setSpacing(6);

  auto* top_row = new QHBoxLayout();
  top_row->setSpacing(4);
  preset_combo_ = new QComboBox(this);
  preset_combo_->setObjectName(QStringLiteral("palettePresetCombo"));
  bind_translated_tooltip(preset_combo_, QT_TR_NOOP("Load a built-in palette"), "patchy::ui::PalettePanel");
  apply_bound_translation(preset_combo_);
  preset_combo_->addItem(tr("Presets..."), QString());
  for (const auto& preset : builtin_palette_presets()) {
    preset_combo_->addItem(translate_data_text(preset.english_name), QString::fromLatin1(preset.id));
  }
  connect(preset_combo_, &QComboBox::activated, this, [this](int index) {
    const auto id = preset_combo_->itemData(index).toString();
    preset_combo_->setCurrentIndex(0);
    if (!id.isEmpty()) {
      emit preset_requested(id);
    }
  });
  top_row->addWidget(preset_combo_, 1);

  const auto add_tool_button = [this](const char* object_name, const char* source, const char* tooltip) {
    auto* button = new QToolButton(this);
    button->setObjectName(QString::fromLatin1(object_name));
    if (source[0] == '+' || source[0] == '-') {
      button->setText(QString::fromUtf8(source));
    } else {
      bind_translated_text(button, source, "patchy::ui::PalettePanel");
    }
    bind_translated_tooltip(button, tooltip, "patchy::ui::PalettePanel");
    apply_bound_translation(button);
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    return button;
  };
  auto* load_button = add_tool_button("paletteLoadButton", QT_TR_NOOP("Load"), QT_TR_NOOP("Load a palette file (.pal, .gpl, .hex, .act, .aco, .ase, indexed .bmp)"));
  connect(load_button, &QToolButton::clicked, this, [this] { emit load_from_file_requested(); });
  top_row->addWidget(load_button);
  auto* save_button = add_tool_button("paletteSaveButton", QT_TR_NOOP("Save"), QT_TR_NOOP("Save the palette to a file"));
  connect(save_button, &QToolButton::clicked, this, [this] { emit save_to_file_requested(); });
  top_row->addWidget(save_button);
  layout->addLayout(top_row);

  auto* action_row = new QHBoxLayout();
  action_row->setSpacing(4);
  auto* extract_button = add_tool_button("paletteExtractButton", QT_TR_NOOP("Extract"),
                                         QT_TR_NOOP("Build the palette from the image's colors"));
  connect(extract_button, &QToolButton::clicked, this, [this] { emit extract_from_image_requested(); });
  action_row->addWidget(extract_button);
  auto* add_button = add_tool_button("paletteAddButton", "+", QT_TR_NOOP("Add the foreground color"));
  connect(add_button, &QToolButton::clicked, this, [this] { emit add_from_foreground_requested(); });
  action_row->addWidget(add_button);
  remove_button_ = add_tool_button("paletteRemoveButton", "-", QT_TR_NOOP("Remove the selected color"));
  connect(remove_button_, &QToolButton::clicked, this, [this] {
    if (grid_->selected_index() >= 0) {
      emit remove_entry_requested(grid_->selected_index());
    }
  });
  action_row->addWidget(remove_button_);
  action_row->addStretch(1);
  count_label_ = new QLabel(this);
  count_label_->setObjectName(QStringLiteral("paletteCountLabel"));
  count_label_->setTextFormat(Qt::PlainText);
  count_label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  count_label_->setWordWrap(true);
  copy_button_ = add_tool_button("paletteCopyHexButton", QT_TR_NOOP("Copy"),
                                 QT_TR_NOOP("Copy the selected color's hex code to the clipboard"));
  connect(copy_button_, &QToolButton::clicked, this, [this] {
    if (grid_->selected_index() >= 0) {
      emit copy_color_requested(grid_->selected_index());
    }
  });
  action_row->addWidget(copy_button_);
  layout->addLayout(action_row);
  // A separate full-width row keeps names readable in narrow docks. An ignored
  // size hint beside the action row's stretch can collapse the label to zero.
  layout->addWidget(count_label_);

  grid_ = new PaletteSwatchGrid(this);
  grid_->setContextMenuPolicy(Qt::CustomContextMenu);
  grid_->set_selection_changed_callback([this] { update_selection_readout(); });
  connect(grid_, &QWidget::customContextMenuRequested, this,
          [this](const QPoint& position) { show_grid_context_menu(position); });
  // The grid reports its full height as a hard minimum, so a large palette
  // inside a plain layout would force the dock (and with it the window) to
  // grow. The scroll well keeps the dock's minimum at a few swatch rows and
  // scrolls the rest, like the color picker's palette grid.
  grid_scroll_ = new QScrollArea(this);
  grid_scroll_->setObjectName(QStringLiteral("paletteScrollArea"));
  grid_scroll_->setWidgetResizable(true);
  grid_scroll_->setFrameShape(QFrame::NoFrame);
  grid_scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  grid_scroll_->setWidget(grid_);
  grid_scroll_->setMinimumHeight(2 * (kSwatchSize + kSwatchGap) - kSwatchGap);
  layout->addWidget(grid_scroll_, 1);

  empty_hint_ = new QLabel(tr("No palette. Pick a preset, load a palette file, or extract one from the image."), this);
  bind_translated_text(empty_hint_, QT_TR_NOOP("No palette. Pick a preset, load a palette file, or extract one from the image."), "patchy::ui::PalettePanel");
  empty_hint_->setObjectName(QStringLiteral("paletteEmptyHint"));
  empty_hint_->setWordWrap(true);
  keep_wrapped_label_height(*empty_hint_);
  // Stretch 1 like the scroll well: exactly one of the two is visible, and
  // whichever it is absorbs the dock's slack.
  layout->addWidget(empty_hint_, 1, Qt::AlignTop);

  convert_button_ = add_tool_button("paletteConvertButton", QT_TR_NOOP("Convert to Indexed (Palette)..."),
                                    QT_TR_NOOP("Constrain painting to this palette"));
  convert_button_->setAutoRaise(false);
  connect(convert_button_, &QToolButton::clicked, this, [this] { emit convert_requested(); });
  layout->addWidget(convert_button_);

  set_palette({}, false);
}

void PalettePanel::changeEvent(QEvent* event) {
  QWidget::changeEvent(event);
  if (event->type() != QEvent::LanguageChange) return;
  for (auto* child : findChildren<QObject*>()) apply_bound_translation(child);
  const QSignalBlocker blocker(preset_combo_);
  preset_combo_->setItemText(0, tr("Presets..."));
  int index = 1;
  for (const auto& preset : builtin_palette_presets()) {
    preset_combo_->setItemText(index++, translate_data_text(preset.english_name));
  }
  update_selection_readout();
}

void PalettePanel::set_palette(const std::vector<RgbColor>& colors, bool mode_active,
                               const std::vector<std::string>& names) {
  mode_active_ = mode_active;
  colors_ = colors;
  names_ = names;
  std::unordered_set<std::uint32_t> unique;
  unique.reserve(colors_.size());
  has_duplicate_colors_ = false;
  for (const auto& color : colors_) {
    has_duplicate_colors_ = has_duplicate_colors_ || !unique.insert(palette_color_key(color)).second;
  }
  grid_->set_colors(colors, names);
  grid_scroll_->setVisible(!colors.empty());
  empty_hint_->setVisible(colors.empty());
  remove_button_->setEnabled(colors.size() > 1);
  // The Convert button belongs to documents that have a palette attached but are
  // still editing unconstrained RGB.
  convert_button_->setVisible(!mode_active && !colors.empty());
  update_selection_readout();
}

void PalettePanel::set_highlight_color(std::optional<RgbColor> color) {
  grid_->set_highlight(color);
}

int PalettePanel::selected_index() const noexcept {
  return grid_->selected_index();
}

int PalettePanel::color_count() const noexcept {
  return grid_->color_count();
}

std::optional<RgbColor> PalettePanel::selected_color() const {
  const auto index = grid_->selected_index();
  if (index < 0 || index >= static_cast<int>(colors_.size())) {
    return std::nullopt;
  }
  return colors_[static_cast<std::size_t>(index)];
}

void PalettePanel::update_selection_readout() {
  count_label_->setVisible(!colors_.empty());
  if (colors_.empty()) {
    count_label_->setText(QString());
    count_label_->setToolTip(QString());
    copy_button_->setVisible(false);
    return;
  }
  const auto index = grid_->selected_index();
  copy_button_->setVisible(true);
  copy_button_->setEnabled(index >= 0 && index < static_cast<int>(colors_.size()));
  auto text = index >= 0 && index < static_cast<int>(colors_.size())
                  ? tr("Index %1: %2")
                        .arg(index)
                        .arg(QColor(colors_[static_cast<std::size_t>(index)].red,
                                    colors_[static_cast<std::size_t>(index)].green,
                                    colors_[static_cast<std::size_t>(index)].blue)
                                 .name())
                  : tr("%n colors", nullptr, static_cast<int>(colors_.size()));
  if (has_duplicate_colors_) {
    text += tr(" (duplicates)");
  }
  if (index >= 0 && static_cast<std::size_t>(index) < names_.size() && !names_[static_cast<std::size_t>(index)].empty()) {
    text = QString::fromUtf8(names_[static_cast<std::size_t>(index)]) + QLatin1Char('\n') + text;
  }
  count_label_->setText(text);
  count_label_->setToolTip(
      has_duplicate_colors_
          ? tr("Two or more entries share the same color. Identical colors cannot be told apart in the "
               "artwork: exports and palette remaps always use the first matching index. Nudge one channel "
               "by 1 (for example #000000 and #010101) to control indexes separately.")
          : QString());
}

void PalettePanel::show_grid_context_menu(const QPoint& grid_position) {
  const auto index = grid_->index_at(grid_position);
  QMenu menu(this);
  if (index >= 0) {
    menu.addAction(tr("Edit Color..."), this, [this, index] { emit entry_edit_requested(index); });
    const bool named = static_cast<std::size_t>(index) < names_.size() && !names_[static_cast<std::size_t>(index)].empty();
    auto* rename = menu.addAction(named ? tr("Rename") : tr("Set Name"), this,
                                  [this, index] { emit entry_name_requested(index); });
    rename->setObjectName(QStringLiteral("paletteRenameAction"));
    menu.addAction(tr("Copy Hex Code"), this, [this, index] { emit copy_color_requested(index); });
    auto* remove = menu.addAction(tr("Remove Color"), this, [this, index] { emit remove_entry_requested(index); });
    remove->setEnabled(grid_->color_count() > 1);
    menu.addSeparator();
  }
  menu.addAction(tr("Add Foreground Color"), this, [this] { emit add_from_foreground_requested(); });
  menu.exec(grid_->mapToGlobal(grid_position));
}

std::optional<LoadedPaletteFile> read_palette_file_quietly(const QString& path) {
  if (path.isEmpty()) {
    return std::nullopt;
  }
  try {
    auto data = patchy::palette_io::read_palette_file(to_filesystem_path(path));
    if (data.colors.empty()) {
      return std::nullopt;
    }
    return LoadedPaletteFile{std::move(data.colors), QFileInfo(path).fileName(), path, std::move(data.names)};
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

std::optional<LoadedPaletteFile> prompt_load_palette_file(QWidget* parent, const QString& dialog_object_name) {
  auto settings = app_settings();
  const auto last_dir = settings.value(QStringLiteral("palettes/lastDirectory")).toString();
  const auto path = get_open_file_name(
      parent, QObject::tr("Load Palette"), last_dir,
      QObject::tr("Palette Files (*.pal *.gpl *.hex *.act *.aco *.ase *.bmp);;All Files (*)"),
      nullptr, dialog_object_name);
  if (path.isEmpty()) {
    return std::nullopt;
  }
  settings.setValue(QStringLiteral("palettes/lastDirectory"), QFileInfo(path).absolutePath());
  try {
    auto data = patchy::palette_io::read_palette_file(to_filesystem_path(path));
    if (data.colors.empty()) {
      throw std::runtime_error("The palette file contains no colors");
    }
    return LoadedPaletteFile{std::move(data.colors), QFileInfo(path).fileName(), path, std::move(data.names)};
  } catch (const std::exception& error) {
    QMessageBox::warning(parent, QObject::tr("Load Palette"),
                         QObject::tr("Could not load the palette file.\n%1").arg(QObject::tr(error.what())));
    return std::nullopt;
  }
}

std::optional<QString> prompt_save_palette_file(QWidget* parent, const std::vector<RgbColor>& colors,
                                                const std::vector<std::string>& names) {
  if (colors.empty()) {
    return std::nullopt;
  }
  auto settings = app_settings();
  const auto last_dir = settings.value(QStringLiteral("palettes/lastDirectory")).toString();
  QString selected_filter;
  // The trailing slash keeps last_dir a directory through the shared dialog's
  // QFileInfo-based initial-path handling (a bare directory path would be
  // split into parent dir + suggested file name).
  auto path = get_save_file_name(
      parent, QObject::tr("Save Palette"), last_dir.isEmpty() ? QString() : last_dir + QLatin1Char('/'),
      QObject::tr("GIMP Palette (*.gpl);;Hex Colors (*.hex);;JASC Palette (*.pal);;Adobe Color Table (*.act);;"
                  "Adobe Color Swatches (*.aco);;PNG Swatch Strip (*.png)"),
      &selected_filter, QStringLiteral("paletteSaveFileDialog"));
  if (path.isEmpty()) {
    return std::nullopt;
  }
  auto suffix = QFileInfo(path).suffix().toLower();
  if (suffix.isEmpty()) {
    // Derive the extension from the chosen filter, e.g. "... (*.gpl)".
    const auto star = selected_filter.indexOf(QStringLiteral("(*."));
    if (star >= 0) {
      suffix = selected_filter.mid(star + 3, selected_filter.indexOf(')') - star - 3).toLower();
      path += QLatin1Char('.') + suffix;
    }
  }
  settings.setValue(QStringLiteral("palettes/lastDirectory"), QFileInfo(path).absolutePath());
  try {
    if (suffix == QStringLiteral("png")) {
      constexpr int kCell = 16;
      QImage strip(static_cast<int>(colors.size()) * kCell, kCell, QImage::Format_RGB32);
      for (int index = 0; index < static_cast<int>(colors.size()); ++index) {
        const auto& color = colors[static_cast<std::size_t>(index)];
        for (int y = 0; y < kCell; ++y) {
          for (int x = 0; x < kCell; ++x) {
            strip.setPixel(index * kCell + x, y, qRgb(color.red, color.green, color.blue));
          }
        }
      }
      if (!save_qimage_atomically(strip, path, "PNG")) {
        throw std::runtime_error("Could not write the PNG file");
      }
    } else {
      const auto format = patchy::palette_io::palette_format_for_extension(suffix.toStdString());
      if (!format.has_value()) {
        throw std::runtime_error("Unsupported palette file extension");
      }
      patchy::palette_io::write_palette_file(to_filesystem_path(path), colors, *format,
                                             QFileInfo(path).completeBaseName().toStdString(), names);
    }
    offer_browser_download_for_saved_file(path);
    return QFileInfo(path).fileName();
  } catch (const std::exception& error) {
    QMessageBox::warning(parent, QObject::tr("Save Palette"),
                         QObject::tr("Could not save the palette file.\n%1").arg(QObject::tr(error.what())));
    return std::nullopt;
  }
}

}  // namespace patchy::ui
