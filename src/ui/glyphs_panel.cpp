#include "ui/glyphs_panel.hpp"

#include "ui/app_settings.hpp"
#include "ui/blend_mode_ui.hpp"
#include "ui/font_picker.hpp"
#include "ui/letter_forms.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/text_font_service.hpp"
#include "ui/text_style_list.hpp"
#include "ui/ui_text_size.hpp"
#include "ui/unicode_characters.hpp"

#include <QAbstractScrollArea>
#include <QButtonGroup>
#include <QEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>

namespace patchy::ui {

namespace {

// Permanent settings keys.
constexpr auto kCellSideKey = "glyphs/cellSize";
constexpr auto kRecentKey = "glyphs/recent";  // "2605\tSegoe UI Symbol\t", the last one first

constexpr int kSmallestCell = 28;
constexpr int kLargestCell = 88;
constexpr int kDefaultCell = 40;
constexpr int kCellStep = 6;
constexpr int kRecentCell = 32;
constexpr int kKeptRecent = 24;
constexpr const char* kContext = "patchy::ui::GlyphsPanel";

// The kinds the Show list narrows a font by, before the blocks of the standard.
enum class Kind { All, Letters, Numbers, Punctuation, Currency, Math, Arrows, Symbols, Marks, Spaces, PrivateUse };
struct KindName {
  Kind kind;
  const char* name;
};
constexpr std::array kKinds{
    KindName{Kind::All, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "All Characters")},
    KindName{Kind::Letters, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "Letters")},
    KindName{Kind::Numbers, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "Numbers")},
    KindName{Kind::Punctuation, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "Punctuation")},
    KindName{Kind::Currency, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "Currency")},
    KindName{Kind::Math, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "Math")},
    KindName{Kind::Arrows, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "Arrows")},
    KindName{Kind::Symbols, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "Symbols")},
    KindName{Kind::Marks, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "Combining Marks")},
    KindName{Kind::Spaces, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "Spaces and Invisible")},
    KindName{Kind::PrivateUse, QT_TRANSLATE_NOOP("patchy::ui::GlyphsPanel", "Private Use")},
};

bool in_arrow_block(char32_t code) {
  return (code >= 0x2190 && code <= 0x21FF) || (code >= 0x27F0 && code <= 0x27FF) ||
         (code >= 0x2900 && code <= 0x297F) || (code >= 0x2B00 && code <= 0x2B11) ||
         (code >= 0x2B30 && code <= 0x2B4F) || (code >= 0x2B5A && code <= 0x2BB8) ||
         (code >= 0x1F800 && code <= 0x1F8FF);
}

Kind kind_of(char32_t code) {
  if (in_arrow_block(code)) {
    return Kind::Arrows;
  }
  switch (QChar::category(code)) {
    case QChar::Mark_NonSpacing:
    case QChar::Mark_SpacingCombining:
    case QChar::Mark_Enclosing:
      return Kind::Marks;
    case QChar::Number_DecimalDigit:
    case QChar::Number_Letter:
    case QChar::Number_Other:
      return Kind::Numbers;
    case QChar::Separator_Space:
    case QChar::Separator_Line:
    case QChar::Separator_Paragraph:
    case QChar::Other_Control:
    case QChar::Other_Format:
      return Kind::Spaces;
    case QChar::Other_PrivateUse:
      return Kind::PrivateUse;
    case QChar::Letter_Uppercase:
    case QChar::Letter_Lowercase:
    case QChar::Letter_Titlecase:
    case QChar::Letter_Modifier:
    case QChar::Letter_Other:
      return Kind::Letters;
    case QChar::Punctuation_Connector:
    case QChar::Punctuation_Dash:
    case QChar::Punctuation_Open:
    case QChar::Punctuation_Close:
    case QChar::Punctuation_InitialQuote:
    case QChar::Punctuation_FinalQuote:
    case QChar::Punctuation_Other:
      return Kind::Punctuation;
    case QChar::Symbol_Currency:
      return Kind::Currency;
    case QChar::Symbol_Math:
      return Kind::Math;
    default:
      return Kind::Symbols;
  }
}

// The font's characters among `codes`, both in code order.
std::vector<FontCharacter> characters_among(const std::vector<FontCharacter>& characters, const std::vector<char32_t>& codes) {
  std::vector<FontCharacter> found;
  auto next = characters.begin();
  for (const auto code : codes) {
    next = std::lower_bound(next, characters.end(), code,
                            [](const FontCharacter& character, char32_t wanted) { return character.code < wanted; });
    if (next == characters.end()) {
      break;
    }
    if (next->code == code) {
      found.push_back(*next);
    }
  }
  return found;
}

}  // namespace

GlyphsPanel::GlyphsPanel(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("glyphsPanel"));
  // A press on a button or a label here would else give the keyboard to the scroll area around the
  // panel, and that closes an open text.
  setFocusPolicy(Qt::ClickFocus);
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(6, 6, 6, 6);
  layout->setSpacing(6);

  auto* view_row = new QHBoxLayout();
  view_row->setSpacing(4);
  auto* views = new QButtonGroup(this);
  const auto add_view = [&](const char* name, const char* text, const char* tooltip) {
    auto* button = new QToolButton(this);
    button->setObjectName(QLatin1String(name));
    button->setCheckable(true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    bind_translated_text(button, text, kContext);
    bind_translated_tooltip(button, tooltip, kContext);
    views->addButton(button);
    view_row->addWidget(button, 1);
    return button;
  };
  characters_button_ = add_view("glyphsCharactersButton", QT_TR_NOOP("Characters"), QT_TR_NOOP("The characters of a font"));
  forms_button_ = add_view("glyphsFormsButton", QT_TR_NOOP("Other Forms"),
                           QT_TR_NOOP("Other forms of the character selected in the text, in its font"));
  characters_button_->setChecked(true);
  layout->addLayout(view_row);

  font_combo_ = new FontPickerCombo(this);
  font_combo_->setObjectName(QStringLiteral("glyphsFontCombo"));
  font_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  font_combo_->setMinimumContentsLength(8);
  bind_translated_tooltip(font_combo_, QT_TR_NOOP("Font"), kContext);
  layout->addWidget(font_combo_);

  auto* style_row = new QHBoxLayout();
  style_row->setSpacing(4);
  style_combo_ = new PopupAwareComboBox(this);
  style_combo_->setObjectName(QStringLiteral("glyphsStyleCombo"));
  style_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  style_combo_->setMinimumContentsLength(6);
  bind_translated_tooltip(style_combo_, QT_TR_NOOP("Font style"), kContext);
  style_row->addWidget(style_combo_, 1);
  follow_button_ = new QToolButton(this);
  follow_button_->setObjectName(QStringLiteral("glyphsFollowTextButton"));
  follow_button_->setCheckable(true);
  follow_button_->setChecked(true);
  follow_button_->setFocusPolicy(Qt::NoFocus);
  bind_translated_text(follow_button_, QT_TR_NOOP("Text Font"), kContext);
  bind_translated_tooltip(follow_button_, QT_TR_NOOP("Show the font of the text you are editing"), kContext);
  style_row->addWidget(follow_button_);
  layout->addLayout(style_row);

  search_edit_ = new QLineEdit(this);
  search_edit_->setObjectName(QStringLiteral("glyphsSearchEdit"));
  search_edit_->setClearButtonEnabled(true);
  search_edit_->installEventFilter(this);
  layout->addWidget(search_edit_);

  show_combo_ = new PopupAwareComboBox(this);
  show_combo_->setObjectName(QStringLiteral("glyphsShowCombo"));
  show_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  show_combo_->setMinimumContentsLength(8);
  show_combo_->setMaxVisibleItems(20);
  bind_translated_tooltip(show_combo_, QT_TR_NOOP("Which characters to show"), kContext);
  layout->addWidget(show_combo_);

  grid_ = new GlyphGrid(this);
  grid_->setObjectName(QStringLiteral("glyphsGrid"));
  layout->addWidget(grid_, 1);

  empty_label_ = new QLabel(this);
  empty_label_->setObjectName(QStringLiteral("glyphsEmptyLabel"));
  empty_label_->setWordWrap(true);
  empty_label_->setTextFormat(Qt::PlainText);
  empty_label_->hide();
  layout->addWidget(empty_label_, 1, Qt::AlignTop);

  // Two lines are always kept, so that the grid does not move as the mouse goes over it.
  details_label_ = new QLabel(this);
  details_label_->setObjectName(QStringLiteral("glyphsDetailsLabel"));
  details_label_->setWordWrap(true);
  details_label_->setTextFormat(Qt::PlainText);
  details_label_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
  details_label_->setFixedHeight(2 * QFontMetrics(details_label_->font()).lineSpacing() + 2);
  layout->addWidget(details_label_);

  recent_label_ = new QLabel(this);
  recent_label_->setObjectName(QStringLiteral("glyphsRecentLabel"));
  bind_translated_text(recent_label_, QT_TR_NOOP("Recently inserted"), kContext);
  layout->addWidget(recent_label_);
  recent_grid_ = new GlyphGrid(this);
  recent_grid_->setObjectName(QStringLiteral("glyphsRecentGrid"));
  recent_grid_->set_single_row(true);
  recent_grid_->set_cell_side(kRecentCell);
  layout->addWidget(recent_grid_);

  hint_label_ = new QLabel(this);
  hint_label_->setObjectName(QStringLiteral("glyphsHintLabel"));
  hint_label_->setWordWrap(true);
  keep_wrapped_label_height(*hint_label_);
  bind_translated_text(hint_label_, QT_TR_NOOP("Edit a text to insert characters into it."), kContext);
  layout->addWidget(hint_label_);

  auto* bottom_row = new QHBoxLayout();
  bottom_row->setSpacing(6);
  size_slider_ = new QSlider(Qt::Horizontal, this);
  size_slider_->setObjectName(QStringLiteral("glyphsSizeSlider"));
  size_slider_->setRange(kSmallestCell, kLargestCell);
  size_slider_->setPageStep(kCellStep);
  size_slider_->setMinimumWidth(50);
  bind_translated_tooltip(size_slider_, QT_TR_NOOP("Size of the characters in the list"), kContext);
  bottom_row->addWidget(size_slider_, 1);
  insert_button_ = new QPushButton(this);
  insert_button_->setObjectName(QStringLiteral("glyphsInsertButton"));
  insert_button_->setFocusPolicy(Qt::NoFocus);
  bottom_row->addWidget(insert_button_);
  layout->addLayout(bottom_row);

  connect(views, &QButtonGroup::buttonClicked, this, [this] { show_forms(forms_button_->isChecked()); });
  connect(font_combo_, &QFontComboBox::currentFontChanged, this, [this] { pick_font(font_combo_->row_family()); });
  // The row the list is on already is a pick too: the panel stays with this font.
  connect(font_combo_, &QComboBox::activated, this, [this](int) {
    pick_font(font_combo_->row_family());
    emit keyboard_return_requested();
  });
  connect(style_combo_, &QComboBox::activated, this, [this](int) {
    follow_button_->setChecked(false);
    show_font(family_, style_combo_->currentData().toString());
    emit keyboard_return_requested();
  });
  connect(follow_button_, &QToolButton::clicked, this, [this](bool on) {
    if (on && !text_family_.isEmpty()) {
      show_font(text_family_, text_style_);
    }
  });
  connect(search_edit_, &QLineEdit::textChanged, this, [this] { rebuild_grid(); });
  connect(show_combo_, &QComboBox::currentIndexChanged, this, [this](int) { rebuild_grid(); });
  connect(size_slider_, &QSlider::valueChanged, this, [this](int value) { set_cell_side(value); });
  for (auto* grid : {grid_, recent_grid_}) {
    connect(grid, &GlyphGrid::activated, this, [this, grid](int index, bool by_key) { activate(*grid, index, by_key); });
    connect(grid, &GlyphGrid::escape_pressed, this, [this] { emit keyboard_return_requested(); });
    connect(grid, &GlyphGrid::text_key_pressed, this, &GlyphsPanel::text_key_pressed);
    connect(grid, &GlyphGrid::zoom_requested, this,
            [this](int step) { size_slider_->setValue(size_slider_->value() + step * kCellStep); });
  }
  connect(grid_, &GlyphGrid::hovered, this, [this](int index) { show_details(index); });
  connect(grid_, &GlyphGrid::current_changed, this, [this](int) {
    show_details(-1);
    refresh_state();
  });
  connect(insert_button_, &QPushButton::clicked, this, [this] { activate(*grid_, grid_->current_index(), false); });

  const int side = std::clamp(app_settings().value(QLatin1String(kCellSideKey), kDefaultCell).toInt(), kSmallestCell, kLargestCell);
  {
    const QSignalBlocker blocker(size_slider_);
    size_slider_->setValue(side);
  }
  grid_->set_cell_side(side);
  retranslate();
  refresh_state();
}

bool GlyphsPanel::follows_text_font() const { return follow_button_->isChecked(); }

void GlyphsPanel::set_text_font(const QString& family, const QString& style) {
  text_family_ = family;
  text_style_ = style;
  if (follows_text_font()) {
    show_font(family, style);
  }
}

void GlyphsPanel::set_text_open(bool open) {
  if (open != text_open_) {
    text_open_ = open;
    grid_->set_hands_on_text_keys(open);
    recent_grid_->set_hands_on_text_keys(open);
    refresh_state();
  }
}

void GlyphsPanel::set_selected_letter(const SelectedLetter& letter) {
  if (letter == letter_) {
    return;
  }
  const bool same_forms = letter.letter == letter_.letter && letter.family == letter_.family && letter.style == letter_.style;
  letter_ = letter;
  if (same_forms && !forms_stale_ && !(forms_.empty() && letter_.picked.has_value())) {
    if (shows_forms_) {
      mark_form_in_use();
    }
    return;
  }
  forms_stale_ = true;
  if (shows_forms_ && isVisible()) {
    rebuild_forms();
  }
}

void GlyphsPanel::show_forms(bool forms) {
  (forms ? forms_button_ : characters_button_)->setChecked(true);
  if (forms == shows_forms_) {
    return;
  }
  shows_forms_ = forms;
  for (auto* widget : std::initializer_list<QWidget*>{font_combo_, style_combo_, follow_button_, search_edit_, show_combo_}) {
    widget->setVisible(!forms);
  }
  forms_stale_ = true;
  if (forms) {
    rebuild_forms();
  } else {
    load_font();
    rebuild_grid();
  }
}

// The ordinary form first, then the others by their place in the font.
void GlyphsPanel::rebuild_forms() {
  forms_stale_ = false;
  forms_.clear();
  letter_face_ = letter_.letter != 0 ? glyph_face(letter_.family, letter_.style) : nullptr;
  std::vector<GlyphCell> cells;
  if (letter_face_ != nullptr) {
    auto forms = letter_forms(*letter_face_, letter_.letter);
    // A letter with a form of its own always has the way back, whatever the font on this computer lists.
    if (forms.ordinary != 0 && (!forms.others.empty() || letter_.picked.has_value())) {
      cells.push_back({letter_face_, letter_.letter, forms.ordinary});
      for (const auto& form : forms.others) {
        cells.push_back({letter_face_, letter_.letter, static_cast<quint32>(form.glyph)});
      }
      forms_ = std::move(forms.others);
    }
  }
  const bool empty = cells.empty();
  grid_->set_cells(std::move(cells));
  show_empty(!empty                    ? QString()
             : letter_.letter == 0     ? tr("Select one character in the text you are editing to see its other forms.")
             : letter_face_ == nullptr ? tr("This font is not on this computer.")
                                       : tr("This character has no other forms in its font."));
  mark_form_in_use();
  show_details(-1);
  refresh_state();
}

void GlyphsPanel::mark_form_in_use() {
  const auto& cells = grid_->cells();
  if (cells.empty() || letter_face_ == nullptr) {
    return;
  }
  const auto glyph = selected_letter_glyph(*letter_face_, letter_);
  const auto used = std::find_if(cells.begin(), cells.end(), [glyph](const GlyphCell& cell) { return cell.glyph == glyph; });
  grid_->set_current_index(used != cells.end() ? static_cast<int>(used - cells.begin()) : 0);
}

void GlyphsPanel::show_empty(const QString& message) {
  empty_label_->setText(message);
  empty_label_->setVisible(!message.isEmpty());
  grid_->setVisible(message.isEmpty());
}

void GlyphsPanel::pick_font(const QString& family) {
  follow_button_->setChecked(false);
  show_font(family, style_);
}

void GlyphsPanel::show_font(const QString& family, const QString& style) {
  if (family.trimmed().isEmpty() || (family == family_ && style == style_)) {
    return;
  }
  family_ = family;
  style_ = style;
  font_stale_ = true;
  if (isVisible() && !shows_forms_) {
    load_font();
  }
}

// Reads the font when the panel shows it, never for a closed panel.
void GlyphsPanel::load_font() {
  if (!font_stale_) {
    return;
  }
  font_stale_ = false;
  {
    const QSignalBlocker blocker(font_combo_);
    font_combo_->setCurrentFont(QFont(text_style_query_family(family_)));
  }
  {
    const QSignalBlocker blocker(style_combo_);
    style_combo_->clear();
    fill_text_style_list(*style_combo_, family_, style_);
    style_ = style_combo_->currentData().toString();  // the nearest face a newly picked family has
  }
  face_ = glyph_face(family_, style_);
  font_combo_->set_missing_family(face_ == nullptr ? family_ : QString());
  characters_ = face_ != nullptr ? glyph_face_characters(*face_) : std::vector<FontCharacter>{};
  rebuild_show_list();
  rebuild_grid();
}

// The kinds and blocks this font has something of. The choice stays when the next font has it too.
void GlyphsPanel::rebuild_show_list() {
  const QSignalBlocker blocker(show_combo_);
  const auto chosen = show_combo_->currentData();
  show_combo_->clear();
  std::array<bool, kKinds.size()> present{};
  present[0] = true;
  std::vector<const UnicodeBlock*> blocks;
  for (const auto& character : characters_) {
    present[static_cast<std::size_t>(kind_of(character.code))] = true;
    if (blocks.empty() || character.code > blocks.back()->last) {
      if (const auto* block = unicode_block_of(character.code); block != nullptr) {
        blocks.push_back(block);
      }
    }
  }
  for (const auto& entry : kKinds) {
    if (present[static_cast<std::size_t>(entry.kind)]) {
      show_combo_->addItem(tr(entry.name), static_cast<int>(entry.kind));
    }
  }
  if (!blocks.empty()) {
    show_combo_->insertSeparator(show_combo_->count());
  }
  for (const auto* block : blocks) {
    show_combo_->addItem(block->name, block->name);
  }
  show_combo_->setCurrentIndex(std::max(0, chosen.isValid() ? show_combo_->findData(chosen) : 0));
}

// A search goes through the whole font, whatever the Show list says.
std::vector<FontCharacter> GlyphsPanel::shown_characters() const {
  const auto search = search_edit_->text().trimmed();
  if (!search.isEmpty()) {
    const auto codes = search.toUcs4();
    const bool plain_words = std::all_of(codes.begin(), codes.end(), [](uint code) { return code < 0x80; });
    std::vector<char32_t> wanted;
    if (codes.size() == 1 || !plain_words) {
      wanted.assign(codes.begin(), codes.end());  // the characters themselves, typed or pasted
    } else {
      TypedCharacterCode typed;
      const bool is_code = parse_character_code(search, typed);
      if (!is_code || !typed.only_code) {
        wanted = unicode_characters_named(search);
      }
      if (is_code) {
        wanted.push_back(typed.code);
      }
    }
    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
    return characters_among(characters_, wanted);
  }
  const auto chosen = show_combo_->currentData();
  if (chosen.typeId() == QMetaType::QString) {
    const auto& blocks = unicode_blocks();
    const auto block = std::find_if(blocks.begin(), blocks.end(),
                                    [&chosen](const UnicodeBlock& entry) { return entry.name == chosen.toString(); });
    std::vector<FontCharacter> found;
    if (block != blocks.end()) {
      std::copy_if(characters_.begin(), characters_.end(), std::back_inserter(found),
                   [&block](const FontCharacter& character) { return character.code >= block->first && character.code <= block->last; });
    }
    return found;
  }
  const auto kind = static_cast<Kind>(chosen.toInt());
  if (kind == Kind::All) {
    return characters_;
  }
  std::vector<FontCharacter> found;
  std::copy_if(characters_.begin(), characters_.end(), std::back_inserter(found),
               [kind](const FontCharacter& character) { return kind_of(character.code) == kind; });
  return found;
}

void GlyphsPanel::rebuild_grid() {
  if (font_stale_ || shows_forms_) {
    return;  // load_font and show_forms fill the grid when the characters show
  }
  const auto shown = shown_characters();
  std::vector<GlyphCell> cells;
  cells.reserve(shown.size());
  for (const auto& character : shown) {
    cells.push_back({face_, character.code, character.glyph});
  }
  grid_->set_cells(std::move(cells));
  show_empty(!shown.empty()        ? QString()
             : face_ == nullptr    ? tr("This font is not on this computer.")
             : characters_.empty() ? tr("The characters of this font cannot be listed.")
                                   : tr("This font has no such character."));
  show_combo_->setEnabled(search_edit_->text().trimmed().isEmpty());
  show_details(-1);
  refresh_state();
}

// The code and name of the cell under the mouse, or of the chosen one.
void GlyphsPanel::show_details(int hovered) {
  const int index = hovered >= 0 ? hovered : grid_->current_index();
  const auto& cells = grid_->cells();
  QString text;
  if (index >= 0 && index < static_cast<int>(cells.size())) {
    text = glyph_cell_description(cells[static_cast<std::size_t>(index)]);
    if (shows_forms_) {
      text += QLatin1Char('\n') + (index == 0 ? tr("Ordinary form") : tr("Form %1 of %2").arg(index).arg(cells.size() - 1));
    }
  } else if (!cells.empty()) {
    text = tr("%n character(s)", nullptr, static_cast<int>(cells.size()));
  }
  details_label_->setText(text);
}

void GlyphsPanel::refresh_state() {
  insert_button_->setEnabled(text_open_ && grid_->current_index() >= 0);
  insert_button_->setText(shows_forms_ ? tr("Use") : tr("Insert"));
  insert_button_->setToolTip(shows_forms_ ? tr("Use the chosen form for the selected character (double-click)")
                                          : tr("Insert the chosen character into the text (double-click)"));
  hint_label_->setVisible(!text_open_ && !shows_forms_);
  const bool has_recent = !recent_grid_->cells().empty() && !shows_forms_;
  recent_label_->setVisible(has_recent);
  recent_grid_->setVisible(has_recent);
}

void GlyphsPanel::set_cell_side(int side) {
  grid_->set_cell_side(side);
  app_settings().setValue(QLatin1String(kCellSideKey), side);
}

void GlyphsPanel::activate(const GlyphGrid& grid, int index, bool by_key) {
  if (index < 0 || index >= static_cast<int>(grid.cells().size())) {
    return;
  }
  if (shows_forms_) {
    emit form_requested(index == 0 ? std::nullopt : std::optional(forms_[static_cast<std::size_t>(index) - 1U]), by_key);
    return;
  }
  const auto cell = grid.cells()[static_cast<std::size_t>(index)];  // a copy: an insert changes the recent row
  emit insert_requested(cell, by_key);
}

void GlyphsPanel::remember(const GlyphCell& cell) {
  load_recent();
  auto cells = recent_grid_->cells();
  std::erase_if(cells, [&cell](const GlyphCell& known) { return known.code == cell.code && known.face == cell.face; });
  cells.insert(cells.begin(), cell);
  if (cells.size() > kKeptRecent) {
    cells.resize(kKeptRecent);
  }
  QStringList stored;
  for (const auto& kept : cells) {
    stored << QStringLiteral("%1\t%2\t%3").arg(QString::number(static_cast<uint>(kept.code), 16), kept.face->family, kept.face->style);
  }
  app_settings().setValue(QLatin1String(kRecentKey), stored);
  recent_grid_->set_cells(std::move(cells));
  refresh_state();
}

void GlyphsPanel::load_recent() {
  if (recent_loaded_) {
    return;
  }
  recent_loaded_ = true;
  std::vector<GlyphCell> cells;
  for (const auto& line : app_settings().value(QLatin1String(kRecentKey)).toStringList()) {
    const auto fields = line.split(QLatin1Char('\t'));
    bool ok = false;
    const auto code = fields.value(0).toUInt(&ok, 16);
    if (!ok || fields.size() != 3 || cells.size() >= kKeptRecent) {
      continue;
    }
    // A font that is gone, or no longer has the character, leaves the row.
    auto face = glyph_face(fields[1], fields[2]);
    const auto text = QString::fromUcs4(reinterpret_cast<const char32_t*>(&code), 1);
    const auto glyphs = face != nullptr ? face->raw.glyphIndexesForString(text) : QList<quint32>{};
    if (!glyphs.isEmpty() && glyphs.front() != 0) {
      cells.push_back({std::move(face), static_cast<char32_t>(code), glyphs.front()});
    }
  }
  recent_grid_->set_cells(std::move(cells));
  refresh_state();
}

void GlyphsPanel::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  // A press on its scroll bar is a press on the panel as well.
  if (auto* viewport = parentWidget(); viewport != nullptr) {
    if (auto* area = qobject_cast<QAbstractScrollArea*>(viewport->parentWidget()); area != nullptr) {
      area->setFocusProxy(this);
    }
  }
  load_recent();
  if (shows_forms_) {
    if (forms_stale_) {
      rebuild_forms();
    }
  } else {
    load_font();
  }
}

// The panel itself has no use for the keyboard: an open text gets it back.
void GlyphsPanel::focusInEvent(QFocusEvent* event) {
  QWidget::focusInEvent(event);
  if (text_open_ && event->reason() == Qt::MouseFocusReason) {
    QTimer::singleShot(0, this, [this] {
      if (hasFocus()) {
        emit keyboard_return_requested();
      }
    });
  }
}

bool GlyphsPanel::eventFilter(QObject* watched, QEvent* event) {
  if (watched == search_edit_ && event->type() == QEvent::KeyPress) {
    switch (static_cast<QKeyEvent*>(event)->key()) {
      case Qt::Key_Escape:
        if (search_edit_->text().isEmpty()) {
          emit keyboard_return_requested();
        } else {
          search_edit_->clear();
        }
        return true;
      // To the found characters. Typed text never inserts anything by itself.
      case Qt::Key_Down:
      case Qt::Key_Return:
      case Qt::Key_Enter:
        if (!grid_->cells().empty()) {
          grid_->setFocus(Qt::TabFocusReason);
        }
        return true;
      default:
        break;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void GlyphsPanel::changeEvent(QEvent* event) {
  QWidget::changeEvent(event);
  if (event->type() == QEvent::LanguageChange) {
    retranslate();
    retranslate_text_style_list(*style_combo_);
    rebuild_show_list();
    show_details(-1);
    refresh_state();
    if (shows_forms_) {
      rebuild_forms();
    } else if (grid_->cells().empty()) {
      rebuild_grid();
    }
  }
}

void GlyphsPanel::retranslate() {
  for (auto* child : std::initializer_list<QObject*>{characters_button_, forms_button_, font_combo_, style_combo_,
                                                     follow_button_, show_combo_, recent_label_, hint_label_, size_slider_}) {
    apply_bound_translation(child);
  }
  search_edit_->setPlaceholderText(tr("Search: star, \u2605, U+2605"));
}

}  // namespace patchy::ui
