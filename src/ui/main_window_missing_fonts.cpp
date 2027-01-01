// Type > Resolve Missing Fonts (GitHub issue 169), Replace All Missing Fonts and Update All Text
// Layers (issue 686), and the text-session state the layer panel and the options bar read about
// missing fonts (issues 178 and 180). See docs/font-resolution-missing-fonts.md, "Missing fonts".
#include "core/font_substitutes.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_area.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/document_order_list.hpp"
#include "ui/font_picker.hpp"
#include "ui/font_replacement_memory.hpp"
#include "ui/main_window.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/missing_fonts_dialog.hpp"
#include "ui/open_font_download.hpp"
#include "ui/open_font_download_dialog.hpp"
#include "ui/user_fonts.hpp"
#include "ui/script_engine.hpp"
#include "ui/text_font_service.hpp"

#include <QApplication>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QStatusBar>
#include <QTextEdit>

#include <algorithm>
#include <functional>
#include <iterator>
#include <utility>
#include <vector>

namespace patchy::ui {
namespace {

// Persisted settings keys (never rename): whether an interactive open shows the dialog, and
// whether a Free Transform of type with a missing font asks first (no UI; the UI test suite
// turns it off so fixtures whose fonts a test host lacks do not block on the prompt).
constexpr auto kShowMissingFontsDialogKey = "imports/showMissingFontsDialog";
constexpr auto kWarnMissingFontsOnTransformKey = "text/warnMissingFontsOnTransform";

struct DocumentMissingFont {
  QString family;
  bool no_glyphs{false};
  std::vector<LayerId> layers;
  QString first_text;  // the first layer's text, to ask which installed face draws it
};

// Every family the document's text layers name but cannot draw, in layer-stack order, hidden
// layers and layers inside groups included. The resolve pass visits the layers in this order; the
// dialog lists the families by name instead (sort_missing_fonts_by_name).
std::vector<DocumentMissingFont> document_missing_fonts(const Document& document) {
  std::vector<DocumentMissingFont> fonts;
  const auto note = [&fonts](const QString& family, bool no_glyphs, const Layer& layer) {
    const auto key = text_font_replacement_key(family);
    auto found = std::ranges::find_if(
        fonts, [&key](const DocumentMissingFont& font) { return text_font_replacement_key(font.family) == key; });
    if (found == fonts.end()) {
      const auto text_value = layer.metadata().find(kLayerMetadataText);
      fonts.push_back(DocumentMissingFont{
          family, no_glyphs, {},
          text_value == layer.metadata().end() ? QString() : QString::fromStdString(text_value->second)});
      found = std::prev(fonts.end());
    }
    if (std::ranges::find(found->layers, layer.id()) == found->layers.end()) {
      found->layers.push_back(layer.id());
    }
  };
  const std::function<void(const std::vector<Layer>&)> visit = [&](const std::vector<Layer>& layers) {
    // Top of the stack first, the order the Layers panel lists them.
    for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
      const auto& layer = *it;
      if (layer_is_text(layer)) {
        const auto problems = text_font_problems_for_layer(layer);
        for (const auto& family : problems.not_installed) {
          note(family, false, layer);
        }
        for (const auto& family : problems.no_glyphs) {
          note(family, true, layer);
        }
      }
      if (!layer.children().empty()) {
        visit(layer.children());
      }
    }
  };
  visit(document.layers());
  return fonts;
}

// The order of the dialog's rows (GitHub issue 833): by name, so the faces of one family sit
// together wherever their layers are in the stack. The family part compares first and the style
// after it, the two parts a row shows ("Core Mellow (Regular)" before "Core Mellow Cn", which the
// whole names would put the other way round); case is ignored and digits compare as numbers
// ("Font 2" before "Font 10"). Names the collator calls equal fall back to the stored name, so
// the order never depends on the stack.
void sort_missing_fonts_by_name(std::vector<DocumentMissingFont>& fonts) {
  struct Named {
    QString family;
    QString style;
    DocumentMissingFont font;
  };
  std::vector<Named> named;
  named.reserve(fonts.size());
  for (auto& font : fonts) {
    const auto parts = split_font_family_and_style(font.family.trimmed().toStdString());
    named.push_back(Named{QString::fromStdString(parts.family), QString::fromStdString(parts.style), std::move(font)});
  }
  const auto collator = natural_name_collator();
  std::ranges::sort(named, [&collator](const Named& a, const Named& b) {
    if (const auto by_family = collator.compare(a.family, b.family); by_family != 0) {
      return by_family < 0;
    }
    if (const auto by_style = collator.compare(a.style, b.style); by_style != 0) {
      return by_style < 0;
    }
    return a.font.family < b.font.family;
  });
  fonts.clear();
  for (auto& entry : named) {
    fonts.push_back(std::move(entry.font));
  }
}

// What FontMatch says about a row that starts on neither a stand-in it measured nor a hand-written
// pair (FontMatchStatus): by the font's name alone, like every missing-font suggestion
// (docs/legal-constraints-scanning.md, "Missing fonts and font downloads").
void set_font_match_status(MissingFontEntry& entry, const DocumentMissingFont& font) {
  entry.font_match = FontMatchStatus::none;
  entry.font_match_family.clear();
  const bool pair_or_match = !entry.candidates.empty() && (entry.candidates.front().font_match ||
                                                           entry.candidates.front().kind != MissingFontSuggestion::same_type);
  // The hand-written table answers for the fonts it lists, the download offer included.
  const auto table = find_font_substitutes(font.family.toStdString());
  if (font.no_glyphs || pair_or_match || entry.suggestion == MissingFontSuggestion::no_symbol_match ||
      (table.has_value() && table->entry != nullptr) || text_font_class(font.family) == FontClass::symbol ||
      open_fonts::find_family(font.family) != nullptr) {
    return;
  }
  const auto stand_ins = open_fonts::stand_ins(font.family);
  if (stand_ins.empty()) {
    entry.font_match =
        open_fonts::font_match_knows(font.family) ? FontMatchStatus::no_close_match : FontMatchStatus::unknown;
    return;
  }
  // Stand-ins exist but none is here to draw the text: the closest one to download, where Patchy can.
  if (!open_fonts::downloads_supported()) {
    return;
  }
  for (const auto& stand_in : stand_ins) {
    if (available_text_family_match(stand_in.family).has_value()) {
      return;  // here, but it cannot draw this text: nothing to download for it
    }
    if (const auto* family = open_fonts::find_family(stand_in.family); family != nullptr) {
      entry.font_match = FontMatchStatus::download;
      entry.font_match_family = family->family;
      return;
    }
  }
}

// The dialog's row for one missing family, with the stand-in its picker starts on. Replace All
// Missing Fonts takes the same recommendation without showing the dialog.
MissingFontEntry missing_font_entry(const DocumentMissingFont& font) {
  MissingFontEntry entry{font.family, font.no_glyphs, static_cast<int>(font.layers.size()), {}};
  // The built-in substitute table first (issue 463): metric matches, then newer releases of the
  // same design (issue 774), then look-alikes, then an installed default of the same font type,
  // then the face Qt draws the text in now.
  if (const auto substitutes = installed_text_font_substitutes(font.family, font.first_text); !substitutes.empty()) {
    for (const auto& substitute : substitutes) {
      auto kind = MissingFontSuggestion::lookalike;
      if (substitute.same_type != FontClass::unknown) {
        kind = MissingFontSuggestion::same_type;
      } else if (substitute.match == FontSubstituteMatch::metric) {
        kind = MissingFontSuggestion::metric;
      } else if (substitute.match == FontSubstituteMatch::newer_release) {
        kind = MissingFontSuggestion::newer_release;
      }
      entry.candidates.push_back(MissingFontCandidate{substitute.family, kind, substitute.same_type, substitute.font_match});
    }
    const auto& best = entry.candidates.front();
    entry.suggested = best.family;
    entry.font_type = best.font_type;
    entry.suggestion = best.kind;
  } else if (text_font_class(font.family) == FontClass::symbol) {
    // A symbol font with no copy installed (issue 463 follow-up): no text font is offered, since
    // it would turn the pictures into letters. The row starts unticked on the UI font.
    entry.suggestion = MissingFontSuggestion::no_symbol_match;
    entry.font_type = FontClass::symbol;
    entry.suggested = default_text_family();
  } else {
    entry.suggested = substituted_text_family(font.family, font.first_text);
    if (entry.suggested.compare(font.family, Qt::CaseInsensitive) == 0) {
      // Nothing installed draws the text; offer the UI font rather than the missing name.
      entry.suggested = default_text_family();
    }
  }
  entry.recommended = entry.suggested;
  set_font_match_status(entry, font);
  // The replacements chosen for this font before (issue 692). The row's picker lists the ones still
  // installed, and the row starts on the one chosen last that is installed and draws the text; an
  // older pick answers when that one cannot, and the built-in recommendation when none can.
  for (const auto& pick : remembered_font_replacements_by_count(font.family)) {
    if (const auto installed = available_text_family_match(pick.family);
        installed.has_value() && !entry.chosen_before_families.contains(*installed)) {
      entry.chosen_before_families.push_back(*installed);
    }
  }
  for (const auto& pick : remembered_font_replacements(font.family)) {
    const auto installed = available_text_family_match(pick.family);
    if (!installed.has_value()) {
      continue;
    }
    QStringList cannot_draw;
    append_missing_text_family(cannot_draw, *installed, font.first_text);
    if (cannot_draw.isEmpty()) {
      entry.suggested = *installed;
      entry.chosen_before = true;
      break;
    }
  }
  return entry;
}

// The open fonts to offer for the document's missing fonts (docs/open-fonts.md): the font itself
// when the list has it, else the first font of the hand-written substitute table the list has, else
// the closest measured stand-in; nothing when one as close is installed already. By name only: the document's text,
// layout and pixels are never looked at (docs/legal-constraints-scanning.md, "Missing fonts and font
// downloads").
std::vector<OpenFontOffer> open_font_offers(const std::vector<DocumentMissingFont>& fonts) {
  std::vector<OpenFontOffer> offers;
  if (!open_fonts::downloads_supported()) {
    return offers;
  }
  const auto add = [&offers](const open_fonts::CatalogFamily& family, const QString& reason) {
    if (std::ranges::none_of(offers, [&](const OpenFontOffer& offer) { return offer.family.family == family.family; })) {
      offers.push_back(OpenFontOffer{family, reason});
    }
  };
  for (const auto& font : fonts) {
    if (font.no_glyphs) {
      continue;  // installed: another copy would draw no more of the text
    }
    if (const auto* family = open_fonts::find_family(font.family); family != nullptr) {
      if (!available_text_family_match(family->family).has_value() &&
          user_fonts::open_font_listed_family(family->folder).isEmpty()) {
        //: Download Fonts window, under a font's name: it is the missing font itself.
        add(*family, QObject::tr("Used in this document"));
      }
      continue;
    }
    if (text_font_class(font.family) == FontClass::symbol) {
      continue;  // a text font would turn its pictures into letters
    }
    const auto substitutes = find_font_substitutes(font.family.toStdString());
    bool settled = false;
    for (const auto match :
         {FontSubstituteMatch::metric, FontSubstituteMatch::newer_release, FontSubstituteMatch::lookalike}) {
      if (settled || !substitutes.has_value() || substitutes->entry == nullptr) {
        break;
      }
      for (const auto& candidate : substitutes->entry->candidates) {
        if (candidate.match != match) {
          continue;
        }
        const auto name = QString::fromUtf8(candidate.family.data(), static_cast<qsizetype>(candidate.family.size()));
        if (available_text_family_match(name).has_value()) {
          settled = true;  // as close a stand-in is here already
          break;
        }
        if (const auto* family = open_fonts::find_family(name); family != nullptr) {
          add(*family, match == FontSubstituteMatch::metric
                           //: Download Fonts window, under a font's name. %1 is the missing font the download can stand in for.
                           ? QObject::tr("Stands in for %1 (same character widths)").arg(font.family)
                           //: Download Fonts window, under a font's name. %1 is the missing font the download can stand in for.
                           : QObject::tr("Stands in for %1 (similar design)").arg(font.family));
          settled = true;
          break;
        }
      }
    }
    // Else the open font measured as looking most like it, unless one of those is here already.
    const auto measured = settled ? std::vector<open_fonts::StandIn>{} : open_fonts::stand_ins(font.family);
    const bool have_one = std::ranges::any_of(measured, [](const open_fonts::StandIn& stand_in) {
      return available_text_family_match(stand_in.family).has_value();
    });
    if (!have_one) {
      for (const auto& stand_in : measured) {
        if (const auto* family = open_fonts::find_family(stand_in.family); family != nullptr) {
          add(*family, QObject::tr("Stands in for %1 (similar design)").arg(font.family));
          break;
        }
      }
    }
  }
  return offers;
}

// Which of `offers` was made for this font: what its own offer would be.
std::vector<OpenFontOffer> open_font_offers_before(const DocumentMissingFont& font,
                                                   const std::vector<OpenFontOffer>& offers) {
  std::vector<OpenFontOffer> own;
  if (const auto* family = open_fonts::find_family(font.family); family != nullptr) {
    return own;  // the font itself: no stand-in
  }
  for (const auto& offer : offers) {
    const auto substitutes = find_font_substitutes(font.family.toStdString());
    const bool table = substitutes.has_value() && substitutes->entry != nullptr &&
                       std::ranges::any_of(substitutes->entry->candidates, [&offer](const auto& candidate) {
                         const auto* family = open_fonts::find_family(
                             QString::fromUtf8(candidate.family.data(), static_cast<qsizetype>(candidate.family.size())));
                         return family != nullptr && family->family == offer.family.family;
                       });
    if (table || std::ranges::any_of(open_fonts::stand_ins(font.family), [&offer](const open_fonts::StandIn& stand_in) {
          return stand_in.family == offer.family.family;
        })) {
      own.push_back(offer);
    }
  }
  return own;
}

// Remembers the replacements Resolve Fonts just applied (issue 692): a font picked by hand in the
// row's picker, even the one it started on (issue 692 follow-up), a pick that differs from the
// row's built-in recommendation, any pick for a symbol font nothing is recommended for (its row
// starts unticked), and any pick for a font that already has remembered ones, so going back to
// the recommendation is the new last pick and accepting a remembered font counts once more. An
// untouched recommendation for a font with no history is not a choice and records nothing.
void remember_font_replacements(const std::vector<MissingFontEntry>& entries, const MissingFontsDialogResult& result) {
  for (const auto& entry : entries) {
    const auto key = text_font_replacement_key(entry.family);
    const auto chosen = result.replacements.constFind(key);
    if (chosen == result.replacements.constEnd() || chosen->trimmed().isEmpty()) {
      continue;
    }
    const bool by_hand = result.picked_by_hand.contains(key) ||
                         entry.suggestion == MissingFontSuggestion::no_symbol_match ||
                         chosen->compare(entry.recommended, Qt::CaseInsensitive) != 0;
    if (by_hand || !remembered_font_replacements(entry.family).empty()) {
      record_font_replacement(entry.family, *chosen);
    }
  }
}

}  // namespace

std::optional<LayerId> MainWindow::live_text_session_layer_id() const {
  if (canvas_ == nullptr) {
    return std::nullopt;
  }
  const auto* editor = canvas_->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  if (editor == nullptr || editor->property(kTextEditorFinishedProperty).toBool()) {
    return std::nullopt;
  }
  const auto id = editor->property("patchy.editingLayerId");
  if (!id.isValid()) {
    return std::nullopt;
  }
  return static_cast<LayerId>(id.toULongLong());
}

QString MainWindow::text_options_bar_family() const {
  if (text_font_combo_ == nullptr) {
    return default_text_family();
  }
  const auto family = text_font_combo_->currentFont().family();
  if (available_text_family_match(family).has_value() || available_text_family_style_match(family).has_value()) {
    return family;
  }
  // Mirroring a layer set in a missing family parks the combo on another row while
  // currentFont() keeps the missing name; new type takes that installed row. The closed control
  // shows the missing name (issue 652), so read the row, never the line edit.
  auto* picker = qobject_cast<const FontPickerCombo*>(text_font_combo_);
  const auto shown = (picker != nullptr ? picker->row_family() : text_font_combo_->currentText()).trimmed();
  return shown.isEmpty() ? family : shown;
}

bool MainWindow::automation_is_editing() const {
  const bool script_running = script_engine_host_ != nullptr && script_engine_host_->run_active() &&
                              !script_engine_host_->manual_edit_pause();
  return unattended_automation() || script_running;
}

bool MainWindow::missing_font_questions_allowed() const { return !shutting_down_ && !automation_is_editing(); }

bool MainWindow::confirm_missing_font_transform(const Document& document, const std::vector<LayerId>& ids) {
  // Automation's transforms go ahead exactly as if Continue were pressed.
  if (!missing_font_questions_allowed() ||
      !app_settings().value(QLatin1String(kWarnMissingFontsOnTransformKey), true).toBool()) {
    return true;
  }
  QString single_layer;
  int text_layers = 0;
  QStringList fonts;
  for (const auto id : ids) {
    const auto* layer = document.find_layer(id);
    if (layer == nullptr || !text_transform_keeps_missing_font_pixels(*layer)) {
      continue;
    }
    const auto missing = missing_text_families_for_layer(*layer);
    ++text_layers;
    single_layer = QString::fromStdString(layer->name());
    for (const auto& family : missing) {
      if (!fonts.contains(family, Qt::CaseInsensitive)) {
        fonts.push_back(family);
      }
    }
  }
  if (text_layers == 0) {
    return true;
  }
  QMessageBox dialog(QMessageBox::Warning, QObject::tr("Missing Font"), QString(), QMessageBox::NoButton, this);
  dialog.setObjectName(QStringLiteral("missingFontTransformMessageBox"));
  const auto font_list = fonts.join(QStringLiteral(", "));
  dialog.setText(text_layers == 1
                     ? tr("The following fonts are missing for text layer \"%1\": %2. The existing pixels will be "
                          "transformed instead of re-rendered. Continue?")
                           .arg(single_layer, font_list)
                     : tr("The following fonts are missing for %n text layer(s): %1. The existing pixels will be "
                          "transformed instead of re-rendered. Continue?",
                          nullptr, text_layers)
                           .arg(font_list));
  auto* continue_button = dialog.addButton(QObject::tr("Continue"), QMessageBox::AcceptRole);
  dialog.addButton(QMessageBox::Cancel);
  dialog.setDefaultButton(continue_button);
  exec_dialog(dialog);
  return dialog.clickedButton() == continue_button;
}

void MainWindow::show_resolve_missing_fonts_dialog(bool on_open) {
  if (canvas_ == nullptr || !has_active_document() || preview_dialog_edit_locked()) {
    return;
  }
  auto settings = app_settings();
  const bool show_on_open = settings.value(QLatin1String(kShowMissingFontsDialogKey), true).toBool();
  if (on_open && (unattended_automation() || !show_on_open)) {
    return;
  }
  if (!on_open) {
    finish_active_text_editor();
  }
  std::vector<MissingFontEntry> entries;
  std::optional<MissingFontsDialogResult> result;
  bool show_again = show_on_open;
  for (bool fonts_added = false;;) {
    auto fonts = document_missing_fonts(std::as_const(document()));
    if (fonts.empty()) {
      if (fonts_added) {
        statusBar()->showMessage(tr("All fonts of this document are available now"));
      } else if (!on_open) {
        statusBar()->showMessage(tr("This document has no missing fonts"));
      }
      return;
    }
    sort_missing_fonts_by_name(fonts);
    entries.clear();
    entries.reserve(fonts.size());
    for (const auto& font : fonts) {
      entries.push_back(missing_font_entry(font));
      if (result.has_value()) {
        if (const auto kept = result->kept_rows.constFind(text_font_replacement_key(font.family));
            kept != result->kept_rows.constEnd()) {
          entries.back().kept = *kept;
        }
      }
    }
    const auto offers = open_font_offers(fonts);
    QStringList offered_names;
    for (const auto& offer : offers) {
      offered_names << offer.family.family;
    }
    const MissingFontsDownloadOffer download{
        offered_names,
        [&offers](QWidget* parent) { return run_open_font_download_dialog(parent, offers) > 0; }};
    bool show_on_open_after = show_again;
    result = run_missing_fonts_dialog(this, entries, show_again, &show_on_open_after, download);
    if (show_on_open_after != show_again) {
      settings.setValue(QLatin1String(kShowMissingFontsDialogKey), show_on_open_after);
      show_again = show_on_open_after;
    }
    if (!result.has_value() || !result->fonts_added) {
      break;
    }
    // Fonts arrived: the rows, badges and the options bar follow, and the dialog opens again on
    // what is still missing, now with the new stand-ins suggested.
    fonts_added = true;
    refresh_after_fonts_added();
  }
  if (!result.has_value() || result->replacements.isEmpty()) {
    return;
  }
  remember_font_replacements(entries, *result);
  int skipped_locked = 0;
  const auto changed = resolve_missing_fonts(result->replacements, &skipped_locked);
  auto message = tr("Replaced missing fonts in %n text layer(s)", nullptr, changed);
  if (skipped_locked > 0) {
    message += QLatin1Char(' ') + tr("(%n locked layer(s) kept their fonts)", nullptr, skipped_locked);
  }
  statusBar()->showMessage(message);
}

bool MainWindow::confirm_missing_font_text_edit(const QStringList& missing_fonts, const QStringList& glyphless_fonts,
                                                const QString& text, QHash<QString, QString>& chosen) {
  std::vector<DocumentMissingFont> fonts;
  for (const auto& family : missing_fonts) {
    fonts.push_back(DocumentMissingFont{family, false, {}, text});
  }
  for (const auto& family : glyphless_fonts) {
    fonts.push_back(DocumentMissingFont{family, true, {}, text});
  }
  QHash<QString, MissingFontRowState> kept;  // picked by hand before a download
  QHash<QString, QString> downloaded;        // the family just added for a missing font
  while (!fonts.empty()) {
    std::vector<MissingFontEntry> entries;
    for (const auto& font : fonts) {
      auto entry = missing_font_entry(font);
      const auto key = text_font_replacement_key(font.family);
      if (entry.suggestion == MissingFontSuggestion::no_symbol_match && !entry.chosen_before) {
        entry.suggested = substituted_text_family(font.family, text);
      }
      if (const auto added = downloaded.constFind(key); added != downloaded.constEnd()) {
        entry.suggested = *added;
        entry.chosen_before = false;
        const auto candidate = std::ranges::find(entry.candidates, *added, &MissingFontCandidate::family);
        entry.suggestion =
            candidate != entry.candidates.end() ? candidate->kind : MissingFontSuggestion::lookalike;
      }
      if (const auto pick = kept.constFind(key); pick != kept.constEnd()) {
        entry.kept = *pick;
      }
      entries.push_back(std::move(entry));
    }
    // Offered by name alone, like the Missing Fonts dialog's (docs/legal-constraints-scanning.md,
    // "Missing fonts and font downloads").
    const auto offers = open_font_offers(fonts);
    QStringList offered;
    for (const auto& offer : offers) {
      offered << QObject::tr("Free to download from Google Fonts: %1").arg(offer.family.family) + QLatin1Char('\n') + offer.reason;
    }
    MissingFontsDialogResult result;
    const auto answer = run_missing_font_edit_prompt(this, entries, text, offered, result);
    if (answer == MissingFontEditAnswer::cancel) {
      return false;
    }
    if (answer == MissingFontEditAnswer::edit) {
      for (std::size_t i = 0; i < fonts.size(); ++i) {
        // Left as it was suggested, the edit uses the very face the substitution rules name.
        const auto key = text_font_replacement_key(fonts[i].family);
        if (!result.picked_by_hand.contains(key) && !entries[i].chosen_before && !downloaded.contains(key)) {
          result.replacements.insert(key, substituted_text_family(fonts[i].family, text));
        }
      }
      remember_font_replacements(entries, result);
      chosen = result.replacements;
      return true;
    }
    kept = result.kept_rows;
    // Download and Use: the window starts at once, on the user's click on that button.
    if (run_open_font_download_dialog(this, offers, OpenFontDownloadStart::at_once) > 0) {
      refresh_after_fonts_added();
      for (const auto& font : fonts) {
        for (const auto& offer : open_font_offers_before(font, offers)) {
          if (const auto added = user_fonts::open_font_listed_family(offer.family.folder); !added.isEmpty()) {
            downloaded.insert(text_font_replacement_key(font.family), added);
          }
        }
      }
      // A font that is here now needs no stand-in.
      std::erase_if(fonts, [&text](const DocumentMissingFont& font) {
        QStringList still;
        append_missing_text_family(still, font.family, text);
        return still.isEmpty();
      });
      // Every other font now has its download or the user's own pick: the edit goes on in them
      // without asking again. Otherwise the question comes back with the new fonts suggested.
      const auto answered = [&](const DocumentMissingFont& font) {
        const auto key = text_font_replacement_key(font.family);
        return downloaded.contains(key) || (kept.contains(key) && !kept.value(key).picked_by_hand.isEmpty());
      };
      if (std::ranges::all_of(fonts, answered)) {
        MissingFontsDialogResult used;
        std::vector<MissingFontEntry> now;
        for (const auto& font : fonts) {
          const auto key = text_font_replacement_key(font.family);
          now.push_back(missing_font_entry(font));
          if (const auto pick = kept.constFind(key); pick != kept.constEnd() && !pick->picked_by_hand.isEmpty()) {
            used.replacements.insert(key, pick->picked_by_hand);
            used.picked_by_hand.insert(key);
          } else {
            used.replacements.insert(key, downloaded.value(key));
          }
        }
        remember_font_replacements(now, used);
        chosen = used.replacements;
        return true;
      }
    }
  }
  return true;
}

void MainWindow::set_text_pass_fonts(QHash<QString, QString> fonts) {
  text_font_replacements_ = std::move(fonts);
  text_font_replacements_cover_all_ = true;
}

void MainWindow::drop_text_pass_fonts() {
  text_font_replacements_.reset();
  text_font_replacements_cover_all_ = false;
}

bool MainWindow::choose_fonts_for_text_pass(const std::vector<LayerId>& targets) {
  if (!missing_font_questions_allowed()) {
    return true;
  }
  QStringList missing;
  QStringList glyphless;
  QString text;
  const auto note = [](QStringList& list, const QStringList& families) {
    for (const auto& family : families) {
      if (!list.contains(family, Qt::CaseInsensitive)) {
        list.push_back(family);
      }
    }
  };
  for (const auto id : targets) {
    const auto* layer = std::as_const(document()).find_layer(id);
    if (layer == nullptr) {
      continue;
    }
    // Only imported text asks, as an edit of one layer does: Patchy's own is drawn in the
    // substitute already.
    const auto status = layer->metadata().find(kLayerMetadataTextRasterStatus);
    if (status == layer->metadata().end() || status->second != "psd_raster_preview") {
      continue;
    }
    const auto problems = text_font_problems_for_layer(*layer);
    if (problems.empty()) {
      continue;
    }
    note(missing, problems.not_installed);
    note(glyphless, problems.no_glyphs);
    if (const auto found = layer->metadata().find(kLayerMetadataText); text.isEmpty() && found != layer->metadata().end()) {
      text = QString::fromStdString(found->second);
    }
  }
  if (missing.isEmpty() && glyphless.isEmpty()) {
    return true;
  }
  QHash<QString, QString> chosen;
  if (!confirm_missing_font_text_edit(missing, glyphless, text, chosen)) {
    return false;
  }
  set_text_pass_fonts(std::move(chosen));
  return true;
}

int MainWindow::active_document_missing_font_count() const {
  if (!has_active_document()) {
    return 0;
  }
  return static_cast<int>(document_missing_fonts(std::as_const(document())).size());
}

QStringList MainWindow::session_missing_font_keys(std::int64_t session_id) const {
  QStringList keys;
  for (const auto& candidate : sessions_) {
    if (candidate != nullptr && candidate->session_id == session_id) {
      for (const auto& font : document_missing_fonts(std::as_const(candidate->document))) {
        keys << text_font_replacement_key(font.family);
      }
      break;
    }
  }
  return keys;
}

int MainWindow::resolve_missing_fonts(const QHash<QString, QString>& replacements, int* skipped_locked) {
  if (skipped_locked != nullptr) {
    *skipped_locked = 0;
  }
  if (canvas_ == nullptr || !has_active_document() || replacements.isEmpty() || preview_dialog_edit_locked()) {
    return 0;
  }
  finish_active_text_editor();
  std::vector<LayerId> targets;
  for (const auto& font : document_missing_fonts(std::as_const(document()))) {
    if (!replacements.contains(text_font_replacement_key(font.family))) {
      continue;
    }
    for (const auto id : font.layers) {
      if (std::ranges::find(targets, id) == targets.end()) {
        targets.push_back(id);
      }
    }
  }
  // Locked pixels and protected text geometry refuse a session; count them instead.
  std::erase_if(targets, [this, skipped_locked](LayerId id) {
    const auto* layer = std::as_const(document()).find_layer(id);
    const bool refused = layer == nullptr || layer_id_locks_image_pixels(id) || text_geometry_is_protected(*layer);
    if (refused && layer != nullptr && skipped_locked != nullptr) {
      ++*skipped_locked;
    }
    return refused;
  });
  if (targets.empty()) {
    return 0;
  }
  text_font_replacements_ = replacements;
  return commit_text_layers_in_hidden_sessions(targets, tr("Resolve Missing Fonts"));
}

int MainWindow::commit_text_layers_in_hidden_sessions(const std::vector<LayerId>& targets, const QString& undo_label,
                                                      const std::function<bool(QTextEdit&)>& edit,
                                                      bool take_snapshot) {
  if (targets.empty()) {
    drop_text_pass_fonts();
    return 0;
  }
  if (!text_font_replacements_.has_value() && !choose_fonts_for_text_pass(targets)) {
    return -1;
  }
  const auto original_active = document().active_layer_id();
  const auto original_selection = selected_layer_ids();
  // One undo step for the whole pass, taken before any layer changes; every commit below skips
  // its own "Type" snapshot (the apply_text_character_edit pattern).
  if (take_snapshot) {
    push_undo_snapshot(undo_label);
  }
  // The first session below would end a Free Transform in progress (add_text_at). That edit is
  // not one of the pass's own, so it ends here, with its own panel refresh, before the pass
  // starts holding refreshes back.
  if (canvas_->free_transform_active()) {
    canvas_->finish_free_transform();
  }
  applying_text_options_to_layers_ = true;
  text_commit_snapshot_suppressed_ = true;
  // The bar is the user's: with no text layer selected nothing would put its font, style, size
  // and smoothing back, and new text would start in the last layer's (GitHub issue 816). Opening
  // a session also spends the armed Vertical toggle.
  text_sessions_leave_options_bar_ = true;
  const bool vertical_next = text_vertical_next_;
  // Each commit would rebuild the Layers panel, the layer controls and the options bar; the
  // pass refreshes them once at the end instead (GitHub issue 686: the per-commit rebuilds,
  // and the old rows they left for the event loop to delete, made the pass quadratic).
  begin_deferred_panel_refreshes();
  // The layers a session was opened on. Only their rows can differ once the active layer is
  // back: a committed layer's name, thumbnail and font badge, and a session that ended
  // without a commit still asked for its row again.
  std::vector<LayerId> session_layers;
  const auto cleanup = qScopeGuard([this, original_active, original_selection, vertical_next, &session_layers] {
    text_sessions_leave_options_bar_ = false;
    text_vertical_next_ = vertical_next;
    // The active layer goes back BEFORE the one Layers panel refresh, so that refresh draws the
    // rows as they end up. Refreshing first and then again for the restored layer rebuilt a
    // 375-row panel twice, 0.87 s of a 1.0 s Replace All (GitHub issue 804).
    const bool active_restored = original_active.has_value() && document().find_layer(*original_active) != nullptr;
    if (active_restored) {
      document().set_active_layer(*original_active);
    } else {
      // The last session's layer stays active: the rebuild selects its row.
      refresh_layer_list();
    }
    end_deferred_panel_refreshes(false, active_restored ? &session_layers : nullptr);
    drop_text_pass_fonts();
    applying_text_options_to_layers_ = false;
    text_commit_snapshot_suppressed_ = false;
    // A rebuild selects only the active row; rows replaced in place kept the selection. Putting
    // several rows back scrolls the active one into view, and the pass must leave the panel
    // where the user had it.
    if (original_selection.size() > 1U && selected_layer_ids() != original_selection) {
      auto* scroll_bar = layer_list_ != nullptr ? layer_list_->verticalScrollBar() : nullptr;
      const int scroll_value = scroll_bar != nullptr ? scroll_bar->value() : 0;
      select_layers_in_layer_list(original_selection, original_active.value_or(original_selection.front()));
      if (scroll_bar != nullptr) {
        scroll_bar->setValue(std::clamp(scroll_value, scroll_bar->minimum(), scroll_bar->maximum()));
      }
    }
    refresh_layer_controls();
    sync_text_options_from_active_layer();
  });
  int changed = 0;
  for (const auto id : targets) {
    const auto* layer = std::as_const(document()).find_layer(id);
    if (layer == nullptr) {
      continue;
    }
    const auto bounds = layer->bounds();
    document().set_active_layer(id);
    session_layers.push_back(id);
    // A hidden session (no editor shown) re-lays the layer out (in the replacement faces, for
    // Resolve Missing Fonts) and commits through the normal path, so the layer metadata, its
    // raster and the TySh and Txt2 the next save writes are Patchy's own.
    add_text_at(QPoint(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2), {}, false, std::nullopt, id);
    QPointer<QTextEdit> hidden = canvas_->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    if (hidden == nullptr) {
      continue;
    }
    hidden->setObjectName(QString());
    if (edit && !edit(*hidden)) {
      // Nothing to change in this layer after all: it keeps its text and its raster.
      cancel_text_editor(hidden, id);
      continue;
    }
    mark_text_editor_changed(hidden);
    const QPoint origin(hidden->property("patchy.documentTextX").toInt(),
                        hidden->property("patchy.documentTextY").toInt());
    commit_text_editor(hidden, origin, id);
    ++changed;
  }
  return changed;
}

void MainWindow::replace_all_missing_fonts() {
  if (canvas_ == nullptr || !has_active_document() || preview_dialog_edit_locked()) {
    return;
  }
  finish_active_text_editor();
  const auto fonts = document_missing_fonts(std::as_const(document()));
  if (fonts.empty()) {
    statusBar()->showMessage(tr("This document has no missing fonts"));
    return;
  }
  QHash<QString, QString> replacements;
  int kept_symbol_fonts = 0;
  for (const auto& font : fonts) {
    // Reads the remembered replacements (issue 692) and never writes them: only a pick made in the
    // dialog is a choice.
    const auto entry = missing_font_entry(font);
    if (entry.suggestion == MissingFontSuggestion::no_symbol_match && !entry.chosen_before) {
      // The dialog starts this row unticked: a text font would turn the symbols into letters.
      ++kept_symbol_fonts;
      continue;
    }
    // The font chosen in the dialog before; else a recommendation from the substitute table or a
    // same-type default; with none, the standard family new type starts in rather than whatever
    // face Qt falls back to.
    const auto family = !entry.chosen_before && entry.suggestion == MissingFontSuggestion::fallback
                            ? default_text_family()
                            : entry.suggested;
    replacements.insert(text_font_replacement_key(font.family), family);
  }
  int skipped_locked = 0;
  const auto changed = replacements.isEmpty() ? 0 : resolve_missing_fonts(replacements, &skipped_locked);
  auto message = tr("Replaced missing fonts in %n text layer(s)", nullptr, changed);
  if (skipped_locked > 0) {
    message += QLatin1Char(' ') + tr("(%n locked layer(s) kept their fonts)", nullptr, skipped_locked);
  }
  if (kept_symbol_fonts > 0) {
    message += QLatin1Char(' ') +
               tr("(%n symbol font(s) kept: no installed font has the same symbols)", nullptr, kept_symbol_fonts);
  }
  statusBar()->showMessage(message);
}

int MainWindow::update_all_text_layers() {
  if (canvas_ == nullptr || !has_active_document() || preview_dialog_edit_locked()) {
    return 0;
  }
  finish_active_text_editor();
  std::vector<LayerId> targets;
  int text_layers = 0;
  int skipped_locked = 0;
  int skipped_missing = 0;
  const std::function<void(const std::vector<Layer>&)> visit = [&](const std::vector<Layer>& layers) {
    for (const auto& layer : layers) {
      if (layer_is_text(layer)) {
        ++text_layers;
        const auto problems = text_font_problems_for_layer(layer);
        if (layer_id_locks_image_pixels(layer.id()) || text_geometry_is_protected(layer)) {
          ++skipped_locked;
        } else if (!problems.not_installed.isEmpty() || !problems.no_glyphs.isEmpty()) {
          // A session would substitute the font; Replace All Missing Fonts is for that.
          ++skipped_missing;
        } else {
          targets.push_back(layer.id());
        }
      }
      if (!layer.children().empty()) {
        visit(layer.children());
      }
    }
  };
  visit(std::as_const(document()).layers());
  if (text_layers == 0) {
    statusBar()->showMessage(tr("This document has no text layers"));
    return 0;
  }
  const auto changed = std::max(0, commit_text_layers_in_hidden_sessions(targets, tr("Update All Text Layers")));
  auto message = tr("Updated %n text layer(s)", nullptr, changed);
  if (skipped_missing > 0) {
    message += QLatin1Char(' ') + tr("(%n layer(s) with missing fonts skipped)", nullptr, skipped_missing);
  }
  if (skipped_locked > 0) {
    message += QLatin1Char(' ') + tr("(%n locked layer(s) skipped)", nullptr, skipped_locked);
  }
  statusBar()->showMessage(message);
  return changed;
}

}  // namespace patchy::ui
