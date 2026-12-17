// Where the editable PDF import puts text (GitHub issue 778, round 4; docs/pdf-import-text.md):
// each line on the baseline the file gives it whatever font stands in for a missing one, each word of a line where the file starts it, letters set
// at different heights as one layer with baseline shifts, and the Character panel's Baseline
// shift field that shows and edits such a shift.

#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "import_print_resolution_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_text_runs.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/missing_fonts_dialog.hpp"
#include "ui/qt_paths.hpp"
#include "ui/text_font_service.hpp"
#include "ui_test_access.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFont>
#include <QFontInfo>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QStringList>
#include <QTextCursor>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::ui::MainWindowTestAccess;

// Every text layer whose text is `text`, folders included, bottom to top.
void collect_text_layers(const std::vector<patchy::Layer>& layers, const std::string& text,
                         std::vector<const patchy::Layer*>& found) {
  for (const auto& layer : layers) {
    collect_text_layers(layer.children(), text, found);
    const auto stored = layer.metadata().find(patchy::kLayerMetadataText);
    if (stored != layer.metadata().end() && stored->second == text && patchy::layer_is_text(layer)) {
      found.push_back(&layer);
    }
  }
}

std::vector<const patchy::Layer*> text_layers_named(const std::vector<patchy::Layer>& layers, const std::string& text) {
  std::vector<const patchy::Layer*> found;
  collect_text_layers(layers, text, found);
  return found;
}

const patchy::Layer* text_layer_named(const std::vector<patchy::Layer>& layers, const std::string& text) {
  const auto found = text_layers_named(layers, text);
  return found.empty() ? nullptr : found.front();
}

// A text layer's metadata value, or "" when it has none.
// Only the Windows parts of this file ask for it.
[[maybe_unused]] std::string text_metadata(const patchy::Layer& layer, const char* key) {
  const auto found = layer.metadata().find(key);
  return found == layer.metadata().end() ? std::string() : found->second;
}

// The runs of ink along a text layer's own pixels: [first, last] columns (layer-local) of each
// stretch of columns that hold ink; up to `join` empty columns between two stretches make
// them one.
std::vector<std::pair<int, int>> ink_column_runs(const patchy::Layer& layer, int join) {
  std::vector<std::pair<int, int>> runs;
  const auto image = patchy::ui::qimage_from_pixel_buffer(layer.pixels()).convertToFormat(QImage::Format_ARGB32);
  for (int x = 0; x < image.width(); ++x) {
    bool ink = false;
    for (int y = 0; y < image.height() && !ink; ++y) {
      ink = qAlpha(image.pixel(x, y)) > 40;
    }
    if (!ink) {
      continue;
    }
    if (!runs.empty() && x - runs.back().second <= join + 1) {
      runs.back().second = x;
    } else {
      runs.emplace_back(x, x);
    }
  }
  return runs;
}

// The lowest row (layer-local) with ink in the columns [from, to].
int ink_bottom_row(const patchy::Layer& layer, int from, int to) {
  const auto image = patchy::ui::qimage_from_pixel_buffer(layer.pixels()).convertToFormat(QImage::Format_ARGB32);
  for (int y = image.height() - 1; y >= 0; --y) {
    for (int x = std::max(0, from); x <= std::min(image.width() - 1, to); ++x) {
      if (qAlpha(image.pixel(x, y)) > 110) {
        return y;
      }
    }
  }
  return -1;
}

#if defined(PATCHY_HAVE_QT_PDF)

using namespace patchy::test::ui::import_print_resolution_support;

// Opens `path` through the Import PDF dialog as editable shapes and text at 144 ppi (two
// pixels per point), untrimmed, on a white page.
// `target` is the dialog's Open pages as choice: "documents", "layers" or "artboards".
void import_editable_at_144(patchy::ui::MainWindow& window, const QString& path,
                            const QString& pages_target = QStringLiteral("documents")) {
  // The whole page, whatever an earlier test left ticked; the box is put back afterwards.
  const auto trim_key = QStringLiteral("imports/pdfTrimToContent");
  const auto trim_before = patchy::ui::app_settings().value(trim_key);
  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked, pages_target] {
    auto* dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
    if (dialog == nullptr) {
      return false;
    }
    auto* resolution = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* mode = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* import_button = dialog->findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    auto* target = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    if (resolution == nullptr || mode == nullptr || import_button == nullptr || target == nullptr) {
      return false;
    }
    target->setCurrentIndex(std::max(0, target->findData(pages_target)));
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
    resolution->setCurrentText(QStringLiteral("144"));
    if (auto* paper = dialog->findChild<QCheckBox*>(QStringLiteral("pdfImportWhiteBackgroundCheck"))) {
      paper->setChecked(true);
    }
    if (auto* trim = dialog->findChild<QCheckBox*>(QStringLiteral("pdfImportTrimCheck"))) {
      trim->setChecked(false);
    }
    import_button->click();
    *clicked = true;
    return true;
  };
  drive_modal_dialog(step);
  MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);
  if (trim_before.isValid()) {
    patchy::ui::app_settings().setValue(trim_key, trim_before);
  } else {
    patchy::ui::app_settings().remove(trim_key);
  }
}

// A one-page PDF, 400 x 200 pt, whose text is `content`, in a font named `base_font` that is
// not embedded, with the widths given for the codes from `first_char` on.
QString write_text_pdf(const char* name, const std::string& base_font, int first_char, const std::string& widths,
                       const std::string& content) {
  const auto count = static_cast<int>(std::count(widths.begin(), widths.end(), ' ')) + 1;
  const auto bytes = pdf_from_objects({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 400 200]/Contents 4 0 R/Resources<</Font<</F1 5 0 R>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      "<</Type/Font/Subtype/Type1/BaseFont/" + base_font + "/Encoding/WinAnsiEncoding/FirstChar " +
          std::to_string(first_char) + "/LastChar " + std::to_string(first_char + count - 1) + "/Widths[" + widths +
          "]>>",
  });
  ensure_artifact_dir();
  const auto path = QStringLiteral("test-artifacts/%1").arg(QLatin1String(name));
  QFile::remove(path);
  QFile file(path);
  CHECK(file.open(QIODevice::WriteOnly));
  file.write(bytes);
  return path;
}

// A PDF places text by its baseline. When the font is missing, the text draws in the
// substitute the table names (Helvetica: Arial, Liberation Sans), which is not the face a bare
// QFont of the missing name falls back to, and the two have different ascents. The import took
// the ascent from the fallback, so every line sat too high or too low by the difference. The
// capitals here stand on the baseline, so their ink ends on it whatever font draws them.
void ui_pdf_import_puts_text_on_its_baseline_in_a_substitute_font() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  // A missing font with an installed stand-in; the one whose stand-in differs most from the
  // fallback's ascent shows the most.
  struct Candidate {
    const char* family;
    int h_width;  // the width its "H" has in the real font, thousandths of an em
  };
  const std::array<Candidate, 4> candidates{{{"Palatino", 832}, {"Courier", 600}, {"Times", 722}, {"Helvetica", 722}}};
  std::optional<Candidate> chosen;
  double chosen_difference = -1.0;
  QString chosen_substitute;
  for (const auto& candidate : candidates) {
    const auto family = QString::fromLatin1(candidate.family);
    if (patchy::ui::available_text_family_match(family).has_value()) {
      continue;
    }
    const auto substitutes = patchy::ui::installed_text_font_substitutes(family, QStringLiteral("HHHH"));
    if (substitutes.empty()) {
      continue;
    }
    QFont fallback(family);
    fallback.setPixelSize(100);
    const auto drawn = patchy::ui::render_text_font_for_display_family(family, 100, false, false, 1);
    const double difference = std::abs(QFontMetricsF(fallback).ascent() - QFontMetricsF(drawn).ascent());
    if (difference > chosen_difference) {
      chosen = candidate;
      chosen_difference = difference;
      chosen_substitute = substitutes.front().family;
    }
  }
  if (!chosen.has_value()) {
    patchy::test::skip("no missing font with an installed substitute on this host");
  }
  {
    // For whoever reads the artifact folder: which pair this host tested, and how far apart
    // the two ascents are at 100 px.
    QFile note(QStringLiteral("test-artifacts/ui_pdf_text_baseline_substitute.txt"));
    if (note.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
      note.write(QStringLiteral("%1 drawn as %2; fallback and drawn ascent differ by %3 px at 100 px\n")
                     .arg(QString::fromLatin1(chosen->family), chosen_substitute)
                     .arg(chosen_difference, 0, 'f', 2)
                     .toUtf8());
    }
  }

  // 50 pt at 144 ppi is a 100 px em; the baseline is 80 pt above the page's foot, 240 px
  // down, and the line starts 40 pt (80 px) in.
  const auto path = write_text_pdf("ui_pdf_text_baseline_substitute.pdf", chosen->family, 72,
                                   std::to_string(chosen->h_width), "BT /F1 50 Tf 1 0 0 1 40 80 Tm (HHHH) Tj ET");
  patchy::ui::MainWindow window;
  show_window(window);
  import_editable_at_144(window, path);
  const auto& opened = MainWindowTestAccess::document(window);
  CHECK(opened.width() == 800 && opened.height() == 400);
  const auto* layer = text_layer_named(std::as_const(opened).layers(), "HHHH");
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  CHECK(patchy::ui::qimage_from_document(opened, false).save(QStringLiteral("test-artifacts/ui_pdf_text_baseline_substitute.png")));
  const auto bounds = layer->bounds();
  // The feet of the H stand on the baseline: the last inked row is the one above y = 240.
  const int bottom = bounds.y + bounds.height;
  CHECK(bottom >= 239 && bottom <= 241);
  // The first H starts at the origin plus its side bearing, and is most of an em tall.
  CHECK(bounds.x >= 80 && bounds.x <= 94);
  CHECK(bounds.height >= 55 && bounds.height <= 80);
}

// A PDF places every glyph by the widths of its own font. A substitute has other widths, so
// one x scale for the whole line keeps only its two ends: a line whose words are set apart with
// runs of spaces (a menu bar) had each word land a little further off. The font here says a
// space is a whole em wide, which no real font's is, so "BB" starts 5.2 em along the line; the
// import keeps it there by tracking the spaces, and scales the letters by the letters alone.
void ui_pdf_import_keeps_each_word_where_the_file_starts_it() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  // Codes 32 to 66: the space is 1000, A and B are 600.
  std::string widths = "1000";
  for (int code = 33; code <= 64; ++code) {
    widths += " 0";
  }
  widths += " 600 600";
  // 25 pt at 144 ppi is a 50 px em. The line starts 20 pt (40 px) in.
  const auto path = write_text_pdf("ui_pdf_text_word_starts.pdf", "PatchyNoSuchFontQQ", 32, widths,
                                   "BT /F1 25 Tf 1 0 0 1 20 80 Tm (AA    BB) Tj ET");
  patchy::ui::MainWindow window;
  show_window(window);
  import_editable_at_144(window, path);
  const auto& opened = MainWindowTestAccess::document(window);
  const auto* layer = text_layer_named(std::as_const(opened).layers(), "AA    BB");
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  CHECK(patchy::ui::qimage_from_document(opened, false).save(QStringLiteral("test-artifacts/ui_pdf_text_word_starts.png")));
  // Two words of ink, one layer.
  const auto words = ink_column_runs(*layer, 30);
  CHECK(words.size() == 2);
  if (words.size() != 2) {
    return;
  }
  const double em = 50.0;
  const double first_start = layer->bounds().x + words[0].first;
  const double second_start = layer->bounds().x + words[1].first;
  // Each word starts where the file starts it, give or take a side bearing: "AA" at the
  // line's start, "BB" two letters and four of the file's spaces further (5.2 em = 260 px).
  CHECK(first_start >= 40.0 - 2.0 && first_start <= 40.0 + 0.12 * em);
  CHECK(second_start >= 40.0 + 5.2 * em - 2.0 && second_start <= 40.0 + 5.2 * em + 0.12 * em);
  // The letters are as wide as the file's (1.2 em a word), not stretched to cover the gap.
  const double first_width = words[0].second - words[0].first + 1;
  CHECK(first_width > 1.0 * em && first_width < 1.3 * em);

  // The spaces carry the difference as tracking; the letters carry none.
  const auto runs = patchy::psd::text_style_runs_from_layer(*layer);
  bool spaces_tracked = false;
  for (const auto& run : runs) {
    if (run.start >= 2 && run.start + run.length <= 6) {
      spaces_tracked = spaces_tracked || run.tracking > 300.0;
    } else {
      CHECK(std::abs(run.tracking) < 1e-6);
    }
  }
  CHECK(spaces_tracked);
}

// Lines that follow each other evenly are one layer (GitHub issue 859). The stand-in font for
// this made-up one has other widths and another line height, so the layer's leading has to put
// each line on its own baseline and the tracking each word where the file starts it, line by
// line.
void ui_pdf_import_keeps_paragraph_lines_where_the_file_puts_them() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  // Codes 32 to 66: the space is 1000, A and B are 600.
  std::string widths = "1000";
  for (int code = 33; code <= 64; ++code) {
    widths += " 0";
  }
  widths += " 600 600";
  // 25 pt at 144 ppi is a 50 px em, 31 pt from line to line is 62 px. The lines start 20 pt
  // (40 px) in, on baselines 100, 162 and 224 px down. The file writes the size as 2.5 under a
  // matrix of 10: the layer's own whole-number size must not stretch the letters or the leading.
  const auto path = write_text_pdf("ui_pdf_text_paragraph.pdf", "PatchyNoSuchFontQQ", 32, widths,
                                   "BT /F1 2.5 Tf 10 0 0 10 20 150 Tm (AA BB) Tj 0 -3.1 Td (B    A) Tj 0 -3.1 Td (ABAB A) Tj ET");
  patchy::ui::MainWindow window;
  show_window(window);
  import_editable_at_144(window, path);
  const auto& opened = MainWindowTestAccess::document(window);
  const auto* layer = text_layer_named(std::as_const(opened).layers(), "AA BB\nB    A\nABAB A");
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  CHECK(patchy::ui::qimage_from_document(opened, false).save(QStringLiteral("test-artifacts/ui_pdf_text_paragraph.png")));
  struct Line {
    int baseline;
    double second_word;  // ems from the left edge, letters 0.6 and spaces 1
  };
  const std::array<Line, 3> lines{{{100, 2.2}, {162, 4.6}, {224, 3.4}}};
  const auto image = patchy::ui::qimage_from_pixel_buffer(layer->pixels()).convertToFormat(QImage::Format_ARGB32);
  for (const auto& line : lines) {
    // The ink of one line: capitals only, so it stands on the baseline and ends there.
    const int top = line.baseline - 45 - layer->bounds().y;
    std::vector<std::pair<int, int>> words;
    int feet = -1;
    int head = opened.height();
    for (int x = 0; x < image.width(); ++x) {
      bool ink = false;
      for (int y = std::max(0, top); y < std::min(image.height(), top + 60); ++y) {
        if (qAlpha(image.pixel(x, y)) > 110) {
          ink = true;
          feet = std::max(feet, y + layer->bounds().y + 1);
          head = std::min(head, y + layer->bounds().y);
        }
      }
      if (ink && !words.empty() && x - words.back().second <= 30) {
        words.back().second = x;
      } else if (ink) {
        words.emplace_back(x, x);
      }
    }
    CHECK(feet >= line.baseline - 1 && feet <= line.baseline + 1);
    // Capitals are 0.65 to 0.75 em tall in the fonts that stand in.
    CHECK(feet - head >= 32 && feet - head <= 38);
    CHECK(words.size() == 2);
    if (words.size() == 2) {
      const double first_start = layer->bounds().x + words[0].first;
      const double second_start = layer->bounds().x + words[1].first;
      CHECK(first_start >= 38.0 && first_start <= 46.0);
      CHECK(second_start >= 40.0 + line.second_word * 50.0 - 2.0 && second_start <= 40.0 + line.second_word * 50.0 + 6.0);
    }
  }

  // Photoshop puts the first baseline on the anchor of a saved text layer, so the anchor is the
  // file's own origin. It used to be the top of the layout, and the text jumped up by an ascent
  // when it was edited there.
  const auto psd = QStringLiteral("test-artifacts/ui_pdf_text_paragraph.psd");
  QFile::remove(psd);
  CHECK(MainWindowTestAccess::save_document_to_path(window, psd));
  const auto reopened = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(psd));
  const auto* saved = text_layer_named(reopened.layers(), "AA BB\nB    A\nABAB A");
  CHECK(saved != nullptr);
  if (saved != nullptr) {
    const auto matrix = QString::fromStdString(text_metadata(*saved, patchy::kLayerMetadataPsdTextTransform))
                            .split(QLatin1Char(' '), Qt::SkipEmptyParts);
    CHECK(matrix.size() == 6);
    if (matrix.size() == 6) {
      CHECK(std::abs(matrix[4].toDouble() - 40.0) <= 1.0);
      CHECK(std::abs(matrix[5].toDouble() - 100.0) <= 1.0);
    }
  }
}

// Issue 778, round 4, on the issue's own file, through the Import PDF dialog: the words of the
// menu line start where the file starts them, the capitals of the stamps stand on their
// baselines, NIPPON's letters fit under its clip, and RÉPUBLIQUE is one layer whose letters
// sit at the file's ten heights.
void ui_pdf_local_stamp_text_sits_where_the_file_puts_it_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  ensure_artifact_dir();
  patchy::ui::MainWindow window;
  show_window(window);
  import_editable_at_144(window, QString::fromStdString(fixture_path.string()));
  const auto& opened = MainWindowTestAccess::document(window);
  CHECK(opened.width() == 1584 && opened.height() == 1224);
  const auto& layers = std::as_const(opened).layers();
  CHECK(patchy::ui::qimage_from_document(opened, false).save(QStringLiteral("test-artifacts/ui_pdf_stamp_text_placement.png")));

  // The menu line: one layer, its seven words at the file's starts (page pixels at 144 ppi,
  // from the Td moves of the file), give or take a side bearing of the stand-in font.
  const patchy::Layer* menu = nullptr;
  const auto find_menu = [&menu](auto&& self, const std::vector<patchy::Layer>& all) -> void {
    for (const auto& layer : all) {
      self(self, layer.children());
      const auto text = layer.metadata().find(patchy::kLayerMetadataText);
      if (text != layer.metadata().end() && text->second.rfind("Artistic", 0) == 0 && patchy::layer_is_text(layer)) {
        menu = &layer;
      }
    }
  };
  find_menu(find_menu, layers);
  CHECK(menu != nullptr);
  if (menu != nullptr) {
    // The words are 28 px and more apart; the one space of "Rare Specimens" is about 4 px.
    const auto words = ink_column_runs(*menu, 12);
    std::vector<double> starts;
    for (const auto& word : words) {
      starts.push_back(menu->bounds().x + word.first);
    }
    const std::array<double, 6> expected{240.0, 336.68, 433.34, 542.84, 711.0, 807.18};
    CHECK(starts.size() == expected.size());
    if (starts.size() == expected.size()) {
      for (std::size_t index = 0; index < expected.size(); ++index) {
        CHECK(starts[index] >= expected[index] - 1.5 && starts[index] <= expected[index] + 3.5);
      }
    }
    // On the baseline the file gives it, 400 px down: no letter of the line reaches below it
    // except the descenders of "Rare Specimens" and "Trading" (p, g), so the feet of
    // "Artistic" end on it.
    if (!words.empty()) {
      const int feet = menu->bounds().y + ink_bottom_row(*menu, words[0].first, words[0].second) + 1;
      CHECK(feet >= 399 && feet <= 402);
    }
  }

  // Capitals and digits stand on the baseline: the ink of each of these ends on it.
  struct Standing {
    const char* text;
    double baseline;
  };
  const std::array<Standing, 3> standing{{{"DEUTSCHE BUNDESPOST", 491.61}, {"Wissenschaft", 623.68},
                                          {"e-mail", 954.0}}};
  for (const auto& item : standing) {
    const auto* layer = text_layer_named(layers, item.text);
    CHECK(layer != nullptr);
    if (layer != nullptr) {
      const double bottom = layer->bounds().y + layer->bounds().height;
      CHECK(bottom >= item.baseline - 1.5 && bottom <= item.baseline + 2.5);
    }
  }
  // "e-mail" starts where the file starts it, 493 pt from the page's left (1166 px).
  if (const auto* mail = text_layer_named(layers, "e-mail"); mail != nullptr) {
    CHECK(mail->bounds().x >= 1165 && mail->bounds().x <= 1170);
  }

  // NIPPON on the first stamp is clipped to its form's box, 450.23 to 457.26 pt up the page.
  // Its capitals stand on the baseline at 451.86 pt, so all of their ink is inside the box.
  const patchy::Layer* nippon = nullptr;
  for (const auto* layer : text_layers_named(layers, "NIPPON")) {
    if (layer->blend_mode() == patchy::BlendMode::Overlay) {
      nippon = layer;
    }
  }
  CHECK(nippon != nullptr);
  if (nippon != nullptr) {
    const double top = nippon->bounds().y;
    const double bottom = nippon->bounds().y + nippon->bounds().height;
    CHECK(top >= (702.0 - 457.25928) * 2.0 - 0.5);
    CHECK(bottom <= (702.0 - 450.23291) * 2.0 + 0.5);
    CHECK(bottom >= 500.28 - 1.5 && bottom <= 500.28 + 2.5);
  }

  // RÉPUBLIQUE: one layer for the ten letters, none on its own.
  const auto* republic = text_layer_named(layers, "R\xC3\x89PUBLIQUE");
  CHECK(republic != nullptr);
  CHECK(text_layer_named(layers, "R") == nullptr && text_layer_named(layers, "Q") == nullptr);
  if (republic == nullptr) {
    return;
  }
  // Each letter starts where its own text matrix puts it (page pixels), within a side
  // bearing, and stands at its own height: the ink of each ends on its own baseline (the Q
  // reaches below its).
  const std::array<double, 10> starts{691.63, 705.02, 719.93, 732.43, 746.14, 761.65, 776.06, 786.73, 802.09, 815.5};
  const std::array<double, 10> baselines{507.22, 502.49, 506.83, 507.27, 508.81, 502.48, 505.52, 501.04, 501.81, 503.38};
  const auto letters = ink_column_runs(*republic, 0);
  CHECK(letters.size() == starts.size());
  if (letters.size() == starts.size()) {
    for (std::size_t index = 0; index < starts.size(); ++index) {
      const double start = republic->bounds().x + letters[index].first;
      CHECK(start >= starts[index] - 1.5 && start <= starts[index] + 3.0);
      if (index == 7) {
        continue;  // Q: its tail hangs below the baseline
      }
      const double feet = republic->bounds().y + ink_bottom_row(*republic, letters[index].first, letters[index].second) + 1;
      CHECK(feet >= baselines[index] - 1.5 && feet <= baselines[index] + 2.0);
    }
  }
  const auto runs = patchy::psd::text_style_runs_from_layer(*republic);
  bool shifted = false;
  for (const auto& run : runs) {
    shifted = shifted || std::abs(run.baseline_shift) > 1.0;
  }
  CHECK(shifted);

  // The layer's row in the Layers panel, for the issue's shots.
  MainWindowTestAccess::select_layers(window, {republic->id()}, republic->id());
  QApplication::processEvents();
  process_events_for(200);
  if (auto* dock = window.findChild<QWidget*>(QStringLiteral("layersDock")); dock != nullptr) {
    save_widget_artifact("ui_pdf_stamp_text_placement_layers_panel", *dock);
  }

  // Saved as a PSD, the artifact Photoshop's open check reads (docs/photoshop-com.md): the
  // baseline shifts and the tracking are in its type layers.
  const auto psd = QStringLiteral("test-artifacts/ui_pdf_stamp_text_placement.psd");
  QFile::remove(psd);
  CHECK(MainWindowTestAccess::save_document_to_path(window, psd));
  CHECK(QFile(psd).size() > 0);
}

// A text layer's bold or italic flag.
bool text_flag(const patchy::Layer& layer, const char* key) {
  return text_metadata(layer, key) == "true";
}

// Every text layer, folders included, bottom to top.
void collect_all_text_layers(const std::vector<patchy::Layer>& layers, std::vector<const patchy::Layer*>& found) {
  for (const auto& layer : layers) {
    collect_all_text_layers(layer.children(), found);
    if (patchy::layer_is_text(layer)) {
      found.push_back(&layer);
    }
  }
}

// Monotype's PostScript names, which LibreOffice and Word write for Times New Roman, mark the
// family with "PS" and the face with "MT". The reader took the part before the hyphen as the
// family, "TimesNewRomanPS", which no font is called, so every Bold and Italic line came in
// with a missing font although Times New Roman was installed (GitHub issue 851). Each face now
// names the family "Times New Roman" with its bold and italic flags: not missing where Times New
// Roman is installed, and missing under its real name where it is not.
void ui_pdf_import_names_monotype_faces_by_their_family() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::TimesNewRomanFaces);
  const bool installed = QFontDatabase::families().contains(QStringLiteral("Times New Roman"));
  struct Face {
    const char* base_font;
    bool bold;
    bool italic;
  };
  const std::array<Face, 5> faces{{{"TimesNewRomanPSMT", false, false},
                                   {"TimesNewRomanPS-BoldMT", true, false},
                                   {"TimesNewRomanPS-ItalicMT", false, true},
                                   {"TimesNewRomanPS-BoldItalicMT", true, true},
                                   {"ABCDEF+TimesNewRomanPS-BoldMT", true, false}}};
  patchy::ui::MainWindow window;
  show_window(window);
  int file_number = 0;
  for (const auto& face : faces) {
    // A file of its own each time: opening a path that is already open only shows its tab.
    const auto name = "ui_pdf_monotype_face_" + std::to_string(++file_number) + ".pdf";
    const auto path = write_text_pdf(name.c_str(), face.base_font, 72, "722", "BT /F1 40 Tf 40 80 Td (H) Tj ET");
    import_editable_at_144(window, path);
    const auto* layer = text_layer_named(std::as_const(MainWindowTestAccess::document(window)).layers(), "H");
    CHECK(layer != nullptr);
    if (layer == nullptr) {
      continue;
    }
    CHECK(text_metadata(*layer, patchy::kLayerMetadataTextFont) == "Times New Roman");
    CHECK(text_flag(*layer, patchy::kLayerMetadataTextBold) == face.bold);
    CHECK(text_flag(*layer, patchy::kLayerMetadataTextItalic) == face.italic);
    const auto problems = patchy::ui::text_font_problems_for_layer(*layer);
    if (installed) {
      CHECK(problems.empty());
    } else {
      CHECK(problems.not_installed == QStringList{QStringLiteral("Times New Roman")});
    }
  }
}

// GitHub issue 851's own file: a LibreOffice PDF in the four Times New Roman faces (embedded
// subsets). It opens without the Missing Fonts dialog where Times New Roman is installed, and
// no layer names "TimesNewRomanPS" anywhere. The layer listing, the window and any dialog that
// opens go to test-artifacts/ui_pdf_851_*.
void ui_pdf_local_times_new_roman_faces_are_not_missing_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-851-Times-New-Roman.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::TimesNewRomanFaces);
  const bool installed = QFontDatabase::families().contains(QStringLiteral("Times New Roman"));
  SettingsValueRestorer restorer(QStringLiteral("imports/showMissingFontsDialog"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showMissingFontsDialog"), true);
  ensure_artifact_dir();

  patchy::ui::MainWindow window;
  show_window(window);
  auto dialog_names = std::make_shared<QStringList>();
  auto dialog_seen = std::make_shared<bool>(false);
  auto stop = std::make_shared<bool>(false);
  auto watch = std::make_shared<std::function<bool()>>();
  *watch = [dialog_names, dialog_seen, stop] {
    if (*stop) {
      return true;
    }
    auto* dialog = find_top_level_dialog(QStringLiteral("missingFontsDialog"));
    if (dialog == nullptr || !dialog->isVisible()) {
      return false;
    }
    *dialog_seen = true;
    for (int index = 0; index < 32; ++index) {
      auto* name = dialog->findChild<QLabel*>(QStringLiteral("missingFontName%1").arg(index));
      if (name == nullptr) {
        break;
      }
      dialog_names->push_back(name->property(patchy::ui::kMissingFontFullNameProperty).toString());
    }
    (void)dialog->grab().save(QStringLiteral("test-artifacts/ui_pdf_851_missing_fonts_dialog.png"));
    dialog->reject();
    return true;
  };
  drive_modal_dialog(watch);
  import_editable_at_144(window, QString::fromStdString(fixture_path.string()));
  process_events_for(300);
  *stop = true;
  (void)window.grab().save(QStringLiteral("test-artifacts/ui_pdf_851_window.png"));

  std::vector<const patchy::Layer*> layers;
  collect_all_text_layers(std::as_const(MainWindowTestAccess::document(window)).layers(), layers);
  QFile listing(QStringLiteral("test-artifacts/ui_pdf_851_layers.txt"));
  const bool listing_open = listing.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text);
  CHECK(!layers.empty());
  // The whole listing first: a failed check ends the test.
  int bold_layers = 0;
  int italic_layers = 0;
  QStringList fonts;
  bool any_problem = false;
  for (const auto* layer : layers) {
    const auto font = text_metadata(*layer, patchy::kLayerMetadataTextFont);
    const bool bold = text_flag(*layer, patchy::kLayerMetadataTextBold);
    const bool italic = text_flag(*layer, patchy::kLayerMetadataTextItalic);
    const auto problems = patchy::ui::text_font_problems_for_layer(*layer);
    if (listing_open) {
      listing.write(QStringLiteral("%1 | %2%3%4 | missing: %5\n")
                        .arg(QString::fromStdString(text_metadata(*layer, patchy::kLayerMetadataText)).left(40),
                             QString::fromStdString(font), bold ? QStringLiteral(" bold") : QString(),
                             italic ? QStringLiteral(" italic") : QString(),
                             problems.not_installed.join(QStringLiteral(", ")))
                        .toUtf8());
    }
    fonts.push_back(QString::fromStdString(font));
    any_problem = any_problem || !problems.empty();
    bold_layers += bold ? 1 : 0;
    italic_layers += italic ? 1 : 0;
  }
  listing.close();
  fonts.removeDuplicates();
  CHECK(fonts == QStringList{QStringLiteral("Times New Roman")});
  if (installed) {
    CHECK(!any_problem);
  }
  CHECK(bold_layers > 0 && italic_layers > 0);
  CHECK(!dialog_names->contains(QStringLiteral("TimesNewRomanPS")));
  if (installed) {
    CHECK(!*dialog_seen);
  }
}

// GitHub issue 859's own file: a three-page LibreOffice Writer PDF whose lines end in a text
// object of their own, whose page number follows a change of clip, and whose clips are the page
// and table-like rows. The composite of page 1, the layer listing, the Layers panel and a PSD
// for Photoshop's open check go to test-artifacts/ui_pdf_859_*.
void ui_pdf_local_writer_document_imports_as_paragraphs_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-859-scramble-doc.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::TimesNewRomanFaces);
  ensure_artifact_dir();
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1500, 1700);
  import_editable_at_144(window, QString::fromStdString(fixture_path.string()), QStringLiteral("layers"));
  process_events_for(300);
  const auto& opened = MainWindowTestAccess::document(window);
  CHECK(patchy::ui::qimage_from_document(opened, false).save(QStringLiteral("test-artifacts/ui_pdf_859_page1.png")));

  // Top of the panel first, as the Layers panel lists them.
  QFile listing(QStringLiteral("test-artifacts/ui_pdf_859_layers.txt"));
  CHECK(listing.open(QIODevice::WriteOnly | QIODevice::Truncate));
  const auto list = [&listing](auto&& self, const std::vector<patchy::Layer>& layers, int depth) -> void {
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
      const auto bounds = layer->bounds();
      listing.write(QStringLiteral("%1%2%3\t%4,%5 %6x%7\t%8\n")
                        .arg(QString(depth * 2, QLatin1Char(' ')),
                             QLatin1String(patchy::layer_is_text(*layer) ? "text" : layer->children().empty() ? "layer" : "group"),
                             QLatin1String(layer->vector_mask() != nullptr ? " masked" : ""))
                        .arg(bounds.x)
                        .arg(bounds.y)
                        .arg(bounds.width)
                        .arg(bounds.height)
                        .arg(patchy::layer_is_text(*layer)
                                 ? QString::fromStdString(text_metadata(*layer, patchy::kLayerMetadataText))
                                       .replace(QLatin1Char('\n'), QStringLiteral("\\n"))
                                 : QString::fromStdString(layer->name()))
                        .toUtf8());
      self(self, layer->children(), depth + 1);
    }
  };
  list(list, std::as_const(opened).layers(), 0);
  listing.close();
  if (auto* dock = window.findChild<QWidget*>(QStringLiteral("layersDock")); dock != nullptr) {
    save_widget_artifact("ui_pdf_859_layers_panel", *dock);
  }
  save_widget_artifact("ui_pdf_859_window", window);
  const auto psd = QStringLiteral("test-artifacts/ui_pdf_859.psd");
  QFile::remove(psd);
  CHECK(MainWindowTestAccess::save_document_to_path(window, psd));

  // Page 1: the paper, the footer with its number, and the headings and paragraphs above it.
  const auto& folders = std::as_const(opened).layers();
  CHECK(folders.size() == 3);
  if (folders.size() != 3) {
    return;
  }
  const auto& page = folders.back().children();
  CHECK(page.size() == 15);
  if (page.size() != 15) {
    return;
  }
  int top = opened.height();
  for (std::size_t index = 1; index < page.size(); ++index) {
    CHECK(patchy::layer_is_text(page[index]));
    CHECK(page[index].vector_mask() == nullptr);
    CHECK(page[index].bounds().y < top);  // each stands higher on the page than the one below it
    top = page[index].bounds().y;
  }
  CHECK(text_metadata(page[1], patchy::kLayerMetadataText) == "Page | 1 ");
  CHECK(text_metadata(page[11], patchy::kLayerMetadataText).ends_with("(2007\xE2\x80\x93" "2027)"));
  // The five-line paragraph: baselines 572.15 to 645.75 pt down the page, 1144.3 to 1291.5 px,
  // and the last line's commas hang below it.
  const auto paragraph = text_metadata(page[3], patchy::kLayerMetadataText);
  CHECK(std::count(paragraph.begin(), paragraph.end(), '\n') == 4);
  const auto bounds = page[3].bounds();
  CHECK(bounds.x >= 142 && bounds.x <= 146);
  CHECK(bounds.y >= 1119 && bounds.y <= 1125);
  CHECK(bounds.y + bounds.height >= 1295 && bounds.y + bounds.height <= 1301);
}

// Centered and right aligned lines are one layer that hangs from their shared center or right
// edge (the issue 859 follow-up): the font that stands in keeps every line on it, and so does
// Photoshop, whose anchor for such a layer is that point.
void ui_pdf_import_keeps_aligned_lines_on_their_center_and_right_edge() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  // Codes 32 to 66: the space is 1000, A and B are 600.
  std::string widths = "1000";
  for (int code = 33; code <= 64; ++code) {
    widths += " 0";
  }
  widths += " 600 600";
  struct Case {
    const char* name;
    const char* content;
    int justification;
    double anchor;  // pixels
  };
  // 25 pt at 144 ppi is a 50 px em. The lines are 85, 55 and 100 pt wide, on baselines 100, 162
  // and 224 px down: around x = 200 pt (400 px), then up to x = 360 pt (720 px).
  const std::array<Case, 2> cases{{
      {"centered", "BT /F1 25 Tf 157.5 150 Td (AA BB) Tj 15 -31 Td (B A) Tj -22.5 -31 Td (ABAB A) Tj ET", 2, 400.0},
      {"right", "BT /F1 25 Tf 275 150 Td (AA BB) Tj 30 -31 Td (B A) Tj -45 -31 Td (ABAB A) Tj ET", 1, 720.0},
  }};
  for (const auto& wanted : cases) {
    const auto stem = std::string("ui_pdf_text_") + wanted.name;
    const auto path = write_text_pdf((stem + ".pdf").c_str(), "PatchyNoSuchFontQQ", 32, widths, wanted.content);
    patchy::ui::MainWindow window;
    show_window(window);
    import_editable_at_144(window, path);
    const auto& opened = MainWindowTestAccess::document(window);
    const std::string text = "AA BB\nB A\nABAB A";
    const auto* layer = text_layer_named(std::as_const(opened).layers(), text);
    CHECK(layer != nullptr);
    if (layer == nullptr) {
      return;
    }
    CHECK(patchy::ui::qimage_from_document(opened, false)
              .save(QStringLiteral("test-artifacts/%1.png").arg(QString::fromStdString(stem))));
    const auto image = patchy::ui::qimage_from_pixel_buffer(layer->pixels()).convertToFormat(QImage::Format_ARGB32);
    const std::array<std::pair<int, double>, 3> lines{{{100, 170.0}, {162, 110.0}, {224, 200.0}}};
    for (const auto& [baseline, width] : lines) {
      const int top = baseline - 45 - layer->bounds().y;
      int left = image.width();
      int right = -1;
      int feet = -1;
      for (int y = std::max(0, top); y < std::min(image.height(), top + 60); ++y) {
        for (int x = 0; x < image.width(); ++x) {
          if (qAlpha(image.pixel(x, y)) > 110) {
            left = std::min(left, x);
            right = std::max(right, x + 1);
            feet = std::max(feet, y + 1);
          }
        }
      }
      CHECK(right > left);
      const double start = layer->bounds().x + left;
      const double end = layer->bounds().x + right;
      std::cout << "[INFO] " << wanted.name << " baseline " << baseline << " ink " << start << " to " << end << '\n';
      CHECK(feet + layer->bounds().y >= baseline - 1 && feet + layer->bounds().y <= baseline + 1);
      // The ink stops a side bearing short of the line's ends.
      const double line_start = wanted.justification == 2 ? wanted.anchor - width / 2.0 : wanted.anchor - width;
      CHECK(start >= line_start - 3.0 && start <= line_start + 8.0);
      CHECK(end <= line_start + width + 3.0 && end >= line_start + width - 8.0);
    }

    const auto psd = QStringLiteral("test-artifacts/%1.psd").arg(QString::fromStdString(stem));
    QFile::remove(psd);
    CHECK(MainWindowTestAccess::save_document_to_path(window, psd));
    const auto reopened = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(psd));
    const auto* saved = text_layer_named(reopened.layers(), text);
    CHECK(saved != nullptr);
    if (saved != nullptr) {
      const auto matrix = QString::fromStdString(text_metadata(*saved, patchy::kLayerMetadataPsdTextTransform))
                              .split(QLatin1Char(' '), Qt::SkipEmptyParts);
      CHECK(matrix.size() == 6);
      if (matrix.size() == 6) {
        CHECK(std::abs(matrix[4].toDouble() - wanted.anchor) <= 1.5);
        CHECK(std::abs(matrix[5].toDouble() - 100.0) <= 1.0);
      }
      const auto paragraphs = patchy::psd::text_paragraph_runs_from_layer(*saved);
      CHECK(paragraphs.size() == 3);
      for (const auto& paragraph : paragraphs) {
        CHECK(paragraph.justification == wanted.justification);
      }
    }
  }
}

// Word's centered, right aligned, left aligned and justified paragraphs, for the shots and for
// the Photoshop check of the saved PSD.
void ui_pdf_local_word_paragraphs_import_with_their_alignment_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-859-centered-paragraphs.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::TimesNewRomanFaces);
  ensure_artifact_dir();
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1500, 1000);
  import_editable_at_144(window, QString::fromStdString(fixture_path.string()));
  process_events_for(300);
  const auto& opened = MainWindowTestAccess::document(window);
  CHECK(patchy::ui::qimage_from_document(opened, false).save(QStringLiteral("test-artifacts/ui_pdf_859_word_page.png")));
  if (auto* dock = window.findChild<QWidget*>(QStringLiteral("layersDock")); dock != nullptr) {
    save_widget_artifact("ui_pdf_859_word_layers_panel", *dock);
  }
  save_widget_artifact("ui_pdf_859_word_window", window);
  const auto psd = QStringLiteral("test-artifacts/ui_pdf_859_word.psd");
  QFile::remove(psd);
  CHECK(MainWindowTestAccess::save_document_to_path(window, psd));
  std::vector<int> justifications;
  for (const auto& layer : std::as_const(opened).layers()) {
    if (patchy::layer_is_text(layer)) {
      const auto paragraphs = patchy::psd::text_paragraph_runs_from_layer(layer);
      justifications.insert(justifications.begin(), paragraphs.empty() ? 0 : paragraphs.front().justification);
    }
  }
  CHECK(justifications == (std::vector<int>{2, 2, 1, 0, 0, 0}));
}

// Issue 859's follow-up: opening and closing a page folder of that document touches only the
// folder's own rows. The timings are printed for comparison, never checked.
void ui_pdf_local_writer_document_folders_toggle_in_place_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-859-scramble-doc.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::TimesNewRomanFaces);
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1500, 1000);
  import_editable_at_144(window, QString::fromStdString(fixture_path.string()), QStringLiteral("layers"));
  process_events_for(300);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  const auto folder_row = [layer_list](int wanted) -> QListWidgetItem* {
    for (int row = 0; row < layer_list->count(); ++row) {
      if (layer_list->itemWidget(layer_list->item(row)) != nullptr &&
          layer_list->itemWidget(layer_list->item(row))
                  ->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton")) != nullptr &&
          wanted-- == 0) {
        return layer_list->item(row);
      }
    }
    return nullptr;
  };
  // Every folder open first, as in the report.
  for (int folder = 0; folder < 3; ++folder) {
    auto* item = folder_row(folder);
    CHECK(item != nullptr);
    if (!item->data(Qt::UserRole + 3).toBool()) {
      layer_list->itemWidget(item)->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"))->click();
      process_events_for(200);
    }
  }
  const int all_rows = layer_list->count();
  const auto rebuilds = MainWindowTestAccess::layer_list_rebuild_count(window);
  for (int round = 0; round < 3; ++round) {
    for (int folder = 0; folder < 3; ++folder) {
      for (const bool open : {false, true}) {
        const int rows_before = layer_list->count();
        auto* button = layer_list->itemWidget(folder_row(folder))
                           ->findChild<QToolButton*>(QStringLiteral("layerFolderDisclosureButton"));
        QElapsedTimer timer;
        timer.start();
        button->click();
        while (layer_list->count() == rows_before && timer.elapsed() < 5000) {
          QApplication::processEvents();
        }
        const double rows_ms = static_cast<double>(timer.nsecsElapsed()) / 1e6;
        QApplication::processEvents();
        const double shown_ms = static_cast<double>(timer.nsecsElapsed()) / 1e6;
        process_events_for(60);
        std::cout << "[PERF_FOLDER_TOGGLE] folder=" << folder << (open ? " expand" : " collapse")
                  << " rows=" << rows_before << "->" << layer_list->count() << " rows_ms=" << rows_ms
                  << " shown_ms=" << shown_ms << '\n';
      }
    }
  }
  CHECK(layer_list->count() == all_rows);
  CHECK(MainWindowTestAccess::layer_list_rebuild_count(window) == rebuilds);
  // What every toggle cost before: a rebuild of all the rows.
  for (int round = 0; round < 3; ++round) {
    QElapsedTimer timer;
    timer.start();
    MainWindowTestAccess::refresh_layer_ui(window);
    QApplication::processEvents();
    std::cout << "[PERF_FOLDER_TOGGLE] full rebuild rows=" << layer_list->count()
              << " shown_ms=" << static_cast<double>(timer.nsecsElapsed()) / 1e6 << '\n';
  }
}

#endif  // PATCHY_HAVE_QT_PDF

// The Character panel's Baseline shift field (GitHub issue 778): points, positive up. It sets
// the shift of the selected characters of a live session, shows the shift at the caret, and
// with no session edits every character of the selected text layer as one Type step.
void ui_text_character_panel_baseline_shift_raises_the_selection() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  canvas->set_primary_color(QColor(Qt::black));
  const auto click_widget_point = canvas->widget_position_for_document_point(QPoint(60, 120));
  send_mouse(*canvas, QEvent::MouseButtonPress, click_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, click_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  editor->setPlainText(QStringLiteral("HHH HHH"));
  // The first word only.
  {
    auto cursor = editor->textCursor();
    cursor.setPosition(0);
    cursor.setPosition(3, QTextCursor::KeepAnchor);
    editor->setTextCursor(cursor);
  }
  QApplication::processEvents();

  auto* character_button = window.findChild<QPushButton*>(QStringLiteral("textCharacterButton"));
  CHECK(character_button != nullptr);
  if (character_button == nullptr) {
    return;
  }
  // Runs `use` on the open panel's Baseline shift field, then closes the panel.
  const auto with_shift_field = [&window, character_button](std::function<void(QDoubleSpinBox&)> use) {
    QTimer::singleShot(0, guarded([&window, use = std::move(use)] {
      auto* dialog = window.findChild<QDialog*>(QStringLiteral("textCharacterDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* shift = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("textCharacterBaselineShiftSpin"));
      CHECK(shift != nullptr);
      if (shift != nullptr) {
        use(*shift);
        QApplication::processEvents();
      }
      dialog->reject();
    }));
    character_button->click();
    QApplication::processEvents();
  };
  // 12 pt at the startup document's 72 ppi is 12 document px.
  with_shift_field([](QDoubleSpinBox& shift) {
    CHECK(shift.isEnabled());
    CHECK(std::abs(shift.value()) < 0.005);
    save_widget_artifact("issue_778_character_panel_baseline_shift", *shift.window());
    shift.setValue(12.0);
  });
  // The panel left the session alive (no focus-loss commit).
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

  auto& document = MainWindowTestAccess::document(window);
  const auto* committed = text_layer_named(std::as_const(document).layers(), "HHH HHH");
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return;
  }
  const auto id = committed->id();
  const auto shift_at = [&document, id](int index) {
    const auto* layer = std::as_const(document).find_layer(id);
    if (layer == nullptr) {
      return 1e9;
    }
    for (const auto& run : patchy::psd::text_style_runs_from_layer(*layer)) {
      if (index >= run.start && index < run.start + run.length) {
        return run.baseline_shift;
      }
    }
    return 1e9;
  };
  CHECK(std::abs(shift_at(0) - 12.0) < 0.05);
  CHECK(std::abs(shift_at(2) - 12.0) < 0.05);
  CHECK(std::abs(shift_at(4)) < 0.05);
  // Drawn: the first word's feet stand 12 px above the second's.
  const auto raised_by = [&document, id]() {
    const auto* layer = std::as_const(document).find_layer(id);
    // Six letters of ink: the first three are the first word.
    const auto letters = layer == nullptr ? std::vector<std::pair<int, int>>{} : ink_column_runs(*layer, 0);
    if (letters.size() != 6) {
      return -1000;
    }
    return ink_bottom_row(*layer, letters[3].first, letters[5].second) -
           ink_bottom_row(*layer, letters[0].first, letters[2].second);
  };
  CHECK(std::abs(raised_by() - 12) <= 1);

  // With no session the panel shows the selected layer's first character and edits the whole
  // layer: 5 pt on every character, one Type step that Undo takes back.
  document.set_active_layer(id);
  QApplication::processEvents();
  with_shift_field([](QDoubleSpinBox& shift) {
    CHECK(shift.isEnabled());
    CHECK(std::abs(shift.value() - 12.0) < 0.005);
    shift.setValue(5.0);
  });
  CHECK(std::abs(shift_at(0) - 5.0) < 0.05);
  CHECK(std::abs(shift_at(5) - 5.0) < 0.05);
  CHECK(raised_by() == 0);
  MainWindowTestAccess::undo(window);
  QApplication::processEvents();
  CHECK(std::abs(shift_at(0) - 12.0) < 0.05);
  CHECK(std::abs(shift_at(5)) < 0.05);
  CHECK(std::abs(raised_by() - 12) <= 1);

  // Editing again: the field follows the caret's character.
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto* layer = std::as_const(document).find_layer(id);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  const auto reedit_point = canvas->widget_position_for_document_point(
      QPoint(layer->bounds().x + layer->bounds().width / 2, layer->bounds().y + layer->bounds().height - 6));
  send_mouse(*canvas, QEvent::MouseButtonPress, reedit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, reedit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(200);
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  const auto select = [editor](int from, int to) {
    auto cursor = editor->textCursor();
    cursor.setPosition(from);
    cursor.setPosition(to, QTextCursor::KeepAnchor);
    editor->setTextCursor(cursor);
    QApplication::processEvents();
  };
  select(0, 2);
  with_shift_field([](QDoubleSpinBox& shift) { CHECK(std::abs(shift.value() - 12.0) < 0.005); });
  select(5, 7);
  with_shift_field([](QDoubleSpinBox& shift) { CHECK(std::abs(shift.value()) < 0.005); });
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

}  // namespace

std::vector<patchy::test::TestCase> pdf_text_placement_ui_tests() {
  return {
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_import_puts_text_on_its_baseline_in_a_substitute_font",
       ui_pdf_import_puts_text_on_its_baseline_in_a_substitute_font},
      {"ui_pdf_import_keeps_each_word_where_the_file_starts_it",
       ui_pdf_import_keeps_each_word_where_the_file_starts_it},
      {"ui_pdf_import_keeps_paragraph_lines_where_the_file_puts_them",
       ui_pdf_import_keeps_paragraph_lines_where_the_file_puts_them},
      {"ui_pdf_import_keeps_aligned_lines_on_their_center_and_right_edge",
       ui_pdf_import_keeps_aligned_lines_on_their_center_and_right_edge},
      {"ui_pdf_local_stamp_text_sits_where_the_file_puts_it_if_available",
       ui_pdf_local_stamp_text_sits_where_the_file_puts_it_if_available},
      {"ui_pdf_import_names_monotype_faces_by_their_family", ui_pdf_import_names_monotype_faces_by_their_family},
      {"ui_pdf_local_times_new_roman_faces_are_not_missing_if_available",
       ui_pdf_local_times_new_roman_faces_are_not_missing_if_available},
      {"ui_pdf_local_writer_document_imports_as_paragraphs_if_available",
       ui_pdf_local_writer_document_imports_as_paragraphs_if_available},
      {"ui_pdf_local_word_paragraphs_import_with_their_alignment_if_available",
       ui_pdf_local_word_paragraphs_import_with_their_alignment_if_available},
      {"ui_pdf_local_writer_document_folders_toggle_in_place_if_available",
       ui_pdf_local_writer_document_folders_toggle_in_place_if_available},
#endif
      {"ui_text_character_panel_baseline_shift_raises_the_selection",
       ui_text_character_panel_baseline_shift_raises_the_selection},
  };
}
