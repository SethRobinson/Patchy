#pragma once

// The cells of the Glyphs panel (docs/glyphs-panel.md): one face's glyphs in rows, drawn from their
// outlines. Only the cells on show are drawn, into a cache of fixed size, and where a cell sits is
// arithmetic, so a face with 60,000 characters scrolls like one with 200.

#include "core/opentype_tables.hpp"

#include <QAbstractScrollArea>
#include <QCache>
#include <QFont>
#include <QPixmap>
#include <QRawFont>
#include <QString>

#include <memory>
#include <vector>

namespace patchy::ui {

// One face of an installed family, as text is drawn in it.
struct GlyphFace {
  QString family;
  QString style;  // empty: Regular
  QRawFont raw;
  bool pictures{false};  // emoji with colors of their own
};
// The face itself, never one Qt puts in its place for other letters; null when the family is not
// installed. Kept for the faces asked for last.
[[nodiscard]] std::shared_ptr<const GlyphFace> glyph_face(const QString& family, const QString& style);
// The font text in this family and style is shaped with, at a size good for comparing glyphs.
[[nodiscard]] QFont glyph_face_font(const QString& family, const QString& style);
// Every character the face has, in code order, without the codes that are no character of a text
// (control codes, line and paragraph separators, noncharacters).
[[nodiscard]] std::vector<FontCharacter> glyph_face_characters(const GlyphFace& face);

struct GlyphCell {
  std::shared_ptr<const GlyphFace> face;
  char32_t code{0};
  quint32 glyph{0};
};

class GlyphGrid final : public QAbstractScrollArea {
  Q_OBJECT

public:
  explicit GlyphGrid(QWidget* parent = nullptr);

  void set_cells(std::vector<GlyphCell> cells);
  [[nodiscard]] const std::vector<GlyphCell>& cells() const noexcept { return cells_; }
  // The width and height of a cell in pixels.
  void set_cell_side(int side);
  [[nodiscard]] int cell_side() const noexcept { return side_; }
  // While a text is open its letters are typed wherever the keyboard is: the grid hands on the keys
  // that are text, which would otherwise be tool shortcuts.
  void set_hands_on_text_keys(bool on) { hands_on_text_keys_ = on; }
  // One row that shows as many cells as fit and never scrolls.
  void set_single_row(bool single_row);

  [[nodiscard]] int current_index() const noexcept { return current_; }
  // -1 takes the mark away. Scrolls the cell into view.
  void set_current_index(int index);
  [[nodiscard]] int columns() const;
  // Where cell `index` is drawn in the viewport, scrolled-out cells included; empty for no cell.
  [[nodiscard]] QRect cell_rect(int index) const;
  [[nodiscard]] int index_at(const QPoint& position) const;
  // How many cells were drawn anew, not from the cache (tests).
  [[nodiscard]] int drawn_cells() const noexcept { return drawn_cells_; }
  [[nodiscard]] qsizetype cached_cells() const { return pictures_.count(); }

  [[nodiscard]] QSize minimumSizeHint() const override;
  [[nodiscard]] QSize sizeHint() const override { return minimumSizeHint(); }

signals:
  void current_changed(int index);
  // The cell under the mouse; -1 when there is none.
  void hovered(int index);
  // A double-click (`by_key` false) or Enter on a cell.
  void activated(int index, bool by_key);
  void escape_pressed();
  void text_key_pressed(QKeyEvent* event);
  // Ctrl and the wheel: +1 for larger cells, -1 for smaller.
  void zoom_requested(int step);

protected:
  bool event(QEvent* event) override;
  bool viewportEvent(QEvent* event) override;
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseDoubleClickEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void focusInEvent(QFocusEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;

private:
  void update_scroll_range();
  void set_hovered(int index);
  [[nodiscard]] int left_margin() const;
  [[nodiscard]] const QPixmap& cell_picture(const GlyphCell& cell);
  [[nodiscard]] QPixmap draw_cell(const GlyphCell& cell) const;

  std::vector<GlyphCell> cells_;
  int side_{40};
  int current_{-1};
  int hovered_{-1};
  bool single_row_{false};
  bool hands_on_text_keys_{false};
  QCache<QString, QPixmap> pictures_;
  int pictures_theme_{-1};
  double pictures_ratio_{0.0};
  int drawn_cells_{0};
};

// What the panel and a tooltip call a cell: "U+2605 BLACK STAR".
[[nodiscard]] QString glyph_cell_description(const GlyphCell& cell);

}  // namespace patchy::ui
