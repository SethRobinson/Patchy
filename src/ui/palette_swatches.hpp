#pragma once

#include <QRgb>
#include <QWidget>

#include <vector>

class QFormLayout;
class QString;

namespace patchy::ui {

// The colors a GIF or palette PNG uses, as a grid of small cells (32 per row, so 256 colors
// take 8 rows): Export for Web's PNG and GIF settings and GIF Options (GitHub issue 863). The
// cells show image colors (user data); the frame is a theme role. The dynamic property
// `webExportPaletteCount` is the number of colors shown.
class PaletteSwatches final : public QWidget {
public:
  explicit PaletteSwatches(QWidget* parent);

  void set_colors(std::vector<QRgb> colors);
  // Keeps room for at least this many colors, so a dialog does not grow when a result with more
  // colors lands (GIF Options passes its Colors value). 0, the default, sizes to the colors shown.
  void set_reserved_colors(int count);
  [[nodiscard]] const std::vector<QRgb>& colors() const { return colors_; }

  [[nodiscard]] QSize sizeHint() const override;

protected:
  void paintEvent(QPaintEvent* event) override;

private:
  void update_height();

  std::vector<QRgb> colors_;
  int reserved_{0};
};

// Adds the swatches as the form's "Palette:" row, object name `<prefix>PaletteSwatches`.
[[nodiscard]] PaletteSwatches* add_palette_swatches_row(QFormLayout* form, QWidget* parent, const QString& prefix);

}  // namespace patchy::ui
