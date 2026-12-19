#include "ui/palette_swatches.hpp"

#include "ui/theme_palette.hpp"

#include <QColor>
#include <QFormLayout>
#include <QPainter>
#include <QString>

#include <algorithm>
#include <cstddef>
#include <utility>

namespace patchy::ui {

namespace {

constexpr int kColumns = 32;
constexpr int kPitch = 9;

[[nodiscard]] int rows_for(std::size_t count) {
  return std::max(1, static_cast<int>((count + kColumns - 1) / kColumns));
}

}  // namespace

PaletteSwatches::PaletteSwatches(QWidget* parent) : QWidget(parent) {
  setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  set_colors({});
}

void PaletteSwatches::set_colors(std::vector<QRgb> colors) {
  colors_ = std::move(colors);
  setProperty("webExportPaletteCount", static_cast<int>(colors_.size()));
  update_height();
  update();
}

void PaletteSwatches::set_reserved_colors(int count) {
  reserved_ = std::max(0, count);
  update_height();
}

void PaletteSwatches::update_height() {
  const int rows = std::max(rows_for(colors_.size()), rows_for(static_cast<std::size_t>(reserved_)));
  setFixedHeight(rows * kPitch + 3);
}

QSize PaletteSwatches::sizeHint() const { return {kColumns * kPitch + 3, height()}; }

void PaletteSwatches::paintEvent(QPaintEvent*) {
  QPainter painter(this);
  painter.fillRect(rect(), theme().field_bg);
  painter.setPen(theme().group_box_border);
  painter.drawRect(rect().adjusted(0, 0, -1, -1));
  for (std::size_t index = 0; index < colors_.size(); ++index) {
    const auto column = static_cast<int>(index % kColumns);
    const auto row = static_cast<int>(index / kColumns);
    painter.fillRect(QRect(2 + column * kPitch, 2 + row * kPitch, kPitch - 1, kPitch - 1), QColor(colors_[index]));
  }
}

PaletteSwatches* add_palette_swatches_row(QFormLayout* form, QWidget* parent, const QString& prefix) {
  auto* swatches = new PaletteSwatches(parent);
  swatches->setObjectName(prefix + QStringLiteral("PaletteSwatches"));
  swatches->setToolTip(QObject::tr("The colors the file uses"));
  form->addRow(QObject::tr("Palette:"), swatches);
  return swatches;
}

}  // namespace patchy::ui
