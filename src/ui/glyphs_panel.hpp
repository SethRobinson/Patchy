#pragma once

// The Glyphs panel (docs/glyphs-panel.md, GitHub issue 900): the characters of one font, to look through,
// search and put into the text being edited, and the other forms of the one character selected in it.
//
// Design limits (docs/legal-constraints-interface.md, "Glyphs panel"): a search looks in Patchy's own list
// of Unicode names and never in the font, which only decides which of the found characters are shown;
// nothing of the panel is drawn or offered at the text; and the other forms are those of the selected
// character, in the font's order, as glyphs: no feature is named, and a cell of the characters leads to none.

#include "core/opentype_tables.hpp"
#include "ui/glyph_grid.hpp"
#include "ui/letter_forms.hpp"

#include <QString>
#include <QWidget>

#include <memory>
#include <optional>
#include <vector>

class QComboBox;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QToolButton;

namespace patchy::ui {

class FontPickerCombo;

class GlyphsPanel final : public QWidget {
  Q_OBJECT

public:
  explicit GlyphsPanel(QWidget* parent = nullptr);

  // The font of the text being edited, or of the next text: what the panel shows until the user picks
  // another font in it. `style` is empty for Regular.
  void set_text_font(const QString& family, const QString& style);
  // Whether a text is being edited, so that a character can go in.
  void set_text_open(bool open);
  // The one character selected in the text being edited, whose forms the second view lists.
  void set_selected_letter(const SelectedLetter& letter);
  // Which of the two views is on show. Every start begins with the characters.
  void show_forms(bool forms);
  [[nodiscard]] bool shows_forms() const noexcept { return shows_forms_; }

  [[nodiscard]] QString family() const { return family_; }
  [[nodiscard]] QString style() const { return style_; }
  [[nodiscard]] bool follows_text_font() const;
  [[nodiscard]] GlyphGrid* grid() const noexcept { return grid_; }
  [[nodiscard]] GlyphGrid* recent_grid() const noexcept { return recent_grid_; }

  // Puts a character at the start of the recent row, once it went into a text.
  void remember(const GlyphCell& cell);

signals:
  // The user asked for the character: a double-click, Enter or the Insert button. `by_key` leaves the
  // keyboard in the panel.
  void insert_requested(const patchy::ui::GlyphCell& cell, bool by_key);
  // The user picked a form for the selected character; nullopt for its ordinary one.
  void form_requested(const std::optional<patchy::psd::PsdPickedGlyph>& form, bool by_key);
  // Escape, or a pick in a list: the keyboard belongs to the text again.
  void keyboard_return_requested();
  // A letter key pressed in the grid while a text is open: it belongs to the text, and so does the
  // keyboard from there on.
  void text_key_pressed(QKeyEvent* event);

protected:
  void showEvent(QShowEvent* event) override;
  void focusInEvent(QFocusEvent* event) override;
  void changeEvent(QEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  void pick_font(const QString& family);
  void show_font(const QString& family, const QString& style);
  void load_font();
  void rebuild_show_list();
  void rebuild_grid();
  void rebuild_forms();
  void mark_form_in_use();
  void show_empty(const QString& message);
  [[nodiscard]] std::vector<FontCharacter> shown_characters() const;
  void show_details(int hovered);
  void refresh_state();
  void retranslate();
  void set_cell_side(int side);
  void load_recent();
  void activate(const GlyphGrid& grid, int index, bool by_key);

  QToolButton* characters_button_{nullptr};
  QToolButton* forms_button_{nullptr};
  FontPickerCombo* font_combo_{nullptr};
  QComboBox* style_combo_{nullptr};
  QToolButton* follow_button_{nullptr};
  QLineEdit* search_edit_{nullptr};
  QComboBox* show_combo_{nullptr};
  GlyphGrid* grid_{nullptr};
  QLabel* empty_label_{nullptr};
  QLabel* recent_label_{nullptr};
  GlyphGrid* recent_grid_{nullptr};
  QLabel* details_label_{nullptr};
  QLabel* hint_label_{nullptr};
  QSlider* size_slider_{nullptr};
  QPushButton* insert_button_{nullptr};

  QString family_;
  QString style_;
  QString text_family_;
  QString text_style_;
  std::shared_ptr<const GlyphFace> face_;
  std::vector<FontCharacter> characters_;  // of face_, in code order
  SelectedLetter letter_;
  std::shared_ptr<const GlyphFace> letter_face_;
  std::vector<psd::PsdPickedGlyph> forms_;  // the cells after the ordinary form's
  bool shows_forms_{false};
  bool forms_stale_{true};
  bool font_stale_{true};
  bool text_open_{false};
  bool recent_loaded_{false};
};

}  // namespace patchy::ui
