#include "ui/missing_fonts_dialog.hpp"

#include "ui/dialog_utils.hpp"
#include "ui/font_picker.hpp"
#include "ui/font_replacement_memory.hpp"
#include "ui/text_font_service.hpp"
#include "ui/theme_qss.hpp"
#include "ui/ui_text_size.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontMetricsF>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpacerItem>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QStyleOptionFrame>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace patchy::ui {
namespace {

// The row grid's columns (GitHub issue 774 follow-up 3): the name, a fixed gap, the
// "Replace with:" box, the style's spacing, the picker.
constexpr int kNameColumn = 0;
constexpr int kGapColumn = 1;
constexpr int kBoxColumn = 2;
constexpr int kBoxSpacingColumn = 3;
constexpr int kPickerColumn = 4;
constexpr int kColumnCount = 5;

// Why a built-in candidate is offered, for its row in the picker's "Suggested" section and the
// row's own "Suggested:" line.
QString candidate_reason(const MissingFontCandidate& candidate) {
  switch (candidate.kind) {
    case MissingFontSuggestion::metric:
      //: Beside a suggested font in the Missing Fonts dialog's font list: why it is suggested.
      return QObject::tr("same character widths");
    case MissingFontSuggestion::newer_release:
      //: Beside a suggested font in the Missing Fonts dialog's font list: why it is suggested. The font is a later release of the missing font, by the same maker (Myriad Pro for Myriad).
      return QObject::tr("same design, newer release");
    case MissingFontSuggestion::lookalike:
      //: Beside a suggested font in the Missing Fonts dialog's font list: why it is suggested.
      return QObject::tr("similar design");
    case MissingFontSuggestion::same_type:
      if (candidate.font_type == FontClass::serif) {
        //: Beside a suggested font in the Missing Fonts dialog's font list: why it is suggested.
        return QObject::tr("also a serif font");
      }
      if (candidate.font_type == FontClass::sans) {
        //: Beside a suggested font in the Missing Fonts dialog's font list: why it is suggested.
        return QObject::tr("also a sans-serif font");
      }
      if (candidate.font_type == FontClass::mono) {
        //: Beside a suggested font in the Missing Fonts dialog's font list: why it is suggested.
        return QObject::tr("also a monospaced font");
      }
      break;
    case MissingFontSuggestion::no_symbol_match:
    case MissingFontSuggestion::fallback:
      break;
  }
  return {};
}

// The row starts on a stand-in FontMatch measured (docs/open-fonts.md, "Stand-ins").
bool suggested_by_font_match(const MissingFontEntry& entry) {
  return std::ranges::any_of(entry.candidates, [&entry](const MissingFontCandidate& candidate) {
    return candidate.font_match && candidate.family.compare(entry.suggested, Qt::CaseInsensitive) == 0;
  });
}

// What FontMatch says about a row it has no installed stand-in for (FontMatchStatus), after the
// "FontMatch:" label, then the font the list starts on. Empty for FontMatchStatus::none.
QString font_match_status_text(const MissingFontEntry& entry) {
  QString status;
  switch (entry.font_match) {
    case FontMatchStatus::none:
      return {};
    case FontMatchStatus::download:
      //: Missing font rows, after "FontMatch:" (Patchy's list of font names and the free fonts that look like them). %1 is a free font.
      status = QObject::tr("%1 looks closest, free to download").arg(entry.font_match_family);
      break;
    case FontMatchStatus::no_close_match:
      //: Missing font rows, after "FontMatch:" (Patchy's list of font names and the free fonts that look like them): the list has this font, but no free font in it looks close.
      status = QObject::tr("Knows this font, but no free font looks close");
      break;
    case FontMatchStatus::unknown:
      //: Missing font rows, after "FontMatch:" (Patchy's list of font names and the free fonts that look like them): this font's name is not in the list.
      status = QObject::tr("Does not know this font");
      break;
  }
  if (entry.suggested.isEmpty()) {
    return status;
  }
  const auto reason = candidate_reason(MissingFontCandidate{entry.suggested, entry.suggestion, entry.font_type});
  return status + QLatin1Char('\n') +
         (reason.isEmpty()
              //: Missing font rows, under the FontMatch line. %1 is the installed font the font list starts on.
              ? QObject::tr("Starting on %1, the default font").arg(entry.suggested)
              //: Missing font rows, under the FontMatch line. %1 is the installed font the font list starts on, %2 why ("also a serif font").
              : QObject::tr("Starting on %1 (%2)").arg(entry.suggested, reason));
}

// Where a checkbox's text starts, from its left edge: the label under "Replace with:" lines up
// with it. Measured left to right; QLabel's indent follows the layout direction.
int checkbox_text_offset(const QCheckBox& box) {
  QStyleOptionButton option;
  option.initFrom(&box);
  option.direction = Qt::LeftToRight;
  option.text = box.text();
  option.rect = QRect(QPoint(0, 0), box.sizeHint());
  return std::max(0, box.style()->subElementRect(QStyle::SE_CheckBoxContents, &option, &box).left());
}

// Where a font picker's text starts, from its left edge: the font text under it lines up with it.
int combo_text_offset(const QComboBox& combo) {
  QStyleOptionComboBox option;
  option.initFrom(&combo);
  option.direction = Qt::LeftToRight;
  option.editable = combo.isEditable();
  option.rect = QRect(QPoint(0, 0), combo.sizeHint());
  const auto field = combo.style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, &combo);
  // A line edit draws its text two pixels in from its edge (QLineEdit's horizontal margin).
  const auto margin = combo.lineEdit() != nullptr ? 2 + combo.lineEdit()->textMargins().left() : 0;
  return std::max(0, field.left() + margin);
}

// The text room of a picker `width` wide: its line edit's contents (the edit field less any padding
// the style gives it) less the line edit's own margins (two pixels each side, plus any text
// margins) and one pixel for the cursor.
int combo_text_room(const QComboBox& combo, int width) {
  QStyleOptionComboBox option;
  option.initFrom(&combo);
  option.direction = Qt::LeftToRight;
  option.editable = combo.isEditable();
  option.rect = QRect(0, 0, width, combo.sizeHint().height());
  const auto field = combo.style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, &combo);
  const auto* edit = combo.lineEdit();
  if (edit == nullptr) {
    return field.width();
  }
  // The line edit sits on the edit field; its own style may pad its contents (a theme's QSS).
  QStyleOptionFrame frame;
  frame.initFrom(edit);
  frame.direction = Qt::LeftToRight;
  frame.rect = QRect(QPoint(0, 0), field.size());
  frame.lineWidth = edit->hasFrame() ? edit->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, &frame, edit) : 0;
  const auto contents = edit->style()->subElementRect(QStyle::SE_LineEditContents, &frame, edit);
  return contents.width() - edit->textMargins().left() - edit->textMargins().right() - 4 - 1;
}

// The width the closed picker needs to show a family name of kMissingFontPickerNameLength capital
// W in its own font, never under kMissingFontPickerMinimumWidth (GitHub issue 774 follow-up 3;
// Seth: the picker must hold the longest family name made of capital Ws). Measured with the style
// and the font in use, so it holds for any DPI, theme and language.
int missing_font_picker_width(const QComboBox& combo) {
  const auto* edit = combo.lineEdit();
  const QFontMetricsF metrics(edit != nullptr ? edit->font() : combo.font());
  const auto needed =
      static_cast<int>(std::ceil(metrics.horizontalAdvance(QString(kMissingFontPickerNameLength, QLatin1Char('W')))));
  // The frame, padding and drop arrow around the text room, from the style at a trial width.
  constexpr int kTrial = 400;
  const auto overhead = kTrial - combo_text_room(combo, kTrial);
  return std::max(kMissingFontPickerMinimumWidth, needed + overhead);
}

// The two short sections on top of a row's font list (GitHub issue 692): the fonts chosen for this
// missing font before, most often chosen first, then every built-in candidate with its reason,
// leaving out the ones already listed. The picker drops a section with nothing to show.
std::vector<FontPickerSection> picker_sections(const MissingFontEntry& entry) {
  //: Heading in the Missing Fonts dialog's font list: fonts the user picked for this missing font earlier.
  FontPickerSection chosen{QObject::tr("Chosen before"), {}};
  for (const auto& family : entry.chosen_before_families) {
    chosen.rows.push_back(FontPickerSectionRow{family, QString()});
  }
  // The row's remove button forgets that pick for this missing font (issue 692 follow-up). The
  // row lists the installed family a remembered name matched, so every remembered spelling of it
  // goes.
  chosen.remove = [missing = entry.family](const QString& family) {
    for (const auto& pick : remembered_font_replacements(missing)) {
      if (pick.family.compare(family, Qt::CaseInsensitive) == 0 ||
          available_text_family_match(pick.family) == std::optional<QString>(family)) {
        forget_font_replacement(missing, pick.family);
      }
    }
  };
  //: Tooltip of the x on a row of the Missing Fonts dialog's Chosen before font list section.
  chosen.remove_tooltip = QObject::tr("Remove from Chosen before");
  //: Heading in the Missing Fonts dialog's font list: fonts Patchy suggests for this missing font.
  FontPickerSection suggested{QObject::tr("Suggested"), {}};
  for (const auto& candidate : entry.candidates) {
    if (!entry.chosen_before_families.contains(candidate.family, Qt::CaseInsensitive)) {
      suggested.rows.push_back(FontPickerSectionRow{candidate.family, candidate_reason(candidate)});
    }
  }
  return {std::move(chosen), std::move(suggested)};
}

}  // namespace

std::optional<MissingFontsDialogResult> run_missing_fonts_dialog(QWidget* parent,
                                                                 const std::vector<MissingFontEntry>& fonts,
                                                                 bool show_on_open, bool* show_on_open_out,
                                                                 const MissingFontsDownloadOffer& download) {
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("missingFontsDialog"));
  dialog.setWindowTitle(QObject::tr("Missing Fonts"));
  auto* layout = new QVBoxLayout(&dialog);

  auto* intro = new QLabel(QObject::tr("Some fonts used in this document are missing on this computer. Choose an "
                                       "installed font to replace each one in every text layer that uses it, or "
                                       "leave it unresolved."),
                           &dialog);
  intro->setObjectName(QStringLiteral("missingFontsIntroLabel"));
  intro->setWordWrap(true);
  layout->addWidget(intro);

  auto* rows_widget = new QWidget;
  rows_widget->setObjectName(QStringLiteral("missingFontsRows"));
  auto* grid = new QGridLayout(rows_widget);
  // The picker has a fixed width (missing_font_picker_width); the dialog's spare width goes to its
  // column, right of the picker, where the line under it ("Minion Pro (same design, newer
  // release)") can use it. Only a longer line wraps (GitHub issue 774 follow-ups 2 and 3).
  grid->setColumnStretch(kPickerColumn, 1);
  grid->setVerticalSpacing(2);
  // The columns sit edge to edge and two spacer columns hold them apart: exactly
  // kMissingFontColumnGap between the name column and the box's (follow-up 3), and the style's
  // own spacing between the box and the picker, as before.
  auto box_spacing = grid->horizontalSpacing();
  if (box_spacing < 0) {
    box_spacing = rows_widget->style()->layoutSpacing(QSizePolicy::CheckBox, QSizePolicy::ComboBox, Qt::Horizontal,
                                                      nullptr, rows_widget);
  }
  grid->setHorizontalSpacing(0);
  grid->addItem(new QSpacerItem(kMissingFontColumnGap, 0, QSizePolicy::Fixed, QSizePolicy::Minimum), 0, kGapColumn);
  grid->addItem(new QSpacerItem(std::max(0, box_spacing), 0, QSizePolicy::Fixed, QSizePolicy::Minimum), 0,
                kBoxSpacingColumn);
  struct Row {
    const MissingFontEntry* entry;
    QCheckBox* replace;
    FontPickerCombo* picker;
    bool picked_by_hand{false};  // the picker's activated signal: a pick in its list or a typed name
  };
  std::vector<Row> rows;
  // Enabled while at least one row is ticked (issue 463 follow-up). Cancel is the way to keep
  // every font; it still saves the "Don't show" box (issue 169 follow-up).
  auto* resolve_button = new QPushButton(QObject::tr("Resolve Fonts"), &dialog);
  resolve_button->setObjectName(QStringLiteral("missingFontsResolveButton"));
  const auto sync_resolve_button = [&rows, resolve_button] {
    resolve_button->setEnabled(std::ranges::any_of(rows, [](const Row& row) { return row.replace->isChecked(); }));
  };
  for (const auto& entry : fonts) {
    const auto index = static_cast<int>(rows.size());
    // Each row takes two grid rows (its two lines); a divider line fills the grid row between two
    // rows, kept apart from them by its own height since the lines of a row sit close together.
    const auto grid_row = index * 3;
    if (index > 0) {
      auto* divider = new QFrame(rows_widget);
      divider->setObjectName(QStringLiteral("missingFontsRowDivider"));
      divider->setFrameShape(QFrame::HLine);
      divider->setFrameShadow(QFrame::Plain);
      grid->addWidget(divider, grid_row - 1, kNameColumn, 1, kColumnCount, Qt::AlignVCenter);
      grid->setRowMinimumHeight(grid_row - 1, 9);
    }
    // The name in bold, a style in brackets after its family, split as the options bar splits a
    // missing font (GitHub issue 669): "Museo Sans Rounded (500)". One label, so a right-to-left
    // layout keeps the name in reading order. Display only: the entry, its suggestion and the
    // replacement keep the whole name, which the label carries as kMissingFontFullNameProperty.
    const auto parts = split_font_family_and_style(entry.family.trimmed().toStdString());
    const auto style_text = QString::fromStdString(parts.style);
    auto* name = new QLabel(
        style_text.isEmpty() ? entry.family
                             : QStringLiteral("%1 (%2)").arg(QString::fromStdString(parts.family), style_text),
        rows_widget);
    name->setObjectName(QStringLiteral("missingFontName%1").arg(index));
    name->setProperty(kMissingFontFullNameProperty, entry.family);
    name->setTextFormat(Qt::PlainText);
    name->setFont(offset_font(name->font(), 0, true));
    grid->addWidget(name, grid_row, kNameColumn, Qt::AlignVCenter);
    auto* detail = new QLabel(entry.no_glyphs
                                  ? QObject::tr("Installed, but has no glyphs for this text. Used in %n text layer(s).",
                                                nullptr, entry.layer_count)
                                  : QObject::tr("Used in %n text layer(s).", nullptr, entry.layer_count),
                              rows_widget);
    detail->setObjectName(QStringLiteral("missingFontDetail"));
    // One line: wrapped, the name column shrank until the count broke across lines.
    grid->addWidget(detail, grid_row + 1, kNameColumn, Qt::AlignTop);
    // The row's second line on the right (GitHub issue 774 follow-up, the reporter's layout): a
    // label under "Replace with:" and the font it names under the picker, so both columns hold two
    // lines. The text wraps inside the picker's column instead of widening the dialog.
    // A font chosen for this missing font before (GitHub issue 692) is where the picker starts, and
    // the line says so in place of the suggestion. That holds for a symbol font too: the pick was
    // made by hand, so the row starts ticked on it.
    const bool no_symbol_match =
        entry.suggestion == MissingFontSuggestion::no_symbol_match && !entry.chosen_before;
    QString note_label;
    QString note_text;
    QString note_name;
    if (entry.chosen_before && !entry.suggested.isEmpty()) {
      //: Missing Fonts dialog, under "Replace with:"; the font the user picked for this missing font earlier follows under the font list.
      note_label = QObject::tr("Chosen before:");
      note_text = entry.suggested;
      note_name = QStringLiteral("missingFontChosenBefore%1");
    } else if (no_symbol_match) {
      //: Missing Fonts dialog, under "Replace with:", for a symbol font such as Wingdings; the reason follows under the font list.
      note_label = QObject::tr("Symbol font:");
      //: Missing Fonts dialog, under the font list of a symbol font's row (after "Symbol font:").
      note_text = QObject::tr("No installed font has the same symbols");
      note_name = QStringLiteral("missingFontNoSymbolMatch%1");
    } else if (!entry.suggested.isEmpty()) {
      // A substitute from the built-in table or a same-type default (issue 463) says how close it
      // is, with the reason the picker's Suggested section gives it; the picker starts on it.
      const auto reason = candidate_reason(MissingFontCandidate{entry.suggested, entry.suggestion, entry.font_type});
      if (suggested_by_font_match(entry) && !reason.isEmpty()) {
        //: Missing Fonts dialog, under "Replace with:": FontMatch, Patchy's list of font names and the free fonts that look like them, names the font under the font list.
        note_label = QObject::tr("FontMatch:");
        note_text = QObject::tr("%1 (%2)", "suggested font and reason").arg(entry.suggested, reason);
        note_name = QStringLiteral("missingFontSuggestion%1");
      } else if (entry.font_match != FontMatchStatus::none) {
        note_label = QObject::tr("FontMatch:");
        note_text = font_match_status_text(entry);
        note_name = QStringLiteral("missingFontMatchStatus%1");
      } else if (!reason.isEmpty()) {
        //: Missing Fonts dialog, under "Replace with:"; the suggested font and why follow under the font list.
        note_label = QObject::tr("Suggested:");
        //: Missing Fonts dialog, under the font list after "Suggested:". %1 is the suggested font, %2 why it is suggested ("similar design", "same character widths").
        note_text = QObject::tr("%1 (%2)", "suggested font and reason").arg(entry.suggested, reason);
        note_name = QStringLiteral("missingFontSuggestion%1");
      }
    }

    // Ticked by default (issue 463 follow-up, Seth): Resolve Fonts replaces every listed font with
    // the picker's choice (the font chosen before, else the suggested stand-in, else the face
    // drawing the text now). Unticking
    // a row, or Cancel, keeps the file naming the font, so a machine that has it shows the original.
    // A symbol font with no copy installed starts unticked: the user may still pick one by hand.
    auto* replace = new QCheckBox(QObject::tr("Replace with:"), rows_widget);
    replace->setObjectName(QStringLiteral("missingFontReplaceCheck%1").arg(index));
    replace->setChecked(!no_symbol_match);
    grid->addWidget(replace, grid_row, kBoxColumn, Qt::AlignVCenter);
    auto* picker = new FontPickerCombo(rows_widget);
    picker->setObjectName(QStringLiteral("missingFontReplacementCombo%1").arg(index));
    // A fixed width that holds the longest family name (follow-up 3); a longer one shows from its
    // start, with the whole name in the field's tooltip. The open list is not limited by it.
    picker->ensurePolished();
    if (picker->lineEdit() != nullptr) {
      picker->lineEdit()->ensurePolished();
    }
    const auto picker_width = missing_font_picker_width(*picker);
    picker->setFixedWidth(picker_width);
    picker->set_extra_sections(picker_sections(entry));
    if (!entry.suggested.isEmpty()) {
      picker->setCurrentFont(QFont(entry.suggested));
    }
    picker->setEnabled(replace->isChecked());
    grid->addWidget(picker, grid_row, kPickerColumn, Qt::AlignLeft | Qt::AlignVCenter);
    if (auto* edit = picker->lineEdit(); edit != nullptr) {
      const auto room = combo_text_room(*picker, picker_width);
      const auto name_tooltip = [edit, room] {
        const auto text = edit->text();
        edit->setToolTip(QFontMetricsF(edit->font()).horizontalAdvance(text) > room ? text : QString());
      };
      QObject::connect(edit, &QLineEdit::textChanged, edit, name_tooltip);
      name_tooltip();
    }
    if (!note_label.isEmpty()) {
      // The label lines up with the checkbox's text and the font text with the picker's.
      auto* label = new QLabel(note_label, rows_widget);
      label->setObjectName(QStringLiteral("missingFontNoteLabel%1").arg(index));
      label->setProperty("patchyMissingFontSuggestion", true);
      label->setTextFormat(Qt::PlainText);
      label->setIndent(checkbox_text_offset(*replace));
      grid->addWidget(label, grid_row + 1, kBoxColumn, Qt::AlignTop);
      auto* text = new QLabel(note_text, rows_widget);
      text->setObjectName(note_name.arg(index));
      text->setProperty("patchyMissingFontSuggestion", true);
      text->setTextFormat(Qt::PlainText);
      text->setWordWrap(true);
      text->setIndent(combo_text_offset(*picker));
      // Its width never counts: it takes the picker's column, at least the picker's width and any
      // spare width right of it, and a longer line wraps.
      text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      grid->addWidget(text, grid_row + 1, kPickerColumn, Qt::AlignTop);
    }
    QObject::connect(replace, &QCheckBox::toggled, picker, &QWidget::setEnabled);
    QObject::connect(replace, &QCheckBox::toggled, &dialog, [&sync_resolve_button](bool) { sync_resolve_button(); });
    // Every pick by hand counts, the font the row started on included (issue 692 follow-up), so
    // Resolve Fonts remembers it; setting the font from code does not emit this.
    QObject::connect(picker, &QComboBox::activated, &dialog, [&rows, index](int) {
      rows[static_cast<std::size_t>(index)].picked_by_hand = true;
    });
    rows.push_back(Row{&entry, replace, picker});
    if (entry.kept.has_value()) {
      if (!entry.kept->picked_by_hand.isEmpty()) {
        picker->setCurrentFont(QFont(entry.kept->picked_by_hand));
        rows.back().picked_by_hand = true;
      }
      replace->setChecked(entry.kept->ticked);
    }
  }

  auto* scroll = new QScrollArea(&dialog);
  scroll->setObjectName(QStringLiteral("missingFontsScroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setWidget(rows_widget);
  // Wide enough for the widest row. The list never scrolls sideways, so a narrower one cut the
  // pickers off at the right. A row's second line on the right wraps inside the picker's column, so
  // it never widens a row (GitHub issue 774 follow-up).
  scroll->setMinimumWidth(rows_widget->minimumSizeHint().width() +
                          (rows.size() > 5U ? scroll->verticalScrollBar()->sizeHint().width() : 0));
  // Up to five rows show without scrolling; a longer list scrolls inside the dialog.
  const auto row_height = std::max(1, rows_widget->sizeHint().height() / std::max<int>(1, static_cast<int>(rows.size())));
  scroll->setMinimumHeight(std::min(rows_widget->sizeHint().height(), row_height * 5) + 4);
  layout->addWidget(scroll, 1);

  bool fonts_added = false;
  if (!download.names.isEmpty() && download.run) {
    auto* offer_row = new QHBoxLayout();
    constexpr qsizetype kNamesShown = 4;
    auto names = download.names.mid(0, kNamesShown).join(QStringLiteral(", "));
    if (download.names.size() > kNamesShown) {
      //: %1 is a list of font names, %2 how many more there are.
      names = QObject::tr("%1 and %2 more", "font names").arg(names).arg(download.names.size() - kNamesShown);
    }
    //: Missing Fonts dialog, beside the Download Fonts button. %1 lists font names: the missing fonts themselves, or free fonts that can stand in for them.
    auto* offer = new QLabel(QObject::tr("Free to download from Google Fonts: %1").arg(names), &dialog);
    offer->setTextFormat(Qt::PlainText);
    offer->setObjectName(QStringLiteral("missingFontsDownloadLabel"));
    offer->setWordWrap(true);
    offer_row->addWidget(offer, 1);
    auto* download_button = new QPushButton(QObject::tr("Download Fonts..."), &dialog);
    download_button->setObjectName(QStringLiteral("missingFontsDownloadButton"));
    download_button->setAutoDefault(false);
    offer_row->addWidget(download_button);
    layout->addLayout(offer_row);
    QObject::connect(download_button, &QPushButton::clicked, &dialog, [&dialog, &download, &fonts_added] {
      if (download.run(&dialog)) {
        // The rows were made for the fonts as they were: the caller opens the dialog again.
        fonts_added = true;
        dialog.reject();
      }
    });
  }

  // The label names the way back itself: a tooltip alone went unseen (issue 169 follow-up).
  auto* dont_show = new QCheckBox(
      QObject::tr("Don't show when opening documents (Preferences > Application turns it back on)"), &dialog);
  dont_show->setObjectName(QStringLiteral("missingFontsDontShowCheck"));
  dont_show->setToolTip(QObject::tr("Type > Resolve Missing Fonts opens this dialog at any time. Preferences can "
                                    "turn it back on for opened documents."));
  dont_show->setChecked(!show_on_open);
  layout->addWidget(dont_show);

  auto* buttons = new QDialogButtonBox(&dialog);
  buttons->addButton(resolve_button, QDialogButtonBox::AcceptRole);
  auto* cancel_button = buttons->addButton(QDialogButtonBox::Cancel);
  cancel_button->setObjectName(QStringLiteral("missingFontsCancelButton"));
  layout->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  resolve_button->setDefault(true);
  sync_resolve_button();

  append_themed_style(dialog, QStringLiteral("QLabel#missingFontDetail, QLabel[patchyMissingFontSuggestion=\"true\"] { "
                                             "color: @text_secondary; }"
                                             "QFrame#missingFontsRowDivider { background: @dlg_divider; color: "
                                             "@dlg_divider; min-height: 1px; max-height: 1px; border: 0; }"));
  dialog.resize(std::max(560, dialog.sizeHint().width()), dialog.sizeHint().height());
  remember_dialog_position(dialog);
  const auto accepted = exec_dialog(dialog) == QDialog::Accepted;
  if (show_on_open_out != nullptr) {
    *show_on_open_out = !dont_show->isChecked();
  }
  if (fonts_added) {
    MissingFontsDialogResult added;
    added.show_on_open = !dont_show->isChecked();
    added.fonts_added = true;
    for (const auto& row : rows) {
      const bool ticked = row.replace->isChecked();
      const bool starts_ticked =
          row.entry->suggestion != MissingFontSuggestion::no_symbol_match || row.entry->chosen_before;
      if (row.picked_by_hand || ticked != starts_ticked) {
        added.kept_rows.insert(text_font_replacement_key(row.entry->family),
                               {ticked, row.picked_by_hand ? row.picker->currentFont().family() : QString()});
      }
    }
    return added;
  }
  if (!accepted) {
    return std::nullopt;
  }
  MissingFontsDialogResult result;
  result.show_on_open = !dont_show->isChecked();
  for (const auto& row : rows) {
    if (!row.replace->isChecked()) {
      continue;
    }
    const auto chosen = row.picker->currentFont().family();
    if (!chosen.trimmed().isEmpty()) {
      const auto key = text_font_replacement_key(row.entry->family);
      result.replacements.insert(key, chosen);
      if (row.picked_by_hand) {
        result.picked_by_hand.insert(key);
      }
    }
  }
  return result;
}

MissingFontEditAnswer run_missing_font_edit_prompt(QWidget* parent, const std::vector<MissingFontEntry>& fonts,
                                                   const QString& text, const QStringList& downloads,
                                                   MissingFontsDialogResult& result) {
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("missingTextFontDialog"));
  dialog.setWindowTitle(QObject::tr("Missing Font"));
  auto* layout = new QVBoxLayout(&dialog);
  layout->setSizeConstraint(QLayout::SetMinimumSize);
  QStringList missing;
  QStringList glyphless;
  for (const auto& font : fonts) {
    (font.no_glyphs ? glyphless : missing) << font.family;
  }
  QStringList sentences;
  if (missing.size() == 1) {
    sentences << QObject::tr("The font \"%1\" is not on this computer.").arg(missing.front());
  } else if (!missing.isEmpty()) {
    sentences << QObject::tr("These fonts are not on this computer: %1.").arg(missing.join(QStringLiteral(", ")));
  }
  if (glyphless.size() == 1) {
    sentences << QObject::tr("The font \"%1\" has no glyphs for this text.").arg(glyphless.front());
  } else if (!glyphless.isEmpty()) {
    sentences << QObject::tr("These fonts have no glyphs for their text: %1.").arg(glyphless.join(QStringLiteral(", ")));
  }
  //: Question before editing text whose font is missing; a font list follows below.
  sentences << QObject::tr("Choose the font to edit this text with.");
  auto* top = new QHBoxLayout();
  top->setSpacing(14);
  auto* icon = new QLabel(&dialog);
  const int icon_size = dialog.style()->pixelMetric(QStyle::PM_MessageBoxIconSize, nullptr, &dialog);
  icon->setPixmap(dialog.style()->standardIcon(QStyle::SP_MessageBoxWarning, nullptr, &dialog).pixmap(icon_size, icon_size));
  top->addWidget(icon, 0, Qt::AlignTop);
  auto* column = new QVBoxLayout();
  top->addLayout(column, 1);
  layout->addLayout(top);
  auto* message = new QLabel(sentences.join(QLatin1Char(' ')), &dialog);
  message->setObjectName(QStringLiteral("missingTextFontMessage"));
  message->setTextFormat(Qt::PlainText);
  message->setWordWrap(true);
  message->setMinimumWidth(ui_text_length(340));
  column->addWidget(message);
  // A few fonts show whole; more scroll, so the buttons stay on a small screen.
  auto* lists = column;
  if (fonts.size() > 4U) {
    auto* scroll = new QScrollArea(&dialog);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setMinimumHeight(ui_text_length(260));
    auto* inside = new QWidget;
    lists = new QVBoxLayout(inside);
    lists->setContentsMargins(0, 0, 6, 0);
    scroll->setWidget(inside);
    column->addWidget(scroll, 1);
  }
  struct Row {
    FontPickerCombo* picker;
    bool by_hand{false};
  };
  std::vector<Row> pickers;
  pickers.reserve(fonts.size());
  for (std::size_t i = 0; i < fonts.size(); ++i) {
    const auto& font = fonts[i];
    if (fonts.size() > 1U) {
      auto* name = new QLabel(font.family, &dialog);
      name->setTextFormat(Qt::PlainText);
      name->setFont(offset_font(name->font(), 0, true));
      lists->addWidget(name);
    }
    auto* picker = new FontPickerCombo(&dialog);
    picker->setObjectName(QStringLiteral("missingTextFontPicker%1").arg(i));
    picker->setAccessibleName(font.family);
    picker->setMinimumWidth(kMissingFontPickerMinimumWidth);
    picker->set_extra_sections(picker_sections(font));
    picker->setCurrentFont(QFont(font.suggested));
    lists->addWidget(picker);
    QString note;
    if (font.chosen_before) {
      note = QObject::tr("Chosen before:") + QLatin1Char(' ') + font.suggested;
    } else if (const auto reason = candidate_reason(MissingFontCandidate{font.suggested, font.suggestion, font.font_type});
               suggested_by_font_match(font) && !reason.isEmpty()) {
      note = QObject::tr("FontMatch:") + QLatin1Char(' ') +
             QObject::tr("%1 (%2)", "suggested font and reason").arg(font.suggested, reason);
    } else if (font.font_match != FontMatchStatus::none) {
      note = QObject::tr("FontMatch:") + QLatin1Char(' ') + font_match_status_text(font);
    } else if (!reason.isEmpty()) {
      note = QObject::tr("Suggested:") + QLatin1Char(' ') +
             QObject::tr("%1 (%2)", "suggested font and reason").arg(font.suggested, reason);
    }
    auto* label = new QLabel(&dialog);
    label->setObjectName(QStringLiteral("missingTextFontNote%1").arg(i));
    label->setProperty("patchyMissingFontSuggestion", true);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    lists->addWidget(label);
    pickers.push_back(Row{picker});
    if (font.kept.has_value() && !font.kept->picked_by_hand.isEmpty()) {
      picker->setCurrentFont(QFont(font.kept->picked_by_hand));
      pickers.back().by_hand = true;
    }
    // Why the list starts where it does; on another font, only that it cannot draw the text.
    const auto show_note = [picker, label, note, start = font.suggested, text] {
      const auto family = picker->row_family();
      QStringList cannot_draw;
      append_missing_text_family(cannot_draw, family, text);
      const auto shown = !cannot_draw.isEmpty() ? QObject::tr("The font \"%1\" has no glyphs for this text.").arg(family)
                         : family.compare(start, Qt::CaseInsensitive) == 0 ? note
                                                                           : QString();
      label->setText(shown);
      label->setVisible(!shown.isEmpty());
    };
    show_note();
    QObject::connect(picker, &QFontComboBox::currentFontChanged, label, show_note);
    QObject::connect(picker, &QComboBox::activated, &dialog, [&pickers, i](int) { pickers[i].by_hand = true; });
  }
  if (!downloads.isEmpty()) {
    auto* offer = new QLabel(downloads.join(QLatin1Char('\n')), &dialog);
    offer->setObjectName(QStringLiteral("missingTextFontDownloadLabel"));
    offer->setTextFormat(Qt::PlainText);
    offer->setWordWrap(true);
    column->addWidget(offer);
  }
  auto* buttons = new QDialogButtonBox(&dialog);
  auto* continue_button = buttons->addButton(QObject::tr("Continue"), QDialogButtonBox::AcceptRole);
  continue_button->setObjectName(QStringLiteral("missingTextFontContinueButton"));
  continue_button->setDefault(true);
  bool download = false;
  if (!downloads.isEmpty()) {
    // One click downloads the offered fonts and goes on with the edit in them (Seth, December 2026):
    // the window shows the progress and licenses and closes itself when every font arrived.
    //: Button of the question before editing text in a missing font: downloads the free fonts offered above and edits the text in them.
    auto* download_button = buttons->addButton(QObject::tr("Download and Use"), QDialogButtonBox::ActionRole);
    download_button->setObjectName(QStringLiteral("missingTextFontDownloadButton"));
    download_button->setAutoDefault(false);
    QObject::connect(download_button, &QPushButton::clicked, &dialog, [&dialog, &download] {
      download = true;
      dialog.accept();
    });
  }
  auto* cancel_button = buttons->addButton(QDialogButtonBox::Cancel);
  cancel_button->setObjectName(QStringLiteral("missingTextFontCancelButton"));
  layout->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  append_themed_style(dialog, QStringLiteral("QLabel[patchyMissingFontSuggestion=\"true\"] { color: @text_secondary; }"));
  mark_dialog_always_centered(dialog);
  // Not on a font list: Enter there would count the font it starts on as picked.
  continue_button->setFocus();
  if (exec_dialog(dialog) != QDialog::Accepted) {
    return MissingFontEditAnswer::cancel;
  }
  if (download) {
    for (std::size_t i = 0; i < fonts.size(); ++i) {
      if (pickers[i].by_hand) {
        result.kept_rows.insert(text_font_replacement_key(fonts[i].family), {true, pickers[i].picker->row_family()});
      }
    }
    return MissingFontEditAnswer::download;
  }
  for (std::size_t i = 0; i < fonts.size(); ++i) {
    const auto key = text_font_replacement_key(fonts[i].family);
    result.replacements.insert(key, pickers[i].picker->row_family());  // never a name that is no font
    if (pickers[i].by_hand) {
      result.picked_by_hand.insert(key);
    }
  }
  return MissingFontEditAnswer::edit;
}

}  // namespace patchy::ui
