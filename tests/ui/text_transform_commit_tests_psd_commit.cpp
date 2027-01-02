#include "ui/text_font_service.hpp"
#include <QTextBlock>

#include "ui/canvas_widget.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/font_face_name_index.hpp"
#include "ui/qt_paths.hpp"
#include "ui/text_document.hpp"
#include "core/layer_metadata.hpp"
#include "ui/pattern_library.hpp"
#include "ui/brush_tip_library.hpp"
#include "ui/color_panel.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/script_engine.hpp"
#include "psd/psd_document_io.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "local_psd_fixtures.hpp"
#include "support/path_utils.hpp"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QTemporaryDir>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QTest>
#include <QTextCursor>
#include <QRawFont>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

namespace {

using namespace patchy::test::ui;

// The "vN" header of a text runs list, or 0. Later versions append columns, so a test of a
// v4 column accepts any N >= 4 (a run with a Photoshop language writes v9 since issue 682).
int text_runs_version(const std::string& runs) {
  if (runs.size() < 2 || runs[0] != 'v') {
    return 0;
  }
  int version = 0;
  for (std::size_t i = 1; i < runs.size() && runs[i] >= '0' && runs[i] <= '9'; ++i) {
    version = version * 10 + (runs[i] - '0');
  }
  return version;
}

// Column `index` (0-based, tab-separated) of the first run in a runs list, or "".
std::string first_text_run_column(const std::string& runs, std::size_t index) {
  const auto line_start = runs.find('\n');
  if (line_start == std::string::npos) {
    return {};
  }
  const auto line_end = runs.find('\n', line_start + 1);
  const auto line = runs.substr(line_start + 1, line_end == std::string::npos ? std::string::npos
                                                                               : line_end - line_start - 1);
  std::size_t start = 0;
  for (std::size_t column = 0; column < index; ++column) {
    start = line.find('\t', start);
    if (start == std::string::npos) {
      return {};
    }
    ++start;
  }
  return line.substr(start, line.find('\t', start) - start);
}

void ui_psd_centered_point_text_keeps_center_on_commit() {
  // Regression (reported repro): tlm-main-mockup.psd has one centered point-text layer holding the
  // five menu lines ("Continue Career" ... "Quit") in a font that is not installed.  Editing it
  // (accepting the substitution warning) and applying the edit rendered all five lines flush left
  // and shifted the block, even though the toolbar still showed Center; re-entering the edit then
  // showed doubled/overlapping text because the editor, caret layout, and committed raster each
  // laid the text out differently.
  const auto path = patchy::test::local_psd_fixture_path("tlm-main-mockup.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);

  patchy::Rect text_bounds{};
  patchy::LayerId menu_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_menu =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second.find("Continue Career") != std::string::npos) {
              text_bounds = layer.bounds();
              menu_id = layer.id();
              found = true;
            }
          }
          find_menu(layer.children());
        }
      };
  find_menu(document.layers());
  if (!found) {
    return;  // fixture layout changed; nothing to assert against
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("TLM Centered Menu"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* menu_before = live_document.find_layer(menu_id);
  CHECK(menu_before != nullptr);
  const auto original_visible =
      alpha_pixel_bounds_in_rows(menu_before->pixels(), 0, menu_before->pixels().height());
  CHECK(original_visible.has_value());
  if (!original_visible.has_value()) {
    return;
  }
  const auto original_center_x =
      menu_before->bounds().x + original_visible->left() + original_visible->width() / 2.0;
  const auto original_bands = alpha_row_bands(menu_before->pixels());
  CHECK(original_bands.size() == 5);
  // Deep-copy the imported pixels: an Escape session below must leave them byte-identical.
  const std::vector<std::uint8_t> original_bytes(menu_before->pixels().data().begin(),
                                                 menu_before->pixels().data().end());

  // Session 1: enter the edit (accepting the substitution warning) and immediately Escape.
  // Entering must swap the display to the live substituted-font render right away -- before any
  // keystroke -- and Escape must restore Photoshop's original pixels untouched.
  live_document.set_active_layer(menu_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint click_doc(text_bounds.x + text_bounds.width / 2, text_bounds.y + 12);
  const auto hit_point = canvas->widget_position_for_document_point(click_doc);
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  auto* entry_preview = preview_layer_for_editor(live_document, *editor);
  CHECK(entry_preview != nullptr);
  if (entry_preview != nullptr) {
    const auto entry_visible =
        alpha_pixel_bounds_in_rows(entry_preview->pixels(), 0, entry_preview->pixels().height());
    CHECK(entry_visible.has_value());
    if (entry_visible.has_value()) {
      const auto entry_center_x =
          entry_preview->bounds().x + entry_visible->left() + entry_visible->width() / 2.0;
      CHECK(std::abs(entry_center_x - original_center_x) <= 6.0);
    }
  }
  {
    auto* menu_during = live_document.find_layer(menu_id);
    CHECK(menu_during != nullptr);
    CHECK(menu_during == nullptr || !menu_during->visible());
  }
  save_widget_artifact("ui_tlm_centered_menu_entry_live", *canvas);
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
  process_events_for(100);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  {
    auto* menu_restored = live_document.find_layer(menu_id);
    CHECK(menu_restored != nullptr);
    if (menu_restored == nullptr) {
      return;
    }
    CHECK(menu_restored->visible());
    const std::vector<std::uint8_t> restored_bytes(menu_restored->pixels().data().begin(),
                                                   menu_restored->pixels().data().end());
    CHECK(restored_bytes == original_bytes);
  }

  // Session 2: apply without changing anything (switching tools applies).  The live substituted
  // render the session was showing is kept -- the layer becomes a Patchy raster in place instead
  // of snapping back to Photoshop's pixels.
  live_document.set_active_layer(menu_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(100);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  {
    auto* menu_applied = live_document.find_layer(menu_id);
    CHECK(menu_applied != nullptr);
    if (menu_applied == nullptr) {
      return;
    }
    CHECK(menu_applied->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
    const auto applied_visible =
        alpha_pixel_bounds_in_rows(menu_applied->pixels(), 0, menu_applied->pixels().height());
    CHECK(applied_visible.has_value());
    if (applied_visible.has_value()) {
      const auto applied_center_x =
          menu_applied->bounds().x + applied_visible->left() + applied_visible->width() / 2.0;
      CHECK(std::abs(applied_center_x - original_center_x) <= 6.0);
    }
  }
  save_widget_artifact("ui_tlm_centered_menu_unchanged_apply", *canvas);

  // Session 3: a real edit that gets committed.
  live_document.set_active_layer(menu_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(200);

  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->toPlainText().contains(QStringLiteral("Continue Career")));

  // A real edit hands the session to the live baked preview (the same rasterizer the commit
  // uses); the editor widget's own glyph painting would lay the centered lines out differently.
  auto cursor = editor->textCursor();
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  cursor.insertText(QStringLiteral("!"));
  QApplication::processEvents();
  process_events_for(300);
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  auto* preview = preview_layer_for_editor(live_document, *editor);
  CHECK(preview != nullptr);
  save_widget_artifact("ui_tlm_centered_menu_editing", *canvas);
  if (preview != nullptr) {
    const auto preview_visible = alpha_pixel_bounds_in_rows(preview->pixels(), 0, preview->pixels().height());
    CHECK(preview_visible.has_value());
    if (preview_visible.has_value()) {
      const auto preview_center_x =
          preview->bounds().x + preview_visible->left() + preview_visible->width() / 2.0;
      CHECK(std::abs(preview_center_x - original_center_x) <= 6.0);
    }
  }

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(100);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  save_widget_artifact("ui_tlm_centered_menu_committed", *canvas);

  auto* menu_after = live_document.find_layer(menu_id);
  CHECK(menu_after != nullptr);
  if (menu_after == nullptr) {
    return;
  }
  CHECK(menu_after->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
  CHECK(QString::fromStdString(menu_after->metadata().at(patchy::kLayerMetadataTextParagraphRuns))
            .contains(QStringLiteral("center")));

  const auto bands = alpha_row_bands(menu_after->pixels());
  CHECK(bands.size() == 5);
  if (bands.size() == 5) {
    std::vector<QRect> extents;
    for (const auto& band : bands) {
      const auto extent = alpha_pixel_bounds_in_rows(menu_after->pixels(), band.top, band.bottom);
      CHECK(extent.has_value());
      if (!extent.has_value()) {
        return;
      }
      extents.push_back(*extent);
    }
    // Every line centers on the same axis; the regression rendered them all flush left, which put
    // the short lines' midpoints far left of the long lines'.
    const auto reference_center = extents.front().left() + extents.front().width() / 2.0;
    for (const auto& extent : extents) {
      CHECK(std::abs(extent.left() + extent.width() / 2.0 - reference_center) <= 5.0);
    }
    // Sanity: the lines genuinely differ in width ("Quit" vs "Continue Career!"), so the centering
    // assertion above is meaningful.
    CHECK(extents.back().width() < extents.front().width() - 60);
  }
  const auto committed_visible =
      alpha_pixel_bounds_in_rows(menu_after->pixels(), 0, menu_after->pixels().height());
  CHECK(committed_visible.has_value());
  if (!committed_visible.has_value()) {
    return;
  }
  const auto committed_center_x =
      menu_after->bounds().x + committed_visible->left() + committed_visible->width() / 2.0;
  // The block stays centered where Photoshop drew it (the justification point is the anchor).
  CHECK(std::abs(committed_center_x - original_center_x) <= 6.0);

  // Re-entering the edit must land the live preview on the committed glyphs -- no shift, no
  // doubled text -- and a further text change must keep the block pinned to the same center even
  // though the PSD source metadata was cleared by the first commit.
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto reedit_point = canvas->widget_position_for_document_point(
      QPoint(menu_after->bounds().x + menu_after->bounds().width / 2, menu_after->bounds().y + 12));
  send_mouse(*canvas, QEvent::MouseButtonPress, reedit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, reedit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(300);
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  auto* reedit_preview = preview_layer_for_editor(live_document, *editor);
  CHECK(reedit_preview != nullptr);
  if (reedit_preview != nullptr) {
    const auto reedit_visible =
        alpha_pixel_bounds_in_rows(reedit_preview->pixels(), 0, reedit_preview->pixels().height());
    CHECK(reedit_visible.has_value());
    if (reedit_visible.has_value()) {
      const auto reedit_center_x =
          reedit_preview->bounds().x + reedit_visible->left() + reedit_visible->width() / 2.0;
      CHECK(std::abs(reedit_center_x - committed_center_x) <= 4.0);
    }
  }
  save_widget_artifact("ui_tlm_centered_menu_reedit", *canvas);

  auto reedit_cursor = editor->textCursor();
  reedit_cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(reedit_cursor);
  reedit_cursor.insertText(QStringLiteral("?"));
  QApplication::processEvents();
  process_events_for(300);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(100);

  auto* menu_final = live_document.find_layer(menu_id);
  CHECK(menu_final != nullptr);
  if (menu_final == nullptr) {
    return;
  }
  const auto final_visible = alpha_pixel_bounds_in_rows(menu_final->pixels(), 0, menu_final->pixels().height());
  CHECK(final_visible.has_value());
  if (!final_visible.has_value()) {
    return;
  }
  const auto final_center_x = menu_final->bounds().x + final_visible->left() + final_visible->width() / 2.0;
  CHECK(std::abs(final_center_x - committed_center_x) <= 5.0);
  save_widget_artifact("ui_tlm_centered_menu_recommitted", *canvas);
}

// Fraction of inked pixels whose alpha sits in the anti-aliasing midrange. A crisp render keeps
// solid stroke cores (low fraction); a base-size raster resampled up through a ~4x transform
// turns nearly every pixel into a soft ramp (the blurry-conversion bug).
double mid_alpha_fraction(const patchy::PixelBuffer& pixels) {
  const auto channels = pixels.format().channels;
  if (pixels.empty() || (channels != 1U && channels < 4U)) {
    return 0.0;
  }
  const auto alpha_channel = channels == 1U ? 0U : 3U;
  const auto bytes = pixels.data();
  const auto stride = pixels.stride_bytes();
  std::size_t inked = 0;
  std::size_t mid = 0;
  for (int y = 0; y < pixels.height(); ++y) {
    const auto row_offset = static_cast<std::size_t>(y) * stride;
    for (int x = 0; x < pixels.width(); ++x) {
      const auto offset = row_offset + static_cast<std::size_t>(x) * channels + alpha_channel;
      if (offset >= bytes.size()) {
        continue;
      }
      const auto alpha = bytes[offset];
      if (alpha > 16U) {
        ++inked;
        if (alpha >= 40U && alpha <= 215U) {
          ++mid;
        }
      }
    }
  }
  return inked > 0 ? static_cast<double>(mid) / static_cast<double>(inked) : 0.0;
}

// Shared harness for the Photoshop text-model tests: open a PSD, find the text layer whose
// content contains `needle`, capture the ink row bands of Photoshop's own raster (document
// space), run `commit_cycles` unchanged edit -> apply cycles (the "convert to Patchy text"
// flow, which re-renders with Patchy's engine), and capture the re-rendered bands the same way.
struct PhotoshopTextCommitProbe {
  std::vector<AlphaRowBand> original_bands;
  std::vector<AlphaRowBand> committed_bands;
  std::vector<std::vector<AlphaRowBand>> cycle_bands;  // bands after each commit cycle
  patchy::Rect original_ink;
  patchy::Rect committed_ink;
  double committed_mid_alpha_fraction{0.0};
  int committed_box_width_metadata{0};
  std::optional<patchy::Layer> committed_layer;  // the re-rendered layer, for pixel and PSD checks
  std::optional<patchy::Layer> original_layer;   // Photoshop's stored raster, for column comparisons
};

// `required_family` (optional) is the face the caller's tolerances were measured against: the
// probe returns nullopt, with a note line, before it opens any editing session when this machine
// will not lay the text out with it (see missing_psd_text_face_reason). Stopping BEFORE the
// session also keeps a machine without the face out of the Missing Font prompt, which nothing
// can answer under offscreen. A caller that needs the probe for the whole test skips on nullopt.
// A null `artifact_name` saves no canvas capture. Each step waits for the state the next one
// needs: the editor open with no live preview queued, then the editor gone, the layer holding
// Patchy's raster and the canvas showing it.
std::optional<PhotoshopTextCommitProbe> run_photoshop_text_commit_probe(const std::filesystem::path& path,
                                                                        const char* needle,
                                                                        double zoom,
                                                                        const char* artifact_name,
                                                                        const char* required_family = nullptr,
                                                                        int commit_cycles = 1,
                                                                        bool edit_and_restore = false) {
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_text_layer =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second.find(needle) != std::string::npos) {
              layer_id = layer.id();
              found = true;
            }
          }
          find_text_layer(layer.children());
        }
      };
  find_text_layer(document.layers());
  CHECK(found);
  if (!found) {
    return std::nullopt;
  }
  if (required_family != nullptr) {
    const auto* text_layer = std::as_const(document).find_layer(layer_id);
    CHECK(text_layer != nullptr);
    if (text_layer == nullptr) {
      return std::nullopt;
    }
    if (const auto reason = missing_psd_text_face_reason(*text_layer, QString::fromUtf8(required_family))) {
      std::cout << "  note: probe \"" << needle << "\" not checked: " << *reason << '\n';
      return std::nullopt;
    }
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Photoshop Text Model"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(zoom);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* original = live_document.find_layer(layer_id);
  CHECK(original != nullptr);
  if (original == nullptr) {
    return std::nullopt;
  }
  PhotoshopTextCommitProbe probe;
  probe.original_bands = alpha_row_bands(original->pixels());
  for (auto& band : probe.original_bands) {
    band.top += original->bounds().y;
    band.bottom += original->bounds().y;
  }
  const auto original_visible = alpha_pixel_bounds_in_rows(original->pixels(), 0, original->pixels().height());
  CHECK(original_visible.has_value());
  if (!original_visible.has_value()) {
    return std::nullopt;
  }
  probe.original_ink = patchy::Rect{original->bounds().x + original_visible->left(),
                                    original->bounds().y + original_visible->top(),
                                    original_visible->width(), original_visible->height()};
  probe.original_layer = *original;
  // The open editor, with no live preview waiting on its debounce.
  const auto settle_editor = [canvas] { (void)wait_for_text_editor_settled(*canvas, 2000); };

  for (int cycle = 0; cycle < commit_cycles; ++cycle) {
    auto* live_layer = live_document.find_layer(layer_id);
    CHECK(live_layer != nullptr);
    if (live_layer == nullptr) {
      return std::nullopt;
    }
    const auto bounds_now = live_layer->bounds();
    live_document.set_active_layer(layer_id);
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    // Stay inside short layers: a 12 px heading ends at y + 11, and the widget
    // round trip at a fractional pan can land one row low, which turns the
    // click into a new text layer instead of a re-edit.
    const QPoint click_doc(bounds_now.x + bounds_now.width / 2, bounds_now.y + std::min(12, bounds_now.height / 2));
    const auto hit_point = canvas->widget_position_for_document_point(click_doc);
    accept_missing_psd_text_font_warning_if_present();
    send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    settle_editor();
    auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return std::nullopt;
    }
    // The canvas activates the TOPMOST text layer under the click (Photoshop-style), which may
    // not be the probed layer when text layers overlap -- keep the probes on unoccluded layers.
    CHECK(editor->property("patchy.editingLayerId").toULongLong() == static_cast<qulonglong>(layer_id));
    if (edit_and_restore) {
      // A real edit that ends with the original text: the session is "changed", so the commit
      // takes the edited path rather than the unchanged apply.
      auto cursor = editor->textCursor();
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(QStringLiteral("x"));
      editor->setTextCursor(cursor);
      QApplication::processEvents();
      settle_editor();
      cursor.deletePreviousChar();
      editor->setTextCursor(cursor);
      QApplication::processEvents();
      settle_editor();
    }
    // Applying the unchanged session commits Patchy's own render of the layer (point text shows
    // the live layout from entry; see commit_text_editor).
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    process_events_for(5);
    (void)process_events_until(
        [&] {
          if (canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr ||
              !canvas->render_settled()) {
            return false;
          }
          const auto* layer = std::as_const(live_document).find_layer(layer_id);
          if (layer == nullptr) {
            return false;
          }
          const auto status = layer->metadata().find(patchy::kLayerMetadataTextRasterStatus);
          return status != layer->metadata().end() && status->second == "patchy_raster";
        },
        2000);
    CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
    if (auto* cycled = live_document.find_layer(layer_id); cycled != nullptr) {
      auto bands = alpha_row_bands(cycled->pixels());
      for (auto& band : bands) {
        band.top += cycled->bounds().y;
        band.bottom += cycled->bounds().y;
      }
      probe.cycle_bands.push_back(std::move(bands));
    }
  }

  auto* committed = live_document.find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return std::nullopt;
  }
  CHECK(committed->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
  probe.committed_bands = alpha_row_bands(committed->pixels());
  for (auto& band : probe.committed_bands) {
    band.top += committed->bounds().y;
    band.bottom += committed->bounds().y;
  }
  const auto committed_visible =
      alpha_pixel_bounds_in_rows(committed->pixels(), 0, committed->pixels().height());
  CHECK(committed_visible.has_value());
  if (!committed_visible.has_value()) {
    return std::nullopt;
  }
  probe.committed_ink = patchy::Rect{committed->bounds().x + committed_visible->left(),
                                     committed->bounds().y + committed_visible->top(),
                                     committed_visible->width(), committed_visible->height()};
  probe.committed_mid_alpha_fraction = mid_alpha_fraction(committed->pixels());
  if (const auto width_value = committed->metadata().find(patchy::kLayerMetadataTextBoxWidth);
      width_value != committed->metadata().end()) {
    probe.committed_box_width_metadata = std::atoi(width_value->second.c_str());
  }
  probe.committed_layer = *committed;
  if (artifact_name != nullptr) {
    save_widget_artifact(artifact_name, *canvas);
  }
  return probe;
}

void ui_psd_text_fixed_leading_commit_matches_photoshop_row_bands() {
  // photoshop-text-point-fixed-leading.psd: PS 2026, point text "HHHH\rHHHH\rHHHH", Arial 24pt,
  // fixed leading 40, anchor baseline at y=60. Photoshop renders H-bands ending on the baselines
  // 60/100/140 (the baseline advance IS the leading). Patchy ignored leading entirely (Qt natural
  // spacing ~28px), so the committed block collapsed; with the Photoshop layout model the
  // re-rendered bands must land on Photoshop's, row for row.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-fixed-leading.psd");
  const auto probe = run_photoshop_text_commit_probe(path, "HHHH", 1.0, "ui_psd_text_fixed_leading_commit");
  if (!probe.has_value()) {
    return;
  }
  CHECK(probe->original_bands.size() == 3);
  CHECK(probe->committed_bands.size() == 3);
  if (probe->original_bands.size() != 3 || probe->committed_bands.size() != 3) {
    return;
  }
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK(std::abs(probe->committed_bands[i].bottom - probe->original_bands[i].bottom) <= 2);
    CHECK(std::abs(probe->committed_bands[i].top - probe->original_bands[i].top) <= 2);
  }
  // Baseline advances = the fixed leading (40), not Qt's natural ~29.
  CHECK(std::abs((probe->committed_bands[1].bottom - probe->committed_bands[0].bottom) - 40) <= 1);
  CHECK(std::abs((probe->committed_bands[2].bottom - probe->committed_bands[1].bottom) - 40) <= 1);
}

void ui_psd_text_auto_leading_commit_matches_photoshop_row_bands() {
  // photoshop-text-point-auto-leading.psd: same text but auto leading (1.2 x 24 = 28.8,
  // sub-pixel exact in Photoshop -- baselines 60 / 88.8 / 117.6).
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-auto-leading.psd");
  const auto probe = run_photoshop_text_commit_probe(path, "HHHH", 1.0, "ui_psd_text_auto_leading_commit");
  if (!probe.has_value()) {
    return;
  }
  CHECK(probe->original_bands.size() == 3);
  CHECK(probe->committed_bands.size() == 3);
  if (probe->original_bands.size() != 3 || probe->committed_bands.size() != 3) {
    return;
  }
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK(std::abs(probe->committed_bands[i].bottom - probe->original_bands[i].bottom) <= 2);
  }
}

void ui_psd_text_transformed_commit_keeps_photoshop_leading() {
  // photoshop-text-point-transformed.psd: 24pt auto-leading text free-transformed to 200% x 150%
  // (TySh transform xx=2, yy=1.5; engine values unchanged). Effective em 36px, baseline advance
  // 43.2px. The old average-of-axes scale (1.75) distorted both; the fold must use the vertical
  // scale for sizes/leading and keep the horizontal stretch in the residual matrix.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-transformed.psd");
  const auto probe = run_photoshop_text_commit_probe(path, "HHHH", 1.0, "ui_psd_text_transformed_commit");
  if (!probe.has_value()) {
    return;
  }
  CHECK(probe->original_bands.size() == 3);
  CHECK(probe->committed_bands.size() == 3);
  if (probe->original_bands.size() != 3 || probe->committed_bands.size() != 3) {
    return;
  }
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK(std::abs(probe->committed_bands[i].bottom - probe->original_bands[i].bottom) <= 2);
    // Band height tracks the scaled em (caps ~26px tall), not the raw 24pt (~17px).
    CHECK(std::abs((probe->committed_bands[i].bottom - probe->committed_bands[i].top) -
                   (probe->original_bands[i].bottom - probe->original_bands[i].top)) <= 2);
  }
  // The 200% horizontal stretch survives (ink width ~132px, raw would be ~66).
  CHECK(std::abs(probe->committed_ink.width - probe->original_ink.width) <= 5);
}

void ui_restaurant_menu_dishes_commit_matches_photoshop_bands_if_available() {
  // The reported repro: the CMYK restaurant menu's 'Dishes' point-text layer (alternating
  // default-size names / 7.24564 descriptions, fixed leadings 19.43333/11.1, TySh scale
  // ~4.48). Converting it rendered every line at the same too-small size with collapsed
  // spacing. The fonts (Campanile) are not installed, so glyph shapes substitute -- but the
  // baseline structure must match Photoshop's raster: same line count, same baseline
  // positions within a few pixels, and the alternating 87/50px advance pattern.
  const auto path = patchy::test::local_psd_fixture_path("restaurant-menu-inside.psd");
  patchy::test::skip_unless_exists(path);
  // The description face (Candara-BoldItalic) is a stock Windows font: registering it keeps the
  // description lines' descender ink (italic f, the slashes) comparable against Photoshop's
  // raster. The name face (Campanile) stays unavailable -- name rows compare on baselines.
  // TWO commit cycles: the re-edit path runs without the PSD source metadata (cleared by the
  // first commit) and must neither blur (crisp render, not a base-size resample) nor blow the
  // stored geometry up (the mixed-units box width bug mapped the document width through the
  // transform a second time).
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::Candara);
  const auto probe =
      run_photoshop_text_commit_probe(path, "Braised Leeks", 0.25, "ui_restaurant_menu_dishes_commit",
                                      nullptr, 3);
  if (!probe.has_value()) {
    return;
  }
  std::printf("  dishes bands (orig -> committed):\n");
  for (std::size_t i = 0; i < std::max(probe->original_bands.size(), probe->committed_bands.size()); ++i) {
    const auto orig = i < probe->original_bands.size()
                          ? QStringLiteral("[%1,%2)").arg(probe->original_bands[i].top).arg(probe->original_bands[i].bottom)
                          : QStringLiteral("-");
    const auto committed = i < probe->committed_bands.size()
                               ? QStringLiteral("[%1,%2)").arg(probe->committed_bands[i].top).arg(probe->committed_bands[i].bottom)
                               : QStringLiteral("-");
    std::printf("    %2zu: %s -> %s\n", i, orig.toUtf8().constData(), committed.toUtf8().constData());
  }
  CHECK(probe->original_bands.size() == 12);
  CHECK(probe->committed_bands.size() == probe->original_bands.size());
  if (probe->committed_bands.size() != probe->original_bands.size()) {
    return;
  }
  // macOS substitutes its own font for the missing one, and since #598 it fills that font's
  // glyph outlines, whose ink ends band 3 12 px above Photoshop's (Windows and Linux: 5 px).
#ifdef Q_OS_MACOS
  constexpr int kBottomTolerance = 13;
#else
  constexpr int kBottomTolerance = 10;
#endif
  for (std::size_t i = 0; i < probe->original_bands.size(); ++i) {
    // Band bottoms ride the baselines (leading model); substitute-font descenders and the
    // one-time anchor settle between the conversion (PSD-geometry-aligned placement) and
    // re-edits (pure transform placement) move them a few pixels at most.
    CHECK(std::abs(probe->committed_bands[i].bottom - probe->original_bands[i].bottom) <= kBottomTolerance);
    CHECK(std::abs(probe->committed_bands[i].top - probe->original_bands[i].top) <= 12);
  }
  // Total block height within 2% of Photoshop's 785px (the collapsed-spacing bug halved it).
  const auto original_height = probe->original_bands.back().bottom - probe->original_bands.front().top;
  const auto committed_height = probe->committed_bands.back().bottom - probe->committed_bands.front().top;
  CHECK(std::abs(committed_height - original_height) <= original_height / 50);
  // Repeated edit/apply cycles must not walk or degrade the layer: after the first re-edit's
  // one-time anchor settle, every further cycle reproduces identical band geometry.
  CHECK(probe->cycle_bands.size() >= 3);
  if (probe->cycle_bands.size() >= 3) {
    const auto& second = probe->cycle_bands[probe->cycle_bands.size() - 2];
    const auto& third = probe->cycle_bands.back();
    CHECK(second.size() == third.size());
    if (second.size() == third.size()) {
      for (std::size_t i = 0; i < second.size(); ++i) {
        CHECK(std::abs(third[i].top - second[i].top) <= 1);
        CHECK(std::abs(third[i].bottom - second[i].bottom) <= 1);
      }
    }
  }
  // Crisp through-transform render even with substituted fonts: the resample fallback (glyphs
  // rendered at engine size and scaled up ~4.5x) leaves almost no solid stroke cores.
  std::printf("  dishes committed mid-alpha fraction %.3f, stored box width %d\n",
              probe->committed_mid_alpha_fraction, probe->committed_box_width_metadata);
  CHECK(probe->committed_mid_alpha_fraction <= 0.65);
  // The stored box width lives in the runs' text-local space (ideal width ~140), not document
  // pixels (~630): the mixed-units value made the next session's edit rect several times wider
  // than the text.
  CHECK(probe->committed_box_width_metadata > 0);
  CHECK(probe->committed_box_width_metadata < 300);
}

void ui_psd_text_box_and_tracking_rasterize_match_photoshop() {
  // Rasterize (the metadata renderer, no editor session) against two more COM-authored probes:
  // photoshop-text-box-auto-leading.psd pins the box-text first baseline (box top + OS/2
  // sTypoAscender x size -- Qt's ascent() is usWinAscent and sits the line ~4px lower), and
  // photoshop-text-tracking.psd pins tracking (1/1000 em per glyph gap; the tracked line is
  // ~43px wider than the plain one at 24pt tracking 200).
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  {
    auto document = patchy::psd::DocumentIo::read_file(
        patchy::test::committed_psd_fixture_path("photoshop-text-box-auto-leading.psd"));
    patchy::LayerId text_layer_id = 0;
    std::vector<AlphaRowBand> original_bands;
    for (const auto& layer : document.layers()) {
      if (patchy::layer_is_text(layer)) {
        text_layer_id = layer.id();
        original_bands = alpha_row_bands(layer.pixels());
        for (auto& band : original_bands) {
          band.top += layer.bounds().y;
          band.bottom += layer.bounds().y;
        }
      }
    }
    CHECK(original_bands.size() == 2);

    patchy::ui::MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Box First Baseline"));
    auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
    live_document.set_active_layer(text_layer_id);
    auto* rasterize = window.findChild<QAction*>(QStringLiteral("layerRasterizeAction"));
    CHECK(rasterize != nullptr);
    if (rasterize == nullptr) {
      return;
    }
    rasterize->trigger();
    QApplication::processEvents();
    auto* rasterized = live_document.find_layer(text_layer_id);
    CHECK(rasterized != nullptr);
    if (rasterized == nullptr) {
      return;
    }
    auto committed_bands = alpha_row_bands(rasterized->pixels());
    for (auto& band : committed_bands) {
      band.top += rasterized->bounds().y;
      band.bottom += rasterized->bounds().y;
    }
    CHECK(committed_bands.size() == original_bands.size());
    if (committed_bands.size() == original_bands.size()) {
      for (std::size_t i = 0; i < original_bands.size(); ++i) {
        CHECK(std::abs(committed_bands[i].bottom - original_bands[i].bottom) <= 3);
        CHECK(std::abs(committed_bands[i].top - original_bands[i].top) <= 3);
      }
    }
  }
  {
    auto document = patchy::psd::DocumentIo::read_file(
        patchy::test::committed_psd_fixture_path("photoshop-text-tracking.psd"));
    struct TrackedLayer {
      patchy::LayerId id{0};
      int original_width{0};
    };
    std::vector<TrackedLayer> tracked;
    for (const auto& layer : document.layers()) {
      if (patchy::layer_is_text(layer)) {
        const auto ink = alpha_pixel_bounds_in_rows(layer.pixels(), 0, layer.pixels().height());
        CHECK(ink.has_value());
        if (ink.has_value()) {
          tracked.push_back(TrackedLayer{layer.id(), ink->width()});
        }
      }
    }
    CHECK(tracked.size() == 2);
    if (tracked.size() != 2) {
      return;
    }
    // The fixture's layers: plain (ink ~170px) and tracking 200 (~213px).
    const auto widest = std::max(tracked[0].original_width, tracked[1].original_width);
    const auto narrowest = std::min(tracked[0].original_width, tracked[1].original_width);
    CHECK(widest - narrowest >= 35);

    patchy::ui::MainWindow window;
    show_window(window);
    window.add_document_session(std::move(document), QStringLiteral("Tracking"));
    auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
    auto* rasterize = window.findChild<QAction*>(QStringLiteral("layerRasterizeAction"));
    CHECK(rasterize != nullptr);
    if (rasterize == nullptr) {
      return;
    }
    for (const auto& entry : tracked) {
      live_document.set_active_layer(entry.id);
      rasterize->trigger();
      QApplication::processEvents();
      auto* rasterized = live_document.find_layer(entry.id);
      CHECK(rasterized != nullptr);
      if (rasterized == nullptr) {
        continue;
      }
      const auto ink = alpha_pixel_bounds_in_rows(rasterized->pixels(), 0, rasterized->pixels().height());
      CHECK(ink.has_value());
      if (ink.has_value()) {
        CHECK(std::abs(ink->width() - entry.original_width) <= 4);
      }
    }
  }
}

void ui_psd_text_hv_scale_rasterize_matches_photoshop() {
  // photoshop-text-hv-scale.psd: PS 2026, point text "HHHH\rHHHH", Arial 24pt with the
  // character panel's Horizontal Scale 80% / Vertical Scale 150%. COM-calibrated rules:
  // glyph height x V (caps ~26px), glyph width x H (ink ~53px wide), auto leading stays
  // 1.2 x FontSize = 28.8 (unscaled by V). Ignoring these rendered the SNES box template's
  // 90%-width text ~11% too wide (stretched down its rotated axis).
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  auto document = patchy::psd::DocumentIo::read_file(
      patchy::test::committed_psd_fixture_path("photoshop-text-hv-scale.psd"));
  patchy::LayerId text_layer_id = 0;
  std::vector<AlphaRowBand> original_bands;
  int original_ink_width = 0;
  for (const auto& layer : document.layers()) {
    if (patchy::layer_is_text(layer)) {
      text_layer_id = layer.id();
      original_bands = alpha_row_bands(layer.pixels());
      for (auto& band : original_bands) {
        band.top += layer.bounds().y;
        band.bottom += layer.bounds().y;
      }
      if (const auto ink = alpha_pixel_bounds_in_rows(layer.pixels(), 0, layer.pixels().height());
          ink.has_value()) {
        original_ink_width = ink->width();
      }
    }
  }
  CHECK(original_bands.size() == 2);
  CHECK(original_ink_width > 0);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("HV Scale"));
  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  live_document.set_active_layer(text_layer_id);
  auto* rasterize = window.findChild<QAction*>(QStringLiteral("layerRasterizeAction"));
  CHECK(rasterize != nullptr);
  if (rasterize == nullptr) {
    return;
  }
  rasterize->trigger();
  QApplication::processEvents();
  auto* rasterized = live_document.find_layer(text_layer_id);
  CHECK(rasterized != nullptr);
  if (rasterized == nullptr) {
    return;
  }
  auto committed_bands = alpha_row_bands(rasterized->pixels());
  for (auto& band : committed_bands) {
    band.top += rasterized->bounds().y;
    band.bottom += rasterized->bounds().y;
  }
  CHECK(committed_bands.size() == original_bands.size());
  if (committed_bands.size() == original_bands.size()) {
    for (std::size_t i = 0; i < original_bands.size(); ++i) {
      // Band heights carry the 150% vertical glyph scale; bottoms ride the unscaled leading.
      CHECK(std::abs(committed_bands[i].bottom - original_bands[i].bottom) <= 2);
      CHECK(std::abs((committed_bands[i].bottom - committed_bands[i].top) -
                     (original_bands[i].bottom - original_bands[i].top)) <= 2);
    }
  }
  const auto committed_ink =
      alpha_pixel_bounds_in_rows(rasterized->pixels(), 0, rasterized->pixels().height());
  CHECK(committed_ink.has_value());
  if (committed_ink.has_value()) {
    // The 80% horizontal scale: without it the lines render ~25% too wide.
    CHECK(std::abs(committed_ink->width() - original_ink_width) <= 3);
  }
}

void ui_snes_box_rotated_hscale_commit_matches_if_available() {
  // The SNES box template's German blurb: point text with Horizontal Scale 90%, fixed leading,
  // rotated 90 degrees (transform is a pure rotation x 1.284). Ignoring the 90% width made the
  // re-render ~11% longer along its rotated (screen-vertical) axis. Both layers are Arial
  // Black, so with that face the converted ink box must land on Photoshop's within a few pixels
  // on both axes -- and the crisp path must hold through the rotation. "Arial-Black" resolves
  // through DirectWrite on Windows and the font database elsewhere, so the ArialBlack role must
  // register BEFORE the read; the probes skip only where the face does not exist (stock Linux).
  const auto path = patchy::test::local_psd_fixture_path("snes-box-a3.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::ArialBlack);
  const auto probe =
      run_photoshop_text_commit_probe(path, "Mit deutschen", 0.25, "ui_snes_box_rotated_commit", "Arial Black");
  if (!probe.has_value()) {
    patchy::test::skip("Arial Black is not available for the fixture's type");
  }
  std::printf("  snes blurb ink: orig %dx%d at (%d,%d) -> committed %dx%d at (%d,%d), mid-alpha %.3f\n",
              probe->original_ink.width, probe->original_ink.height, probe->original_ink.x,
              probe->original_ink.y, probe->committed_ink.width, probe->committed_ink.height,
              probe->committed_ink.x, probe->committed_ink.y, probe->committed_mid_alpha_fraction);
  // Screen-vertical = the rotated text's width axis (where the 90% horizontal scale applies).
  CHECK(std::abs(probe->committed_ink.height - probe->original_ink.height) <=
        std::max(6, probe->original_ink.height / 25));
  // Screen-horizontal = the line-stack axis (fixed leading).
  CHECK(std::abs(probe->committed_ink.width - probe->original_ink.width) <=
        std::max(6, probe->original_ink.width / 25));
  CHECK(std::abs(probe->committed_ink.x - probe->original_ink.x) <= 8);
  CHECK(std::abs(probe->committed_ink.y - probe->original_ink.y) <= 8);

  // The back-panel savegame blurb: Arial Black at a UNIT-scale 90-degree rotation (no scale to
  // fold, a different path than the 1.284x layer above), fixed leading 35.42/27.08, tracking
  // -60..-100, H 90%. Reported repro: the converted block jumped up its reading axis
  // (screen-vertical) and the font combo showed Tahoma.
  const auto back_panel = run_photoshop_text_commit_probe(path, "Diese Spielkassette", 0.25,
                                                          "ui_snes_back_panel_commit", "Arial Black");
  if (!back_panel.has_value()) {
    patchy::test::skip("Arial Black is not available for the fixture's type");
  }
  std::printf("  snes back panel ink: orig %dx%d at (%d,%d) -> committed %dx%d at (%d,%d)\n",
              back_panel->original_ink.width, back_panel->original_ink.height, back_panel->original_ink.x,
              back_panel->original_ink.y, back_panel->committed_ink.width, back_panel->committed_ink.height,
              back_panel->committed_ink.x, back_panel->committed_ink.y);
  CHECK(std::abs(back_panel->committed_ink.height - back_panel->original_ink.height) <=
        std::max(6, back_panel->original_ink.height / 25));
  CHECK(std::abs(back_panel->committed_ink.width - back_panel->original_ink.width) <= 8);
  CHECK(std::abs(back_panel->committed_ink.x - back_panel->original_ink.x) <= 8);
  // This layer reads BOTTOM-to-top: the anchored edge is the ink BOTTOM (line starts). Pinning
  // the document-visual top corner instead let the whole block slide up by any line-length
  // delta (the reported jump); the far end may float by the (small) length difference.
  CHECK(std::abs((back_panel->committed_ink.y + back_panel->committed_ink.height) -
                 (back_panel->original_ink.y + back_panel->original_ink.height)) <= 6);
}

void ui_restaurant_menu_other_layers_commit_match_if_available() {
  // The menu's other point-text shapes: 'Price' (right-justified, Justification 1 -- the tx
  // anchor is each line's END), 'Order Timing' (tiny 5.93 engine size under a strongly
  // non-uniform 7.14 x 5.47 transform -- the worst case for the old averaged scale), and
  // 'Additional Items' (paragraphs separated by empty lines whose runs carry their own
  // leading). Each converts via an unchanged edit -> apply and must keep Photoshop's band
  // structure.
  const auto path = patchy::test::local_psd_fixture_path("restaurant-menu-inside.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::Candara);

  {
    const auto probe = run_photoshop_text_commit_probe(path, "$ 270", 0.25, "ui_restaurant_menu_price_commit");
    if (probe.has_value()) {
      CHECK(probe->original_bands.size() == 6);
      CHECK(probe->committed_bands.size() == probe->original_bands.size());
      if (probe->committed_bands.size() == probe->original_bands.size()) {
        for (std::size_t i = 0; i < probe->original_bands.size(); ++i) {
          CHECK(std::abs(probe->committed_bands[i].bottom - probe->original_bands[i].bottom) <= 7);
        }
      }
      // Right-justified point text keeps its right edge near the type anchor. The crisp render
      // lays the substituted (non-condensed) glyphs out at the folded scale, so the edge can
      // drift ~2px of raw layout (~9px through the 4.5x transform); with the original font
      // installed it would be within a couple of pixels. The left edge is free to move: the
      // substitute is ~25% wider than Campanile.
      CHECK(std::abs((probe->committed_ink.x + probe->committed_ink.width) -
                     (probe->original_ink.x + probe->original_ink.width)) <= 12);
    }
  }
  {
    // Both assertions below are Candara-BoldItalic measurements (the baseline sits on the
    // face's ascender, the width on its advances), so this probe needs the real face; it is a
    // stock Windows font with no macOS/Linux equivalent.
    const auto probe = run_photoshop_text_commit_probe(path, "Order Served in Ten Minutes", 0.25,
                                                       "ui_restaurant_menu_order_timing_commit", "Candara");
    if (probe.has_value()) {
      CHECK(probe->original_bands.size() == 1);
      CHECK(probe->committed_bands.size() == 1);
      if (!probe->original_bands.empty() && !probe->committed_bands.empty()) {
        CHECK(std::abs(probe->committed_bands[0].bottom - probe->original_bands[0].bottom) <= 6);
      }
      // Candara-BoldItalic is installed, so the 1.31x horizontal stretch must reproduce the
      // ink width closely (the old averaged transform scale rendered it ~18% too narrow).
      CHECK(std::abs(probe->committed_ink.width - probe->original_ink.width) <=
            std::max(8, probe->original_ink.width / 20));
    }
  }
  {
    // The dotted separator layer sits ON TOP of 'Additional Items' (clicking the menu column
    // activates it, Photoshop-style), so it is the layer this click flow converts: five
    // dash rows at fixed leading 30.00281 engine units (134.4 px through the transform).
    const auto probe = run_photoshop_text_commit_probe(path, "- - - -", 0.25,
                                                       "ui_restaurant_menu_separators_commit");
    if (probe.has_value()) {
      CHECK(probe->original_bands.size() == 5);
      CHECK(probe->committed_bands.size() == probe->original_bands.size());
      if (probe->committed_bands.size() == probe->original_bands.size()) {
        for (std::size_t i = 1; i < probe->original_bands.size(); ++i) {
          const auto original_advance =
              probe->original_bands[i].bottom - probe->original_bands[i - 1].bottom;
          const auto committed_advance =
              probe->committed_bands[i].bottom - probe->committed_bands[i - 1].bottom;
          CHECK(std::abs(committed_advance - original_advance) <= 4);
        }
      }
    }
  }
}

// Document-space columns where the layer's ink reaches at least half alpha: the first and last
// are the crisp left and right edges of the raster, immune to the antialiased fringe.
std::optional<std::pair<int, int>> half_alpha_column_span(const patchy::Layer& layer) {
  const auto& pixels = layer.pixels();
  const auto channels = pixels.format().channels;
  if (pixels.empty() || (channels != 1U && channels < 4U)) {
    return std::nullopt;
  }
  const auto alpha_channel = channels == 1U ? 0U : 3U;
  int left = -1;
  int right = -1;
  for (std::int32_t x = 0; x < pixels.width(); ++x) {
    bool inked = false;
    for (std::int32_t y = 0; y < pixels.height() && !inked; ++y) {
      inked = pixels.pixel(x, y)[alpha_channel] >= 128;
    }
    if (inked) {
      if (left < 0) {
        left = x;
      }
      right = x;
    }
  }
  if (left < 0) {
    return std::nullopt;
  }
  return std::make_pair(layer.bounds().x + left, layer.bounds().x + right);
}

// Document-space rows where the layer's ink reaches at least half alpha (see
// half_alpha_column_span).
std::optional<std::pair<int, int>> half_alpha_row_span(const patchy::Layer& layer) {
  const auto& pixels = layer.pixels();
  const auto channels = pixels.format().channels;
  if (pixels.empty() || (channels != 1U && channels < 4U)) {
    return std::nullopt;
  }
  const auto alpha_channel = channels == 1U ? 0U : 3U;
  int top = -1;
  int bottom = -1;
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    bool inked = false;
    for (std::int32_t x = 0; x < pixels.width() && !inked; ++x) {
      inked = pixels.pixel(x, y)[alpha_channel] >= 128;
    }
    if (inked) {
      if (top < 0) {
        top = y;
      }
      bottom = y;
    }
  }
  if (top < 0) {
    return std::nullopt;
  }
  return std::make_pair(layer.bounds().y + top, layer.bounds().y + bottom);
}

// photoshop-text-anchor-center{,90}-{whole,third}.psd: PS 27.9 point text "Hg" (Arial 48 px,
// Sharp) CENTERED on anchor x 100.0 and 100.3, unscaled and under a 0.9 transform. Photoshop
// rounds each line's START (the anchor minus the justification offset), not the anchor: the
// centered raster moves one column for the .3 fraction (72 -> 73 unscaled, 75 -> 76 scaled)
// while the left-aligned whole/half fixtures do not
// (docs/text-render-calibration-pixel-grid.md, "Pixel grid"). Rounding the anchor drew both
// members of a pair identically, so the pair deltas are the sharp check; the absolute columns
// keep Patchy on Photoshop's ink within the usual pixel.
void ui_psd_centered_text_commit_rounds_line_start_like_photoshop() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  struct Case {
    const char* fixture;
    const char* artifact;
    int photoshop_left;
  };
  const std::array<Case, 4> cases{{
      {"photoshop-text-anchor-center-whole.psd", "ui_psd_center_anchor_whole_commit", 72},
      {"photoshop-text-anchor-center-third.psd", "ui_psd_center_anchor_third_commit", 73},
      {"photoshop-text-anchor-center90-whole.psd", "ui_psd_center90_anchor_whole_commit", 75},
      {"photoshop-text-anchor-center90-third.psd", "ui_psd_center90_anchor_third_commit", 76},
  }};
  std::array<std::optional<int>, 4> committed_left;
  for (std::size_t i = 0; i < cases.size(); ++i) {
    const auto& entry = cases[i];
    const auto probe = run_photoshop_text_commit_probe(patchy::test::committed_psd_fixture_path(entry.fixture), "Hg",
                                                       1.0, entry.artifact, "Arial");
    if (!probe.has_value()) {
      patchy::test::skip("Arial is not available for the fixtures' type");
    }
    std::printf("  %-44s photoshop ink (%d,%d %dx%d) -> patchy ink (%d,%d %dx%d)\n", entry.fixture,
                probe->original_ink.x, probe->original_ink.y, probe->original_ink.width, probe->original_ink.height,
                probe->committed_ink.x, probe->committed_ink.y, probe->committed_ink.width,
                probe->committed_ink.height);
    std::fflush(stdout);
    CHECK(probe->original_ink.x == entry.photoshop_left);
    CHECK(std::abs(probe->committed_ink.x - probe->original_ink.x) <= 1);
    CHECK(std::abs(probe->committed_ink.width - probe->original_ink.width) <= 1);
    committed_left[i] = probe->committed_ink.x;
  }
  // The .3 member of each pair sits one column right of its whole-pixel sibling, as in Photoshop.
  if (committed_left[0].has_value() && committed_left[1].has_value()) {
    CHECK(*committed_left[1] - *committed_left[0] == 1);
  }
  if (committed_left[2].has_value() && committed_left[3].has_value()) {
    CHECK(*committed_left[3] - *committed_left[2] == 1);
  }

  // Tracked "TEXT" (Arial 48 px, PS 2026 captures from scripts/dev/text-tracking): Photoshop
  // centres and right-aligns the line WITHOUT the tracking after its last glyph, which Qt's
  // letter spacing adds (box centred +200 sat 6 columns left, box right +200 ten columns left,
  // box centred -80 a column right). The bold box with baseline shift -8 and fixed leading pins
  // the box first baseline (top + the "d" ascender, rounded; it sat a row low). Photoshop's
  // half-alpha edges, columns and rows, within a pixel; the untracked advances differ by under a
  // pixel per line, which is all the tolerance absorbs.
  struct TrackedCase {
    const char* fixture;
    const char* needle;
    const char* artifact;
  };
  const std::array<TrackedCase, 6> tracked{{
      {"photoshop-text-track-box-center-m80.psd", "TEXT", "ui_psd_track_box_center_m80_commit"},
      {"photoshop-text-track-box-center-p200.psd", "TEXT", "ui_psd_track_box_center_p200_commit"},
      {"photoshop-text-track-box-right-m80.psd", "TEXT", "ui_psd_track_box_right_m80_commit"},
      {"photoshop-text-track-box-right-p200.psd", "TEXT", "ui_psd_track_box_right_p200_commit"},
      {"photoshop-text-track-point-center-m80.psd", "TEXT", "ui_psd_track_point_center_m80_commit"},
      {"photoshop-text-track-box-bold-shift-m8.psd", "Text 1", "ui_psd_track_box_bold_shift_commit"},
  }};
  for (const auto& entry : tracked) {
    const auto probe = run_photoshop_text_commit_probe(patchy::test::committed_psd_fixture_path(entry.fixture),
                                                       entry.needle, 1.0, entry.artifact, "Arial");
    if (!probe.has_value()) {
      patchy::test::skip("Arial is not available for the fixtures' type");
    }
    CHECK(probe->original_layer.has_value() && probe->committed_layer.has_value());
    if (!probe->original_layer.has_value() || !probe->committed_layer.has_value()) {
      return;
    }
    const auto ps_columns = half_alpha_column_span(*probe->original_layer);
    const auto patchy_columns = half_alpha_column_span(*probe->committed_layer);
    const auto ps_rows = half_alpha_row_span(*probe->original_layer);
    const auto patchy_rows = half_alpha_row_span(*probe->committed_layer);
    CHECK(ps_columns.has_value() && patchy_columns.has_value() && ps_rows.has_value() && patchy_rows.has_value());
    if (!ps_columns.has_value() || !patchy_columns.has_value() || !ps_rows.has_value() || !patchy_rows.has_value()) {
      return;
    }
    std::printf("  %-44s photoshop cols %d..%d rows %d..%d -> patchy cols %d..%d rows %d..%d\n", entry.fixture,
                ps_columns->first, ps_columns->second, ps_rows->first, ps_rows->second, patchy_columns->first,
                patchy_columns->second, patchy_rows->first, patchy_rows->second);
    std::fflush(stdout);
    // CoreText's Arial advances run a little wider than these Windows captures: the tracked
    // centred point line ends 2 columns right on macOS.
#ifdef Q_OS_MACOS
    constexpr int kColumnTolerance = 2;
#else
    constexpr int kColumnTolerance = 1;
#endif
    CHECK(std::abs(patchy_columns->first - ps_columns->first) <= kColumnTolerance);
    CHECK(std::abs(patchy_columns->second - ps_columns->second) <= kColumnTolerance);
    CHECK(std::abs(patchy_rows->first - ps_rows->first) <= 1);
    CHECK(std::abs(patchy_rows->second - ps_rows->second) <= 1);
  }
}

// photoshop-text-anchor-{whole,half}.psd: PS 27.9 point text "Hg" (Arial 48 px, Sharp), left
// aligned at x 100.0 and 100.5. Photoshop rounds EACH glyph's absolute x to a whole pixel, so
// the half capture moves the H one column right while the g stays put (100.5 + 34.67 = 135.17
// rounds to the same 135 as 134.67). A line-level shift moved both. The re-rendered rasters must
// keep Photoshop's crisp edges exactly, and the pair must show the same asymmetry: left edge +1,
// right edge +0 (docs/text-render-calibration-pixel-grid.md, "Pixel grid").
void ui_psd_left_text_commit_rounds_each_glyph_like_photoshop() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  struct Case {
    const char* fixture;
    const char* artifact;
  };
  const std::array<Case, 2> cases{{
      {"photoshop-text-anchor-whole.psd", "ui_psd_left_anchor_whole_commit"},
      {"photoshop-text-anchor-half.psd", "ui_psd_left_anchor_half_commit"},
  }};
  std::array<std::optional<std::pair<int, int>>, 2> photoshop_span;
  std::array<std::optional<std::pair<int, int>>, 2> committed_span;
  for (std::size_t i = 0; i < cases.size(); ++i) {
    const auto& entry = cases[i];
    const auto probe = run_photoshop_text_commit_probe(patchy::test::committed_psd_fixture_path(entry.fixture), "Hg",
                                                       1.0, entry.artifact, "Arial");
    if (!probe.has_value()) {
      patchy::test::skip("Arial is not available for the fixtures' type");
    }
    if (!probe->original_layer.has_value() || !probe->committed_layer.has_value()) {
      return;
    }
    photoshop_span[i] = half_alpha_column_span(*probe->original_layer);
    committed_span[i] = half_alpha_column_span(*probe->committed_layer);
    CHECK(photoshop_span[i].has_value() && committed_span[i].has_value());
    if (!photoshop_span[i].has_value() || !committed_span[i].has_value()) {
      return;
    }
    std::printf("  %-34s photoshop half-alpha columns %d..%d -> patchy %d..%d\n", entry.fixture,
                photoshop_span[i]->first, photoshop_span[i]->second, committed_span[i]->first,
                committed_span[i]->second);
    std::fflush(stdout);
    // Each edge within a pixel of Photoshop's on every font engine (CoreText draws Arial's g a
    // column wider than DirectWrite at 48 px); the pair deltas below are the sharp check.
    CHECK(std::abs(committed_span[i]->first - photoshop_span[i]->first) <= 1);
    CHECK(std::abs(committed_span[i]->second - photoshop_span[i]->second) <= 1);
  }
  // The H (left edge) moves a column for the half-pixel anchor; the g (right edge) does not.
  CHECK(photoshop_span[1]->first - photoshop_span[0]->first == 1);
  CHECK(photoshop_span[1]->second - photoshop_span[0]->second == 0);
  CHECK(committed_span[1]->first - committed_span[0]->first == 1);
  CHECK(committed_span[1]->second - committed_span[0]->second == 0);
}

// The whole tracking x justification sweep (local-test-fixtures/psd/ps2026_text_tracking_just/,
// scripts/dev/text-tracking/capture-tracking-just.ps1): every capture's re-render must keep
// Photoshop's half-alpha edges within a pixel. The committed subset is pinned exactly by
// ui_psd_centered_text_commit_rounds_line_start_like_photoshop.
void ui_psd_tracked_text_sweep_matches_photoshop_if_available() {
  const auto folder = patchy::test::local_psd_fixture_path("ps2026_text_tracking_just");
  patchy::test::skip_unless_exists(folder / "manifest.jsonl");
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  std::vector<std::filesystem::path> files;
  for (const auto& entry : std::filesystem::directory_iterator(folder)) {
    if (entry.path().extension() == ".psd") {
      files.push_back(entry.path());
    }
  }
  std::sort(files.begin(), files.end());
  CHECK(!files.empty());
  int mismatches = 0;
  for (const auto& file : files) {
    const auto stem = patchy::path_to_utf8(file.stem());
    // An edited session (the path layer.rerenderText and Testy take), not the unchanged apply.
    // No canvas capture: the alpha images below are this sweep's record.
    const auto probe = run_photoshop_text_commit_probe(file, "T", 1.0, nullptr, "Arial", 1, /*edit_and_restore*/ true);
    if (!probe.has_value()) {
      patchy::test::skip("Arial is not available for the sweep's type");
    }
    if (!probe->original_layer.has_value() || !probe->committed_layer.has_value()) {
      continue;
    }
    const auto ps_columns = half_alpha_column_span(*probe->original_layer);
    const auto patchy_columns = half_alpha_column_span(*probe->committed_layer);
    const auto ps_rows = half_alpha_row_span(*probe->original_layer);
    const auto patchy_rows = half_alpha_row_span(*probe->committed_layer);
    CHECK(ps_columns.has_value() && patchy_columns.has_value() && ps_rows.has_value() && patchy_rows.has_value());
    if (!ps_columns.has_value() || !patchy_columns.has_value() || !ps_rows.has_value() || !patchy_rows.has_value()) {
      continue;
    }
    const bool matches = std::abs(patchy_columns->first - ps_columns->first) <= 1 &&
                         std::abs(patchy_columns->second - ps_columns->second) <= 1 &&
                         std::abs(patchy_rows->first - ps_rows->first) <= 1 &&
                         std::abs(patchy_rows->second - ps_rows->second) <= 1;
    std::printf("  %-36s photoshop cols %d..%d rows %d..%d -> patchy cols %d..%d rows %d..%d%s\n", stem.c_str(),
                ps_columns->first, ps_columns->second, ps_rows->first, ps_rows->second, patchy_columns->first,
                patchy_columns->second, patchy_rows->first, patchy_rows->second, matches ? "" : "  MISMATCH");
    std::fflush(stdout);
    mismatches += matches ? 0 : 1;
    // Document-space alpha of both rasters (Photoshop's, then Patchy's) for offline comparison.
    const auto alpha_image = [](const patchy::Layer& layer) {
      QImage image(400, 200, QImage::Format_Grayscale8);
      image.fill(0);
      const auto& pixels = layer.pixels();
      const auto channels = pixels.format().channels;
      const auto alpha_channel = channels == 1U ? 0U : 3U;
      for (std::int32_t y = 0; y < pixels.height(); ++y) {
        for (std::int32_t x = 0; x < pixels.width(); ++x) {
          const auto doc_x = layer.bounds().x + x;
          const auto doc_y = layer.bounds().y + y;
          if (doc_x >= 0 && doc_y >= 0 && doc_x < image.width() && doc_y < image.height()) {
            image.scanLine(doc_y)[doc_x] = pixels.pixel(x, y)[alpha_channel];
          }
        }
      }
      return image;
    };
    save_image_artifact("ui_tracking_sweep_" + stem + "_photoshop", alpha_image(*probe->original_layer));
    save_image_artifact("ui_tracking_sweep_" + stem + "_patchy", alpha_image(*probe->committed_layer));
  }
  // Every capture is printed before the verdict, so one run shows the whole sweep.
  CHECK(mismatches == 0);
}

// The half-alpha ink columns of each line of a text layer in document space, top to bottom. Lines
// are the runs of rows with ink, so the text must leave an empty row between them; a run under
// `min_rows` rows (an i's dot, an accent) is not a line.
std::vector<std::pair<int, int>> line_ink_columns(const patchy::Layer& layer, int min_rows = 6) {
  std::vector<std::pair<int, int>> lines;
  const auto& pixels = layer.pixels();
  const auto channels = pixels.format().channels;
  if (pixels.empty() || (channels != 1U && channels < 4U)) {
    return lines;
  }
  const auto alpha_channel = channels == 1U ? 0U : 3U;
  int left = -1;
  int right = -1;
  int rows = 0;
  for (std::int32_t y = 0; y <= pixels.height(); ++y) {
    bool inked = false;
    for (std::int32_t x = 0; y < pixels.height() && x < pixels.width(); ++x) {
      if (pixels.pixel(x, y)[alpha_channel] >= 128) {
        left = rows == 0 && !inked ? x : std::min(left, x);
        right = rows == 0 && !inked ? x : std::max(right, x);
        inked = true;
      }
    }
    if (inked) {
      ++rows;
    } else {
      if (rows >= min_rows) {
        lines.emplace_back(layer.bounds().x + left, layer.bounds().x + right);
      }
      rows = 0;
    }
  }
  return lines;
}

double ink_middle(const std::pair<int, int>& columns) {
  return (columns.first + columns.second) / 2.0;
}

// Every line's ink middle of one re-rendered capture against Photoshop's, printed. Returns how
// many lines are further off than `tolerance`, or -1 when the line counts differ.
int count_misplaced_lines(const PhotoshopTextCommitProbe& probe, const std::string& name, double tolerance) {
  const auto photoshop = line_ink_columns(*probe.original_layer);
  const auto patchy = line_ink_columns(*probe.committed_layer);
  std::printf("  %-26s", name.c_str());
  if (photoshop.size() != patchy.size() || photoshop.empty()) {
    std::printf(" %zu lines in Photoshop, %zu in Patchy\n", photoshop.size(), patchy.size());
    std::fflush(stdout);
    return -1;
  }
  int misplaced = 0;
  for (std::size_t i = 0; i < photoshop.size(); ++i) {
    const auto offset = ink_middle(patchy[i]) - ink_middle(photoshop[i]);
    std::printf("  %.1f%+.1f", ink_middle(photoshop[i]), offset);
    misplaced += std::abs(offset) <= tolerance ? 0 : 1;
  }
  std::printf("%s\n", misplaced == 0 ? "" : "  MISPLACED");
  std::fflush(stdout);
  return misplaced;
}

// The whole sweep of lines that start or end in spaces
// (local-test-fixtures/psd/ps2027_text_trailing_space/, scripts/dev/text-tracking/
// capture-trailing-space.jsx): upright, slanted and box text, centred and right-aligned, tracked
// and wrapped (docs/text-render-calibration.md, "Spaces at a line's ends").
void ui_psd_trailing_space_sweep_matches_photoshop_if_available() {
  const auto folder = patchy::test::local_psd_fixture_path("ps2027_text_trailing_space");
  patchy::test::skip_unless_exists(folder / "manifest.jsonl");
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  std::vector<std::filesystem::path> files;
  for (const auto& entry : std::filesystem::directory_iterator(folder)) {
    if (entry.path().extension() == ".psd") {
      files.push_back(entry.path());
    }
  }
  std::sort(files.begin(), files.end());
  CHECK(!files.empty());
  int misplaced = 0;
  for (const auto& file : files) {
    const auto probe = run_photoshop_text_commit_probe(file, "H", 1.0, nullptr, "Arial", 1, /*edit_and_restore*/ true);
    if (!probe.has_value()) {
      patchy::test::skip("Arial is not available for the sweep's type");
    }
    misplaced += count_misplaced_lines(*probe, patchy::path_to_utf8(file.stem()), 1.0) == 0 ? 0 : 1;
  }
  // Every capture is printed before the verdict, so one run shows the whole sweep.
  CHECK(misplaced == 0);
}

// Three captures of that sweep, committed: lines that start and end in spaces, centred, as point text
// (Photoshop counts the end spaces) and in a box (it does not; leading ones count in both), and
// right-aligned tracked point text (the end spaces count, their tracking does not).
void ui_psd_end_spaces_align_like_photoshop() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  struct Case {
    const char* fixture;
    const char* artifact;
    std::vector<double> photoshop_middles;
  };
  const std::array<Case, 3> cases{{
      {"photoshop-text-end-spaces-point-center.psd", "ui_psd_end_spaces_point_center", {249.5, 249.5, 263.0}},
      {"photoshop-text-end-spaces-box-center.psd", "ui_psd_end_spaces_box_center", {249.5, 269.5, 269.5}},
      {"photoshop-text-end-spaces-point-right-tracked.psd", "ui_psd_end_spaces_point_right_tracked",
       {121.5, 149.0, 189.0}},
  }};
  int misplaced = 0;
  for (const auto& entry : cases) {
    const auto probe = run_photoshop_text_commit_probe(patchy::test::committed_psd_fixture_path(entry.fixture), "H",
                                                       1.0, entry.artifact, "Arial", 1, /*edit_and_restore*/ true);
    if (!probe.has_value()) {
      patchy::test::skip("Arial is not available for the fixtures' type");
    }
    const auto photoshop = line_ink_columns(*probe->original_layer);
    CHECK(photoshop.size() == entry.photoshop_middles.size());
    for (std::size_t i = 0; i < std::min(photoshop.size(), entry.photoshop_middles.size()); ++i) {
      CHECK(ink_middle(photoshop[i]) == entry.photoshop_middles[i]);
    }
    // CoreText's Arial advances run a little wider than these Windows captures.
#ifdef Q_OS_MACOS
    constexpr double kTolerance = 2.0;
#else
    constexpr double kTolerance = 1.0;
#endif
    misplaced += count_misplaced_lines(*probe, entry.fixture, kTolerance) == 0 ? 0 : 1;
  }
  CHECK(misplaced == 0);
}

// mow_master.psd's "buttons" layer (slanted, centred point text, Arial Black, the Latin composer):
// two of its five lines, "          Options " and "             Website ", end in a space. The pixels
// stored in the file come from an older Photoshop that left that space out of the width. Photoshop
// 2027 counts it: its own redraw of the layer moves just those two lines, 6 and 7 px left. Patchy
// follows the current one (docs/text-render-calibration.md, "Spaces at a line's ends").
void ui_psd_slanted_lines_ending_in_a_space_match_photoshop_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("mow_master.psd");
  patchy::test::skip_unless_exists(path);
  register_test_fonts(TestFontRole::ArialBlack);
  const auto probe = run_photoshop_text_commit_probe(path, "Options", 1.0, "ui_mow_master_buttons_line_middles",
                                                     "Arial Black", 1, /*edit_and_restore*/ true);
  if (!probe.has_value()) {
    patchy::test::skip("Arial Black is not available for the fixture's type");
  }
  const std::array<double, 5> stored{591.5, 619.5, 661.0, 684.5, 669.5};
  const std::array<double, 5> photoshop_2027{591.5, 619.5, 655.0, 677.5, 669.5};
  const auto original = line_ink_columns(*probe->original_layer);
  const auto committed = line_ink_columns(*probe->committed_layer);
  CHECK(original.size() == stored.size());
  CHECK(committed.size() == photoshop_2027.size());
  if (original.size() != stored.size() || committed.size() != photoshop_2027.size()) {
    return;
  }
  for (std::size_t i = 0; i < committed.size(); ++i) {
    std::printf("  line %zu: stored %.1f, Photoshop 2027 %.1f, Patchy %.1f\n", i + 1, ink_middle(original[i]),
                photoshop_2027[i], ink_middle(committed[i]));
  }
  std::fflush(stdout);
  for (std::size_t i = 0; i < committed.size(); ++i) {
    CHECK(ink_middle(original[i]) == stored[i]);
    CHECK(std::abs(ink_middle(committed[i]) - photoshop_2027[i]) <= 2.0);
  }
}

// The psd-tools corpus layers behind the Testy text standing: effect-stroke-gradient.psd's two
// Arial Bold 48 px box layers (centred, tracking -80, fixed leading, baseline shift -8, box top
// y 3.896) and adjustment-fillers.psd's "TEXT" (Arial 43.75 px, centred, tracking +75, baseline
// shift -4.3). The first file's text is unkerned (manual 0, docs/txt2-kept-settings.md, "Kerning"):
// the spans are its stored raster's, which Photoshop 2027 draws again when it lays the text out
// with its settings kept; a scripted text edit there states Metrics and narrows it. The second
// file's are Photoshop 2026's own re-render (Testy run 20261028-164532, solid fill pixels).
void ui_psd_tools_tracked_box_text_matches_photoshop_if_available() {
  const auto folder = patchy::test::local_fixtures_root() / "psd-tools" / "tests" / "psd_files";
  patchy::test::skip_unless_exists(folder / "effect-stroke-gradient.psd");
  patchy::test::skip_unless_exists(folder / "adjustment-fillers.psd");
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  struct Case {
    const char* file;
    const char* needle;
    const char* artifact;
    int left, right, top, bottom;  // Photoshop's fill ink, document pixels
  };
  const std::array<Case, 3> cases{{
      {"effect-stroke-gradient.psd", "Text 2", "ui_psd_tools_stroke_gradient_text2_commit", 5, 120, 72, 105},
      {"effect-stroke-gradient.psd", "Text", "ui_psd_tools_stroke_gradient_text_commit", 21, 106, 12, 45},
      {"adjustment-fillers.psd", "TEXT", "ui_psd_tools_adjustment_fillers_text_commit", 64, 182, 335, 364},
  }};
  int mismatches = 0;
  for (const auto& entry : cases) {
    const auto probe = run_photoshop_text_commit_probe(folder / entry.file, entry.needle, 1.0, entry.artifact,
                                                       "Arial", 1, /*edit_and_restore*/ true);
    if (!probe.has_value()) {
      patchy::test::skip("Arial is not available for the corpus type");
    }
    if (!probe->committed_layer.has_value()) {
      continue;
    }
    const auto columns = half_alpha_column_span(*probe->committed_layer);
    const auto rows = half_alpha_row_span(*probe->committed_layer);
    CHECK(columns.has_value() && rows.has_value());
    if (!columns.has_value() || !rows.has_value()) {
      continue;
    }
    const bool matches = std::abs(columns->first - entry.left) <= 1 && std::abs(columns->second - entry.right) <= 1 &&
                         std::abs(rows->first - entry.top) <= 1 && std::abs(rows->second - entry.bottom) <= 1;
    std::printf("  %-28s %-7s photoshop cols %d..%d rows %d..%d -> patchy cols %d..%d rows %d..%d%s\n", entry.file,
                entry.needle, entry.left, entry.right, entry.top, entry.bottom, columns->first, columns->second,
                rows->first, rows->second, matches ? "" : "  MISMATCH");
    std::fflush(stdout);
    mismatches += matches ? 0 : 1;
  }
  CHECK(mismatches == 0);
}

// Alpha-weighted centroid of a layer's raster in document space.
std::optional<QPointF> alpha_centroid(const patchy::Layer& layer) {
  const auto& pixels = layer.pixels();
  const auto channels = pixels.format().channels;
  if (pixels.empty() || (channels != 1U && channels < 4U)) {
    return std::nullopt;
  }
  const auto alpha_channel = channels == 1U ? 0U : 3U;
  double sum = 0.0;
  double sum_x = 0.0;
  double sum_y = 0.0;
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      const double alpha = pixels.pixel(x, y)[alpha_channel];
      sum += alpha;
      sum_x += alpha * (layer.bounds().x + x);
      sum_y += alpha * (layer.bounds().y + y);
    }
  }
  if (sum <= 0.0) {
    return std::nullopt;
  }
  return QPointF(sum_x / sum, sum_y / sum);
}

// psd-tools type-layer.psd (twice) and fill-opacity.psd: one "A", ArialMT 30 px, centred in a
// 32 px box, tracking 15, Strong. Their TySh matrix has xx 1.0000000000000002, so the frame
// measured 32.000000000000007 px and the edit session laid it out 33 px wide, half a pixel of
// centring that the trailing-gap shift (+0.225) then rounded a whole column right (Testy
// perceptual 100 -> 53). The frame must lay out 32 px wide and the re-render sit on Photoshop
// 2026's ink centroid, which is also the stored raster's. The rows sit 0.1 px higher than
// Photoshop's with or without the fix (Strong's weight), hence the looser y bound.
void ui_psd_tools_small_tracking_centred_glyph_matches_photoshop_if_available() {
  CHECK(patchy::ui::psd_text_frame_extent_pixels(32.000000000000007) == 32);
  CHECK(patchy::ui::psd_text_frame_extent_pixels(121.84547) == 122);
  CHECK(patchy::ui::psd_text_frame_extent_pixels(28.02122) == 29);
  CHECK(patchy::ui::psd_text_frame_extent_pixels(3.0) == patchy::ui::kMinimumTextBoxDocumentSize);
  const auto folder = patchy::test::local_fixtures_root() / "psd-tools" / "tests" / "psd_files";
  patchy::test::skip_unless_exists(folder / "layers" / "type-layer.psd");
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  struct Case {
    const char* file;
    const char* artifact;
  };
  const std::array<Case, 3> cases{{
      {"layers/type-layer.psd", "ui_psd_tools_type_layer_commit"},
      {"layers-minimal/type-layer.psd", "ui_psd_tools_type_layer_minimal_commit"},
      {"transparency/fill-opacity.psd", "ui_psd_tools_fill_opacity_commit"},
  }};
  constexpr double kPhotoshopX = 15.446;  // Photoshop 2026 ink centroid, document pixels
  constexpr double kPhotoshopY = 16.844;
  int mismatches = 0;
  for (const auto& entry : cases) {
    const auto probe = run_photoshop_text_commit_probe(folder / entry.file, "A", 1.0, entry.artifact, "Arial", 1,
                                                       /*edit_and_restore*/ true);
    if (!probe.has_value()) {
      patchy::test::skip("Arial is not available for the corpus type");
    }
    if (!probe->committed_layer.has_value() || !probe->original_layer.has_value()) {
      continue;
    }
    const auto centroid = alpha_centroid(*probe->committed_layer);
    const auto stored = alpha_centroid(*probe->original_layer);
    CHECK(centroid.has_value() && stored.has_value());
    if (!centroid.has_value() || !stored.has_value()) {
      continue;
    }
    const bool matches = std::abs(centroid->x() - kPhotoshopX) <= 0.05 && std::abs(stored->x() - kPhotoshopX) <= 0.01 &&
                         std::abs(centroid->y() - kPhotoshopY) <= 0.15;
    std::printf("  %-30s photoshop 2026 %.3f,%.3f (stored raster %.3f,%.3f) -> patchy %.3f,%.3f%s\n", entry.file,
                kPhotoshopX, kPhotoshopY, stored->x(), stored->y(), centroid->x(), centroid->y(),
                matches ? "" : "  MISMATCH");
    std::fflush(stdout);
    mismatches += matches ? 0 : 1;
  }
  CHECK(mismatches == 0);
}

// Small-tracking sweep (local-test-fixtures/psd/ps2026_text_tracking_small/,
// scripts/dev/text-tracking/capture-tracking-small.jsx): "A", "AV" and "TEXT" centred or
// right-aligned in a box, ArialMT 30 px, tracking 0 / 15 / 40 / 75 / 200. Photoshop leaves the
// tracking after the last glyph out of alignment at every amount, so a lone "A" does not move
// at all and Patchy's offset from Photoshop must not change with the tracking (a trailing gap
// counted at +200 moves a centred line 3 px). These World-Ready layers also align as if the last
// glyph kerned with a following space (calibration doc, "Tracking and alignment"): without that
// kern the lone "A" sat 0.83 px right of Photoshop's, so the offset itself is pinned too.
void ui_psd_small_tracking_sweep_matches_photoshop_if_available() {
  const auto folder = patchy::test::local_psd_fixture_path("ps2026_text_tracking_small");
  patchy::test::skip_unless_exists(folder / "manifest.jsonl");
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  std::vector<std::filesystem::path> files;
  for (const auto& entry : std::filesystem::directory_iterator(folder)) {
    const auto stem = patchy::path_to_utf8(entry.path().stem());
    // Two box phases of the single-glyph cases are enough; the words keep all four.
    const bool single = stem.rfind("a_", 0) == 0;
    if (entry.path().extension() == ".psd" && (!single || stem.ends_with("_x0") || stem.ends_with("_x5"))) {
      files.push_back(entry.path());
    }
  }
  std::sort(files.begin(), files.end());
  CHECK(!files.empty());
  // Patchy minus Photoshop centroid x, per case with the tracking left out of its name.
  std::map<std::string, std::vector<double>> offsets;
  for (const auto& file : files) {
    const auto stem = patchy::path_to_utf8(file.stem());
    const char* needle = stem.rfind("a_", 0) == 0 ? "A" : stem.rfind("wAV", 0) == 0 ? "AV" : "TEXT";
    // No canvas capture: the printed offsets are this sweep's record.
    const auto probe = run_photoshop_text_commit_probe(file, needle, 1.0, nullptr, "Arial", 1,
                                                       /*edit_and_restore*/ true);
    if (!probe.has_value()) {
      patchy::test::skip("Arial is not available for the sweep's type");
    }
    if (!probe->original_layer.has_value() || !probe->committed_layer.has_value()) {
      continue;
    }
    const auto ps = alpha_centroid(*probe->original_layer);
    const auto ours = alpha_centroid(*probe->committed_layer);
    CHECK(ps.has_value() && ours.has_value());
    if (!ps.has_value() || !ours.has_value()) {
      continue;
    }
    auto key = stem;
    const auto tracking_at = key.find("_t");
    key.erase(tracking_at, key.find('_', tracking_at + 1) - tracking_at);
    offsets[key].push_back(ours->x() - ps->x());
    std::printf("  %-26s photoshop x %.3f -> patchy x %.3f (%+.3f)\n", stem.c_str(), ps->x(), ours->x(),
                ours->x() - ps->x());
    std::fflush(stdout);
  }
  int mismatches = 0;
  for (const auto& [key, values] : offsets) {
    const auto [low, high] = std::minmax_element(values.begin(), values.end());
    // Photoshop puts these Crisp glyphs on half pixels (the lone "A" steps 0.5 px as the box
    // moves, at exactly the phases the kerned width predicts) and Patchy on whole ones, so a case
    // sits up to half a pixel off, and a word's glyphs round apart as its tracking changes. The
    // unkerned centred "A" sat 0.91 px left (column 15.45, as type-layer.psd's).
    const bool single = key.rfind("a_", 0) == 0;
    const bool steady = values.size() == 5U && *high - *low <= (single ? 0.02 : 0.6);
    const bool placed = std::max(std::abs(*low), std::abs(*high)) <= (single ? 0.6 : 0.8);
    std::printf("  %-20s offset %+.3f..%+.3f over %zu trackings%s%s\n", key.c_str(), *low, *high, values.size(),
                steady ? "" : "  MOVES WITH TRACKING", placed ? "" : "  OFF PHOTOSHOP");
    mismatches += steady && placed ? 0 : 1;
  }
  std::fflush(stdout);
  CHECK(mismatches == 0);
}

// Total alpha of a layer's raster and its per-pixel distance from another raster, both read in
// DOCUMENT space so rasters of different bounds compare where their ink actually lands.
struct AlphaComparison {
  double ink{0.0};            // sum of `layer` alpha, in whole pixels
  double reference_ink{0.0};  // the same for `reference`
  double difference{0.0};     // sum |layer - reference| / reference_ink
};

AlphaComparison compare_layer_alpha(const patchy::Layer& layer, const patchy::Layer& reference) {
  const auto alpha_at = [](const patchy::Layer& source, int x, int y) -> double {
    const auto& pixels = source.pixels();
    const auto channels = pixels.format().channels;
    const auto local_x = x - source.bounds().x;
    const auto local_y = y - source.bounds().y;
    if (pixels.empty() || (channels != 1U && channels < 4U) || local_x < 0 || local_y < 0 ||
        local_x >= pixels.width() || local_y >= pixels.height()) {
      return 0.0;
    }
    return pixels.pixel(local_x, local_y)[channels == 1U ? 0U : 3U] / 255.0;
  };
  const auto a = layer.bounds();
  const auto b = reference.bounds();
  const auto left = std::min(a.x, b.x);
  const auto top = std::min(a.y, b.y);
  const auto right = std::max(a.x + a.width, b.x + b.width);
  const auto bottom = std::max(a.y + a.height, b.y + b.height);
  AlphaComparison result;
  double difference = 0.0;
  for (int y = top; y < bottom; ++y) {
    for (int x = left; x < right; ++x) {
      const auto ours = alpha_at(layer, x, y);
      const auto theirs = alpha_at(reference, x, y);
      result.ink += ours;
      result.reference_ink += theirs;
      difference += std::abs(ours - theirs);
    }
  }
  result.difference = result.reference_ink > 0.0 ? difference / result.reference_ink : 0.0;
  return result;
}

// Photoshop's Strong anti-aliasing (/AntiAlias 2) draws glyphs heavier than Smooth: PS 2026
// captures of Arial "Hamburgefonts" carry about 23% more ink at 12 px and 5% at 30 px, and the
// Testy repro clip-adjustment.psd ("a", ArialMT 12 px, Strong) lost its weight on every edit
// (card local-019). Committing each layer unchanged must keep Photoshop's weight: Strong within
// 8% of Photoshop's ink and clearly heavier than the Smooth twin, which keeps its own weight, and
// the per-pixel difference below what the unstroked render had (Strong12 0.30, Strong30 0.16,
// type-layer.psd 0.12), so the extra ink lands where Photoshop's does (docs/text-anti-alias.md).
void ui_psd_strong_anti_alias_commit_keeps_photoshop_weight_if_available() {
  const auto pin = patchy::test::local_psd_fixture_path("ps2026_text_antialias/aa_pin.psd");
  patchy::test::skip_unless_exists(pin);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  struct Case {
    const char* needle;
    const char* artifact;
    double max_difference;  // 0: not checked (the Smooth twins)
  };
  const std::array<Case, 4> cases{{
      {"Strong12", "ui_psd_strong_aa_strong12_commit", 0.28},
      {"Smooth12", "ui_psd_strong_aa_smooth12_commit", 0.0},
      {"Strong30", "ui_psd_strong_aa_strong30_commit", 0.15},
      {"Smooth30", "ui_psd_strong_aa_smooth30_commit", 0.0},
  }};
  // Every case is measured and printed before anything is checked, so a failing run still
  // reports the whole table.
  std::array<double, 4> committed_ink{};
  std::array<double, 4> ink_ratio{};
  std::array<double, 4> difference{};
  for (std::size_t i = 0; i < cases.size(); ++i) {
    const auto& entry = cases[i];
    const auto probe = run_photoshop_text_commit_probe(pin, entry.needle, 1.0, entry.artifact, "Arial");
    if (!probe.has_value()) {
      patchy::test::skip("Arial is not available for the fixture's type");
    }
    if (!probe->original_layer.has_value() || !probe->committed_layer.has_value()) {
      return;
    }
    const auto comparison = compare_layer_alpha(*probe->committed_layer, *probe->original_layer);
    committed_ink[i] = comparison.ink;
    ink_ratio[i] = comparison.ink / comparison.reference_ink;
    difference[i] = comparison.difference;
    save_image_artifact(std::string(entry.artifact) + "_patchy_layer",
                        patchy::ui::display_qimage_from_pixel_buffer(probe->committed_layer->pixels()));
    std::printf("  %-9s photoshop ink %.1f at (%d,%d) -> patchy %.1f at (%d,%d) (ratio %.3f), pixel difference %.3f\n",
                entry.needle, comparison.reference_ink, probe->original_layer->bounds().x,
                probe->original_layer->bounds().y, comparison.ink, probe->committed_layer->bounds().x,
                probe->committed_layer->bounds().y, comparison.ink / comparison.reference_ink, comparison.difference);
    std::fflush(stdout);
  }
  // Strong over Smooth, Photoshop: 1.231 at 12 px, 1.055 at 30 px.
  std::printf("  Strong/Smooth ink: 12 px %.3f, 30 px %.3f\n", committed_ink[0] / committed_ink[1],
              committed_ink[2] / committed_ink[3]);
  std::fflush(stdout);

  // The Testy files: the repro (one Strong "a" at 12 px under a clipped Hue/Saturation) and two
  // Strong "A" layers at 30 px whose weight already matched and must stay there.
  struct TestyCase {
    const char* file;
    const char* needle;
    const char* artifact;
    double tolerance;
    double max_difference;
  };
  // clip-adjustment's "a" keeps a pre-existing half-pixel x offset (difference 0.41 either way).
  // The two "A" layers are centred box text tracked +15 whose 32 px frame once laid out 33 px
  // wide (matrix noise), a column right (difference 0.49); position is pinned by
  // ui_psd_tools_small_tracking_centred_glyph_matches_photoshop_if_available.
  const std::array<TestyCase, 3> testy{{
      {"clip-adjustment.psd", "a", "ui_psd_strong_aa_clip_adjustment", 0.12, 0.45},
      {"layers/type-layer.psd", "A", "ui_psd_strong_aa_type_layer", 0.08, 0.10},
      {"transparency/fill-opacity.psd", "A", "ui_psd_strong_aa_fill_opacity", 0.08, 0.10},
  }};
  std::vector<bool> testy_within;
  for (const auto& entry : testy) {
    const auto path =
        patchy::test::local_format_fixture_path("psd-tools", std::string("tests/psd_files/") + entry.file);
    if (!std::filesystem::exists(path)) {
      std::cout << "  note: " << entry.file << " not checked: the psd-tools corpus is not in local-test-fixtures\n";
      continue;
    }
    const auto artifact = std::string(entry.artifact);
    const auto commit_artifact = artifact + "_commit";
    const auto probe = run_photoshop_text_commit_probe(path, entry.needle, 1.0, commit_artifact.c_str(), "Arial");
    if (!probe.has_value() || !probe->original_layer.has_value() || !probe->committed_layer.has_value()) {
      continue;
    }
    const auto comparison = compare_layer_alpha(*probe->committed_layer, *probe->original_layer);
    // The two rasters as images, for the side-by-side comparison on the card.
    save_image_artifact(artifact + "_photoshop_layer",
                        patchy::ui::display_qimage_from_pixel_buffer(probe->original_layer->pixels()));
    save_image_artifact(artifact + "_patchy_layer",
                        patchy::ui::display_qimage_from_pixel_buffer(probe->committed_layer->pixels()));
    std::printf("  %-30s photoshop ink %.1f at (%d,%d) -> patchy %.1f at (%d,%d) (ratio %.3f), pixel difference %.3f\n",
                entry.file, comparison.reference_ink, probe->original_layer->bounds().x,
                probe->original_layer->bounds().y, comparison.ink, probe->committed_layer->bounds().x,
                probe->committed_layer->bounds().y, comparison.ink / comparison.reference_ink, comparison.difference);
    std::fflush(stdout);
    testy_within.push_back(std::abs(comparison.ink / comparison.reference_ink - 1.0) <= entry.tolerance &&
                           comparison.difference <= entry.max_difference);
  }
  for (std::size_t i = 0; i < cases.size(); ++i) {
    CHECK(std::abs(ink_ratio[i] - 1.0) <= 0.08);
    CHECK(cases[i].max_difference <= 0.0 || difference[i] <= cases[i].max_difference);
  }
  CHECK(committed_ink[0] / committed_ink[1] >= 1.12);
  CHECK(committed_ink[2] / committed_ink[3] >= 1.02);
  for (const bool within : testy_within) {
    CHECK(within);
  }
}

// Dungeon Scroll's Game_Screen.psd, the reported repro: point text authored in a much older
// Photoshop, every button under a 0.9 free-transform, headings on the identity transform.
// Editing a layer used to move it, and the two named causes are pinned here:
//   * 'Dungeon:' is Georgia-Italic with /FauxBold true. Faux bold synthesizes weight on the
//     ITALIC face; resolving it to the family's real Bold Italic (which is what folding
//     /FauxBold into the bold flag did) renders a 5px wider typeface and shifts the centered
//     block 2px left. Photoshop's own Character panel likewise shows Italic + Faux Bold, never
//     Bold + Italic, so the options bar must not come up bold either.
//   * 'Jumble' / 'Submit word' render at engine 18 x 0.9 = 16.2px, 'Quit' / 'Pause' at
//     14.44444 x 0.9 = 13.0px. Folding the whole transform scale into an integer QFont pixel
//     size rounded the first group down to 16 and left the second alone -- exactly the reported
//     "the lower buttons move, the upper ones barely do" asymmetry.
// The remaining tolerance is a pixel of grid phase: Photoshop's anchors sit at fractional
// document positions (tx 267.35, ty 305.4) and both rasters land on the whole-pixel grid.
void ui_dungeon_scroll_psd_text_commit_keeps_placement_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("dungeon-scroll-game-screen.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::Georgia);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::BookmanOldStyle);

  // Each probe carries the face its layer is authored in: the +-1px tolerances below only mean
  // anything with that face installed, and entering a session without it raises the Missing
  // Font prompt, which offscreen cannot answer (the suite hangs in the nested dialog loop
  // instead of failing). Georgia ships on Windows and macOS, Bookman Old Style on Windows only,
  // so macOS keeps the heading probe and Linux skips all five.
  struct Probe {
    const char* needle;
    const char* artifact;
    const char* family;
    bool faux_bold;
  };
  const std::array<Probe, 5> probes{{
      {"Dungeon", "ui_dungeon_scroll_heading_commit", "Georgia", true},
      {"Jumble", "ui_dungeon_scroll_jumble_commit", "Bookman Old Style", false},
      {"Submit word", "ui_dungeon_scroll_submit_commit", "Bookman Old Style", false},
      {"Quit", "ui_dungeon_scroll_quit_commit", "Bookman Old Style", false},
      {"Pause", "ui_dungeon_scroll_pause_commit", "Bookman Old Style", false},
  }};
  for (const auto& entry : probes) {
    const auto probe = run_photoshop_text_commit_probe(path, entry.needle, 1.0, entry.artifact, entry.family);
    if (!probe.has_value()) {
      continue;
    }
    std::printf("  %-12s photoshop ink (%d,%d %dx%d) -> patchy ink (%d,%d %dx%d)  d=(%+d,%+d) dsize=(%+d,%+d)\n",
                entry.needle, probe->original_ink.x, probe->original_ink.y, probe->original_ink.width,
                probe->original_ink.height, probe->committed_ink.x, probe->committed_ink.y,
                probe->committed_ink.width, probe->committed_ink.height,
                probe->committed_ink.x - probe->original_ink.x, probe->committed_ink.y - probe->original_ink.y,
                probe->committed_ink.width - probe->original_ink.width,
                probe->committed_ink.height - probe->original_ink.height);
    std::fflush(stdout);
    // Width is the sharp signal: the real Bold Italic face ran +5px on 'Dungeon:', and the
    // rounded-down 16px size ran -1/-2px on the 16.2px buttons. The half-alpha edges are the
    // crisp measure: this CS-era file's raster is a heavier antialiasing than Qt's, and the
    // faint (alpha 12) extent also counted the smear of a glyph drawn at a fractional position,
    // which the per-glyph pixel rounding removed ('Submit word' went 102 -> 101 against 103).
    if (probe->original_layer.has_value() && probe->committed_layer.has_value()) {
      const auto photoshop_span = half_alpha_column_span(*probe->original_layer);
      const auto committed_span = half_alpha_column_span(*probe->committed_layer);
      CHECK(photoshop_span.has_value() && committed_span.has_value());
      if (photoshop_span.has_value() && committed_span.has_value()) {
        std::printf("  %-12s half-alpha columns photoshop %d..%d -> patchy %d..%d\n", entry.needle,
                    photoshop_span->first, photoshop_span->second, committed_span->first, committed_span->second);
        std::fflush(stdout);
        // The 0.25 px heavier Strong stroke (docs/text-anti-alias.md) lifts the faint left-edge
        // pixels of the italic 'S' over half alpha: 'Submit word' starts 2 columns early (361
        // against 363) though its ink width is now closer to Photoshop's (102 against 103).
        CHECK(std::abs(committed_span->first - photoshop_span->first) <= 2);
        CHECK(std::abs(committed_span->second - photoshop_span->second) <= 1);
      }
    }
    CHECK(std::abs(probe->committed_ink.width - probe->original_ink.width) <= 2);
    CHECK(std::abs(probe->committed_ink.height - probe->original_ink.height) <= 1);
    CHECK(std::abs(probe->committed_ink.x - probe->original_ink.x) <= 1);
    CHECK(std::abs(probe->committed_ink.y - probe->original_ink.y) <= 1);
  }

  // Faux bold must NOT come back as the family's bold face: the layer's stored style stays
  // Italic-only and the runs carry the flag on its own v4 column.
  auto document = patchy::psd::DocumentIo::read_file(path);
  bool checked_faux_bold = false;
  std::function<void(const std::vector<patchy::Layer>&)> inspect =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          const auto text = layer.metadata().find(patchy::kLayerMetadataText);
          if (text != layer.metadata().end() && text->second.find("Dungeon") != std::string::npos) {
            const auto bold = layer.metadata().find(patchy::kLayerMetadataTextBold);
            const auto italic = layer.metadata().find(patchy::kLayerMetadataTextItalic);
            CHECK(bold == layer.metadata().end() || bold->second == "false");
            CHECK(italic != layer.metadata().end() && italic->second == "true");
            const auto runs = layer.metadata().find(patchy::kLayerMetadataTextRuns);
            CHECK(runs != layer.metadata().end());
            if (runs != layer.metadata().end()) {
              CHECK(text_runs_version(runs->second) >= 4);
              // start len size bold italic color family leading tracking hscale vscale fauxbold ...
              CHECK(std::count(runs->second.begin(), runs->second.end(), '\n') == 1);
              CHECK(first_text_run_column(runs->second, 11) == "1");
            }
            checked_faux_bold = true;
          }
          inspect(layer.children());
        }
      };
  inspect(document.layers());
  CHECK(checked_faux_bold);
}

// Issue 20, the reporter's own file ("La methode.psd" in Balmoral LET Plain; both live only in
// the gitignored local fixtures, so this skips elsewhere). A connected script face: most glyphs
// start LEFT of the pen (the "\xc3\xa9" by 9 px at this 1011 px size) and the last one overruns its
// advance. The re-render used to clip that ink at the buffer edge, and the ink-to-ink anchoring
// then slid the whole layer left by the clipped amount on an unchanged apply (the "\xc3\xa9" ended in
// a hard vertical cut and hid behind the "M"). Photoshop's stored rasters are the reference:
// (793.998, 700.075) and (1634.951, 709.961) are its anchors, so its rounded line starts are
// (794, 700) and (1635, 710).
void ui_la_methode_psd_text_commit_keeps_glyph_overhang_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("La methode.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::BalmoralLet);
  if (!QFontDatabase::hasFamily(QStringLiteral("Balmoral LET"))) {
    patchy::test::skip("Balmoral LET Plain.ttf is not in local-test-fixtures/fonts");
  }
  // The reader names the face through DirectWrite only when the font is installed system-wide;
  // as an application font it falls to the PostScript-name heuristic ("Balmoral Let Plain"),
  // which the renderer resolves as family "Balmoral Let" + style "Plain". Either way the layer
  // must draw with the real face or the tolerances below mean nothing.
  {
    const auto document = patchy::psd::DocumentIo::read_file(path);
    bool checked = false;
    for (const auto& layer : document.layers()) {
      if (const auto font = layer.metadata().find(patchy::kLayerMetadataTextFont); font != layer.metadata().end()) {
        const auto missing = patchy::ui::missing_text_families_for_layer(layer);
        std::printf("  layer \"%s\": font \"%s\"%s\n", layer.name().c_str(), font->second.c_str(),
                    missing.isEmpty() ? "" : " (MISSING here)");
        if (!missing.isEmpty()) {
          patchy::test::skip("the fixture's face does not resolve on this machine");
        }
        checked = true;
      }
    }
    CHECK(checked);
  }
  struct Probe {
    const char* needle;
    const char* artifact;
    double photoshop_tx;
    double photoshop_ty;
  };
  const std::array<Probe, 2> probes{{
      {"thode", "ui_la_methode_ethode_commit", 1635.0, 710.0},
      {"M", "ui_la_methode_m_commit", 794.0, 700.0},
  }};
  for (const auto& entry : probes) {
    const auto probe =
        run_photoshop_text_commit_probe(path, entry.needle, 0.25, entry.artifact, nullptr, /*commit_cycles*/ 2);
    if (!probe.has_value()) {
      continue;
    }
    std::printf("  %-6s photoshop ink (%d,%d %dx%d) -> patchy ink (%d,%d %dx%d)  d=(%+d,%+d) dsize=(%+d,%+d)\n",
                entry.needle, probe->original_ink.x, probe->original_ink.y, probe->original_ink.width,
                probe->original_ink.height, probe->committed_ink.x, probe->committed_ink.y,
                probe->committed_ink.width, probe->committed_ink.height,
                probe->committed_ink.x - probe->original_ink.x, probe->committed_ink.y - probe->original_ink.y,
                probe->committed_ink.width - probe->original_ink.width,
                probe->committed_ink.height - probe->original_ink.height);
    std::fflush(stdout);
    // Position within a pixel of Photoshop. Size: the whole-percent stretch (H/V 0.96/0.93 is
    // 103.2%, QFont::setStretch takes 103) and the whole-pixel size (1086.61 x 0.93 = 1010.55)
    // both leave their remainder in the render matrix (dominant_run_width_residual and the fold
    // in build_text_render_plan), so DirectWrite lands the "M" at exactly 965x697; the 3 px
    // allowance is for the other font engines' own rounding.
    CHECK(std::abs(probe->committed_ink.x - probe->original_ink.x) <= 1);
    CHECK(std::abs(probe->committed_ink.y - probe->original_ink.y) <= 1);
    CHECK(std::abs(probe->committed_ink.width - probe->original_ink.width) <= 3);
    CHECK(std::abs(probe->committed_ink.height - probe->original_ink.height) <= 3);
    // The second unchanged apply reproduces the first.
    CHECK(probe->cycle_bands.size() == 2U);
    if (probe->cycle_bands.size() == 2U) {
      const auto& first = probe->cycle_bands[0];
      const auto& second = probe->cycle_bands[1];
      CHECK(first.size() == second.size());
      for (std::size_t index = 0; index < std::min(first.size(), second.size()); ++index) {
        CHECK(first[index].top == second[index].top && first[index].bottom == second[index].bottom);
      }
    }
    CHECK(probe->committed_layer.has_value());
    if (!probe->committed_layer.has_value()) {
      continue;
    }
    // Nothing was cut off: the raster keeps a clear margin on every side.
    CHECK(pixel_buffer_border_is_clear(probe->committed_layer->pixels()));
    // The saved TySh anchors the layer at Photoshop's own rounded pen (tx) and baseline (ty),
    // not at the buffer corner that now sits left of the pen.
    patchy::Document saved(3529, 924, patchy::PixelFormat::rgba8());
    saved.add_layer(*probe->committed_layer);
    const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(saved);
    const auto transforms = tysh_transforms_in_psd(bytes);
    CHECK(transforms.size() == 1U);
    if (!transforms.empty()) {
      std::printf("  %-6s saved TySh anchor (%.3f, %.3f), photoshop (%.0f, %.0f)\n", entry.needle, transforms[0][4],
                  transforms[0][5], entry.photoshop_tx, entry.photoshop_ty);
      std::fflush(stdout);
      CHECK(std::abs(transforms[0][4] - entry.photoshop_tx) <= 1.0);
      CHECK(std::abs(transforms[0][5] - entry.photoshop_ty) <= 1.0);
    }
  }
}

// The committed raster must not depend on how the session was viewed or driven: the editor works
// in screen units at the canvas zoom and converts back, and an edit that ends with the original
// text takes the "changed" commit path. Every variant must reproduce the unchanged apply at 100%
// byte for byte (a fractional zoom like the reporter's 223.84% is where a rounding slip shows).
void ui_la_methode_psd_text_commit_is_zoom_and_edit_independent_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("La methode.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::BalmoralLet);
  if (!QFontDatabase::hasFamily(QStringLiteral("Balmoral LET"))) {
    patchy::test::skip("Balmoral LET Plain.ttf is not in local-test-fixtures/fonts");
  }
  {
    const auto document = patchy::psd::DocumentIo::read_file(path);
    for (const auto& layer : document.layers()) {
      if (layer.metadata().contains(patchy::kLayerMetadataTextFont) &&
          !patchy::ui::missing_text_families_for_layer(layer).isEmpty()) {
        patchy::test::skip("the fixture's face does not resolve on this machine");
      }
    }
  }
  const auto same_pixels = [](const patchy::Layer& a, const patchy::Layer& b) {
    if (a.bounds().x != b.bounds().x || a.bounds().y != b.bounds().y || a.pixels().width() != b.pixels().width() ||
        a.pixels().height() != b.pixels().height() || a.pixels().format().channels != b.pixels().format().channels) {
      return false;
    }
    const auto row_bytes = static_cast<std::size_t>(a.pixels().width()) * a.pixels().format().channels;
    for (std::int32_t y = 0; y < a.pixels().height(); ++y) {
      if (std::memcmp(a.pixels().pixel(0, y), b.pixels().pixel(0, y), row_bytes) != 0) {
        return false;
      }
    }
    return true;
  };
  const auto reference =
      run_photoshop_text_commit_probe(path, "thode", 1.0, "ui_la_methode_ethode_zoom_reference");
  if (!reference.has_value() || !reference->committed_layer.has_value()) {
    return;
  }
  struct Variant {
    const char* label;
    double zoom;
    bool edit_and_restore;
  };
  const std::array<Variant, 4> variants{{
      {"zoom 25%", 0.25, false},
      {"zoom 223.84%", 2.2384, false},
      {"zoom 337.5%", 3.375, false},
      {"edit and restore at 100%", 1.0, true},
  }};
  for (const auto& variant : variants) {
    const auto probe = run_photoshop_text_commit_probe(path, "thode", variant.zoom, "ui_la_methode_ethode_zoom_variant",
                                                       nullptr, 1, variant.edit_and_restore);
    if (!probe.has_value() || !probe->committed_layer.has_value()) {
      continue;
    }
    const bool identical = same_pixels(*reference->committed_layer, *probe->committed_layer);
    std::printf("  %-26s ink (%d,%d %dx%d) bounds (%d,%d %dx%d)%s\n", variant.label, probe->committed_ink.x,
                probe->committed_ink.y, probe->committed_ink.width, probe->committed_ink.height,
                probe->committed_layer->bounds().x, probe->committed_layer->bounds().y,
                probe->committed_layer->pixels().width(), probe->committed_layer->pixels().height(),
                identical ? "" : "  DIFFERS from the 100% unchanged apply");
    std::fflush(stdout);
    CHECK(identical);
  }
}

// The LIVE preview while the session is open, not only the commit: issue 20 was first reported as
// "the text shifts as soon as I enter edit mode". At the reporter's fractional zoom the baked
// preview that replaces Photoshop's raster must sit on Photoshop's ink, before and after a real
// edit that ends with the original text.
void ui_la_methode_psd_text_preview_sits_on_photoshop_ink_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("La methode.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::BalmoralLet);
  if (!QFontDatabase::hasFamily(QStringLiteral("Balmoral LET"))) {
    patchy::test::skip("Balmoral LET Plain.ttf is not in local-test-fixtures/fonts");
  }
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  for (const auto& layer : std::as_const(document).layers()) {
    if (layer.metadata().contains(patchy::kLayerMetadataTextFont) &&
        !patchy::ui::missing_text_families_for_layer(layer).isEmpty()) {
      patchy::test::skip("the fixture's face does not resolve on this machine");
    }
    if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
        it != layer.metadata().end() && it->second.find("thode") != std::string::npos) {
      layer_id = layer.id();
    }
  }
  CHECK(layer_id != 0);
  if (layer_id == 0) {
    return;
  }
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("La methode preview"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(2.2384);
  QApplication::processEvents();
  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* original = live_document.find_layer(layer_id);
  CHECK(original != nullptr);
  if (original == nullptr) {
    return;
  }
  const patchy::Layer photoshop = *original;
  const auto photoshop_visible = alpha_pixel_bounds_in_rows(photoshop.pixels(), 0, photoshop.pixels().height());
  const auto photoshop_span = half_alpha_column_span(photoshop);
  CHECK(photoshop_visible.has_value() && photoshop_span.has_value());
  if (!photoshop_visible.has_value() || !photoshop_span.has_value()) {
    return;
  }

  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto bounds = photoshop.bounds();
  const QPoint click_doc(bounds.x + bounds.width / 2, bounds.y + std::min(12, bounds.height / 2));
  const auto hit_point = canvas->widget_position_for_document_point(click_doc);
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(600);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->property("patchy.editingLayerId").toULongLong() == static_cast<qulonglong>(layer_id));

  const auto compare = [&](const char* label) {
    auto* preview = preview_layer_for_editor(live_document, *editor);
    if (preview == nullptr) {
      std::printf("  %-22s no baked preview layer (Photoshop's raster stays on screen)\n", label);
      std::fflush(stdout);
      return;
    }
    const auto visible = alpha_pixel_bounds_in_rows(preview->pixels(), 0, preview->pixels().height());
    const auto span = half_alpha_column_span(*preview);
    CHECK(visible.has_value() && span.has_value());
    if (!visible.has_value() || !span.has_value()) {
      return;
    }
    const int ink_x = preview->bounds().x + visible->left();
    const int ink_y = preview->bounds().y + visible->top();
    const int photoshop_x = photoshop.bounds().x + photoshop_visible->left();
    const int photoshop_y = photoshop.bounds().y + photoshop_visible->top();
    std::printf("  %-22s photoshop ink (%d,%d %dx%d) half-alpha %d..%d -> preview ink (%d,%d %dx%d) half-alpha %d..%d\n",
                label, photoshop_x, photoshop_y, photoshop_visible->width(), photoshop_visible->height(),
                photoshop_span->first, photoshop_span->second, ink_x, ink_y, visible->width(), visible->height(),
                span->first, span->second);
    std::fflush(stdout);
    CHECK(std::abs(ink_x - photoshop_x) <= 1);
    CHECK(std::abs(ink_y - photoshop_y) <= 1);
    CHECK(std::abs(visible->width() - photoshop_visible->width()) <= 1);
    CHECK(std::abs(visible->height() - photoshop_visible->height()) <= 1);
    CHECK(std::abs(span->first - photoshop_span->first) <= 1);
    CHECK(std::abs(span->second - photoshop_span->second) <= 1);
  };
  compare("on entry");

  auto cursor = editor->textCursor();
  cursor.movePosition(QTextCursor::End);
  cursor.insertText(QStringLiteral("x"));
  editor->setTextCursor(cursor);
  QApplication::processEvents();
  process_events_for(400);
  cursor.deletePreviousChar();
  editor->setTextCursor(cursor);
  QApplication::processEvents();
  process_events_for(600);
  compare("after edit + restore");
  save_widget_artifact("ui_la_methode_ethode_preview", *canvas);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(200);
}

patchy::Rect live_document_layer_bounds_for_scroll(patchy::ui::MainWindow& window, patchy::LayerId layer_id) {
  const auto* layer = patchy::ui::MainWindowTestAccess::document(window).find_layer(layer_id);
  return layer != nullptr ? layer->bounds() : patchy::Rect{};
}

// The reporter's own flow at 223.84%: the view scrolled onto the word, the layer's transparency
// loaded as a selection (its marching ants are the reference he compares against), the Type tool
// clicked on the first glyph rather than the layer centre, and the unchanged session applied with
// the Move tool. The preview during the session and the committed raster must both sit on
// Photoshop's ink, and the selection must survive the edit untouched.
void ui_la_methode_psd_text_commit_scrolled_with_selection_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("La methode.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::BalmoralLet);
  if (!QFontDatabase::hasFamily(QStringLiteral("Balmoral LET"))) {
    patchy::test::skip("Balmoral LET Plain.ttf is not in local-test-fixtures/fonts");
  }
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  for (const auto& layer : std::as_const(document).layers()) {
    if (layer.metadata().contains(patchy::kLayerMetadataTextFont) &&
        !patchy::ui::missing_text_families_for_layer(layer).isEmpty()) {
      patchy::test::skip("the fixture's face does not resolve on this machine");
    }
    if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
        it != layer.metadata().end() && it->second.find("thode") != std::string::npos) {
      layer_id = layer.id();
    }
  }
  CHECK(layer_id != 0);
  if (layer_id == 0) {
    return;
  }
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1400, 900);
  window.add_document_session(std::move(document), QStringLiteral("La methode scrolled"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(2.2384);
  QApplication::processEvents();
  auto* horizontal = canvas->findChild<QScrollBar*>(QStringLiteral("canvasHorizontalScrollBar"));
  auto* vertical = canvas->findChild<QScrollBar*>(QStringLiteral("canvasVerticalScrollBar"));
  CHECK(horizontal != nullptr && vertical != nullptr);
  if (horizontal == nullptr || vertical == nullptr) {
    return;
  }
  // Roughly the reporter's screenshot: the "\xc3\xa9tho" part of the word fills the view, with
  // the accent of the first glyph a third of the way in from the left edge.
  {
    const auto text_bounds = live_document_layer_bounds_for_scroll(window, layer_id);
    const QPointF focus(text_bounds.x + 70.0, text_bounds.y + text_bounds.height * 0.55);
    const auto at = canvas->widget_position_f(focus);
    horizontal->setValue(horizontal->value() + static_cast<int>(std::lround(at.x() - canvas->width() / 3.0)));
    vertical->setValue(vertical->value() + static_cast<int>(std::lround(at.y() - canvas->height() / 2.0)));
    QApplication::processEvents();
    process_events_for(100);
  }
  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* original = live_document.find_layer(layer_id);
  CHECK(original != nullptr);
  if (original == nullptr) {
    return;
  }
  const patchy::Layer photoshop = *original;
  const auto photoshop_visible = alpha_pixel_bounds_in_rows(photoshop.pixels(), 0, photoshop.pixels().height());
  const auto photoshop_span = half_alpha_column_span(photoshop);
  CHECK(photoshop_visible.has_value() && photoshop_span.has_value());
  if (!photoshop_visible.has_value() || !photoshop_span.has_value()) {
    return;
  }
  const int photoshop_x = photoshop.bounds().x + photoshop_visible->left();
  const int photoshop_y = photoshop.bounds().y + photoshop_visible->top();

  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Load Layer Transparency"))->trigger();
  QApplication::processEvents();
  process_events_for(100);
  CHECK(canvas->has_selection());
  const auto selection_before = canvas->selected_document_region();
  // A 2 px black stroke of that selection on a new layer: the outline the reporter compares the
  // re-rendered glyphs against (his "Layer 3").
  require_action_by_text(window, QStringLiteral("New Layer"))->trigger();
  QApplication::processEvents();
  process_events_for(100);
  const auto stroke_layer_id = live_document.active_layer_id();
  CHECK(stroke_layer_id.has_value() && *stroke_layer_id != layer_id);
  accept_stroke_selection_dialog(2, QStringLiteral("center"), QColor(Qt::black));
  require_action_by_text(window, QStringLiteral("Stroke Selection..."))->trigger();
  QApplication::processEvents();
  process_events_for(300);
  if (stroke_layer_id.has_value()) {
    auto* stroke_layer = live_document.find_layer(*stroke_layer_id);
    CHECK(stroke_layer != nullptr && !stroke_layer->pixels().empty());
  }
  live_document.set_active_layer(layer_id);

  const auto report = [&](const char* label, const patchy::Layer& layer) {
    const auto visible = alpha_pixel_bounds_in_rows(layer.pixels(), 0, layer.pixels().height());
    const auto span = half_alpha_column_span(layer);
    CHECK(visible.has_value() && span.has_value());
    if (!visible.has_value() || !span.has_value()) {
      return;
    }
    const int ink_x = layer.bounds().x + visible->left();
    const int ink_y = layer.bounds().y + visible->top();
    std::printf("  %-22s photoshop ink (%d,%d %dx%d) half-alpha %d..%d -> patchy ink (%d,%d %dx%d) half-alpha %d..%d\n",
                label, photoshop_x, photoshop_y, photoshop_visible->width(), photoshop_visible->height(),
                photoshop_span->first, photoshop_span->second, ink_x, ink_y, visible->width(), visible->height(),
                span->first, span->second);
    std::fflush(stdout);
    CHECK(std::abs(ink_x - photoshop_x) <= 1);
    CHECK(std::abs(ink_y - photoshop_y) <= 1);
    CHECK(std::abs(visible->width() - photoshop_visible->width()) <= 1);
    CHECK(std::abs(visible->height() - photoshop_visible->height()) <= 1);
    CHECK(std::abs(span->first - photoshop_span->first) <= 1);
    CHECK(std::abs(span->second - photoshop_span->second) <= 1);
  };

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  // On the accent of the "\xc3\xa9": the first glyph, well left of the layer centre.
  const auto bounds = photoshop.bounds();
  const QPointF click_doc(bounds.x + 70.0, bounds.y + bounds.height * 0.55);
  const auto hit_point = canvas->widget_position_f(click_doc).toPoint();
  std::printf("  click at document (%.0f,%.0f) -> widget (%d,%d), viewport %dx%d\n", click_doc.x(), click_doc.y(),
              hit_point.x(), hit_point.y(), canvas->width(), canvas->height());
  std::fflush(stdout);
  CHECK(QRect(0, 0, canvas->width(), canvas->height()).contains(hit_point));
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(600);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->property("patchy.editingLayerId").toULongLong() == static_cast<qulonglong>(layer_id));
  if (auto* preview = preview_layer_for_editor(live_document, *editor); preview != nullptr) {
    report("preview on entry", *preview);
  } else {
    std::printf("  preview on entry       no baked preview layer (Photoshop's raster stays on screen)\n");
    std::fflush(stdout);
  }
  save_widget_artifact("ui_la_methode_scrolled_session", *canvas);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(200);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  auto* committed = live_document.find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return;
  }
  report("committed", *committed);
  CHECK(canvas->has_selection());
  CHECK(canvas->selected_document_region() == selection_before);
  save_widget_artifact("ui_la_methode_scrolled_commit", *canvas);
  // The same view with the selection dropped, so only the stroke layer outlines the glyphs.
  if (auto* deselect = window.findChild<QAction*>(QStringLiteral("editDeselectAction")); deselect != nullptr) { deselect->trigger(); }
  QApplication::processEvents();
  process_events_for(200);
  save_widget_artifact("ui_la_methode_scrolled_commit_no_ants", *canvas);
}

// The scripting API's `layer.text` setter retypes the whole layer through the same session the
// Type tool uses, so an unchanged assignment must commit the same raster as the interactive
// unchanged apply above. It used to delete the text before inserting the new value, which left
// the inserted run with only the session's fallback font: the exact fractional size and the
// Character-panel glyph scales (V 0.93 here) were dropped, the "M" re-rendered 1004x749 instead
// of 964x697 (Photoshop 965x697) and the saved TySh baseline landed at 745 instead of 700.
void ui_la_methode_script_text_setter_matches_interactive_commit_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("La methode.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::BalmoralLet);
  if (!QFontDatabase::hasFamily(QStringLiteral("Balmoral LET"))) {
    patchy::test::skip("Balmoral LET Plain.ttf is not in local-test-fixtures/fonts");
  }
  {
    const auto document = patchy::psd::DocumentIo::read_file(path);
    for (const auto& layer : document.layers()) {
      if (layer.metadata().contains(patchy::kLayerMetadataTextFont) &&
          !patchy::ui::missing_text_families_for_layer(layer).isEmpty()) {
        patchy::test::skip("the fixture's face does not resolve on this machine");
      }
    }
  }
  const auto interactive =
      run_photoshop_text_commit_probe(path, "M", 0.25, "ui_la_methode_m_interactive_reference");
  if (!interactive.has_value()) {
    return;
  }

  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  for (const auto& layer : std::as_const(document).layers()) {
    if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
        it != layer.metadata().end() && it->second == "M") {
      layer_id = layer.id();
    }
  }
  CHECK(layer_id != 0);
  if (layer_id == 0) {
    return;
  }
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("La methode script"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(0.25);
  QApplication::processEvents();

  auto& host = window.script_engine_host();
  patchy::ui::ScriptEngineHost::RunOptions options;
  options.name = QStringLiteral("la-methode-recommit");
  (void)host.run_source(QStringLiteral(R"JS(
    var doc = app.activeDocument;
    var target = null;
    for (var i = 0; i < doc.layers.length; ++i) {
      if (doc.layers[i].isText && doc.layers[i].text == 'M') {
        target = doc.layers[i];
      }
    }
    target.text = target.text;
    console.log('recommitted=' + (target.text == 'M'));
  )JS"), std::move(options));
  QElapsedTimer timer;
  timer.start();
  while (host.run_active() && timer.elapsed() < 30000) {
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 20);
  }
  QApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 20);
  CHECK(!host.run_active());
  CHECK(!host.last_run_had_error());
  bool recommitted = false;
  for (const auto& line : host.message_backlog()) {
    recommitted = recommitted || line.contains(QStringLiteral("recommitted=true"));
  }
  CHECK(recommitted);

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* committed = std::as_const(live_document).find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return;
  }
  CHECK(committed->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
  const auto visible = alpha_pixel_bounds_in_rows(committed->pixels(), 0, committed->pixels().height());
  CHECK(visible.has_value());
  if (!visible.has_value()) {
    return;
  }
  const patchy::Rect scripted_ink{committed->bounds().x + visible->left(), committed->bounds().y + visible->top(),
                                  visible->width(), visible->height()};
  std::printf("  M      interactive ink (%d,%d %dx%d) -> scripted ink (%d,%d %dx%d)\n",
              interactive->committed_ink.x, interactive->committed_ink.y, interactive->committed_ink.width,
              interactive->committed_ink.height, scripted_ink.x, scripted_ink.y, scripted_ink.width,
              scripted_ink.height);
  std::fflush(stdout);
  // The two sessions commit the same layout: the same size, glyph scales and pen.
  CHECK(std::abs(scripted_ink.x - interactive->committed_ink.x) <= 1);
  CHECK(std::abs(scripted_ink.y - interactive->committed_ink.y) <= 1);
  CHECK(std::abs(scripted_ink.width - interactive->committed_ink.width) <= 1);
  CHECK(std::abs(scripted_ink.height - interactive->committed_ink.height) <= 1);
  CHECK(pixel_buffer_border_is_clear(committed->pixels()));
  // And the saved TySh keeps Photoshop's baseline (ty 700), not the unscaled 745.
  patchy::Document saved(3529, 924, patchy::PixelFormat::rgba8());
  saved.add_layer(*committed);
  const auto transforms = tysh_transforms_in_psd(patchy::psd::DocumentIo::write_layered_rgb8(saved));
  CHECK(transforms.size() == 1U);
  if (!transforms.empty()) {
    std::printf("  M      scripted TySh anchor (%.3f, %.3f), photoshop (794, 700)\n", transforms[0][4],
                transforms[0][5]);
    std::fflush(stdout);
    CHECK(std::abs(transforms[0][4] - 794.0) <= 1.0);
    CHECK(std::abs(transforms[0][5] - 700.0) <= 1.0);
  }
}

// psd-tools' layer_effects.psd (card local-018): eleven Arial Black 62.5px lines with FauxBold,
// one layer style each, written by Photoshop CC 2017. The old 0.03 em faux bold ran the long
// lines 2-6px past Photoshop's ink ("Gradient Overlay" to half-alpha column 703 against 698) and
// 2px taller. With 0.027 em and the 1px stroke cap the lines end within 2px of the file's raster,
// in both directions from line to line (Photoshop 2026's own faux bold captures are the exact
// pin: ui_faux_bold_widening_matches_photoshop_captures).
void ui_layer_effects_psd_faux_bold_commit_matches_photoshop_if_available() {
  const auto path = patchy::test::local_format_fixture_path("psd-tools/tests/psd_files", "layer_effects.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::ArialBlack);
  struct Probe {
    const char* needle;
    const char* artifact;
  };
  const std::array<Probe, 4> probes{{
      {"Gradient Overlay", "ui_layer_effects_gradient_overlay_commit"},
      {"Pattern Overlay", "ui_layer_effects_pattern_overlay_commit"},
      {"Drop Shadow", "ui_layer_effects_drop_shadow_commit"},
      {"Outer Glow", "ui_layer_effects_outer_glow_commit"},
  }};
  for (const auto& entry : probes) {
    const auto probe = run_photoshop_text_commit_probe(path, entry.needle, 1.0, entry.artifact, "Arial Black");
    if (!probe.has_value()) {
      continue;
    }
    std::printf("  %-16s photoshop ink (%d,%d %dx%d) -> patchy ink (%d,%d %dx%d)\n", entry.needle,
                probe->original_ink.x, probe->original_ink.y, probe->original_ink.width, probe->original_ink.height,
                probe->committed_ink.x, probe->committed_ink.y, probe->committed_ink.width,
                probe->committed_ink.height);
    std::fflush(stdout);
    CHECK(probe->original_layer.has_value() && probe->committed_layer.has_value());
    if (probe->original_layer.has_value() && probe->committed_layer.has_value()) {
      const auto photoshop_span = half_alpha_column_span(*probe->original_layer);
      const auto committed_span = half_alpha_column_span(*probe->committed_layer);
      CHECK(photoshop_span.has_value() && committed_span.has_value());
      if (photoshop_span.has_value() && committed_span.has_value()) {
        std::printf("  %-16s half-alpha columns photoshop %d..%d -> patchy %d..%d\n", entry.needle,
                    photoshop_span->first, photoshop_span->second, committed_span->first, committed_span->second);
        std::fflush(stdout);
        CHECK(std::abs(committed_span->first - photoshop_span->first) <= 1);
        CHECK(std::abs(committed_span->second - photoshop_span->second) <= 2);
      }
    }
    CHECK(std::abs(probe->committed_ink.width - probe->original_ink.width) <= 2);
    CHECK(std::abs(probe->committed_ink.height - probe->original_ink.height) <= 1);
    CHECK(std::abs(probe->committed_ink.x - probe->original_ink.x) <= 1);
    CHECK(std::abs(probe->committed_ink.y - probe->original_ink.y) <= 1);
  }
}

// The reported UI symptom on the same file: clicking into 'Dungeon:' came up Bold + Italic,
// while Photoshop shows Italic with Faux Bold ticked in the Character panel.
void ui_dungeon_scroll_faux_bold_reads_as_faux_not_bold_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("dungeon-scroll-game-screen.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::Georgia);

  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_heading =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second.find("Dungeon") != std::string::npos) {
              layer_id = layer.id();
              found = true;
            }
          }
          find_heading(layer.children());
        }
      };
  find_heading(document.layers());
  CHECK(found);
  if (!found) {
    return;
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Dungeon Scroll"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* layer = live_document.find_layer(layer_id);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  const auto bounds = layer->bounds();
  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  accept_missing_psd_text_font_warning_if_present();
  patchy::ui::MainWindowTestAccess::add_text_at(
      window, QPoint(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2));
  QApplication::processEvents();
  process_events_for(250);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->property("patchy.editingLayerId").toULongLong() == static_cast<qulonglong>(layer_id));

  // The imported run is the real Italic face with faux bold on top: the style picker shows the
  // face, and the synthetic embolden lives in the Character panel checkbox below.
  auto* style_combo = window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
  CHECK(style_combo != nullptr);
  if (style_combo != nullptr) {
    CHECK(style_combo->currentData().toString().compare(QStringLiteral("Italic"), Qt::CaseInsensitive) == 0);
  }

  auto* character_button = window.findChild<QPushButton*>(QStringLiteral("textCharacterButton"));
  CHECK(character_button != nullptr);
  if (character_button == nullptr) {
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    return;
  }
  // The panel runs a nested non-modal loop; drive the check from a queued lambda.
  bool checked_panel = false;
  QTimer::singleShot(0, guarded([&window, &checked_panel] {
    auto* dialog = window.findChild<QDialog*>(QStringLiteral("textCharacterDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* faux_bold = dialog->findChild<QAbstractButton*>(QStringLiteral("textCharacterFauxBold"));
    CHECK(faux_bold != nullptr);
    if (faux_bold != nullptr) {
      CHECK(faux_bold->isEnabled());
      CHECK(faux_bold->isChecked());
      checked_panel = true;
    }
    dialog->reject();
  }));
  character_button->click();
  QApplication::processEvents();
  CHECK(checked_panel);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);

  // Applying the session rewrites the layer from the editor's formats: faux bold has to come
  // back out as the v4 column, or the next edit would silently drop it.
  auto* committed = live_document.find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return;
  }
  const auto committed_runs = committed->metadata().find(patchy::kLayerMetadataTextRuns);
  CHECK(committed_runs != committed->metadata().end());
  if (committed_runs != committed->metadata().end()) {
    CHECK(text_runs_version(committed_runs->second) >= 4);
    CHECK(first_text_run_column(committed_runs->second, 11) == "1");
  }
  const auto committed_bold = committed->metadata().find(patchy::kLayerMetadataTextBold);
  CHECK(committed_bold == committed->metadata().end() || committed_bold->second == "false");
}

void ui_restaurant_menu_box_text_edit_commit_keeps_leading_if_available() {
  // The CHICKEN card: BOX text with a tight fixed leading on the headline (4.2135 engine units
  // -- smaller than the em, lines overlap by design), an empty spacer line (size 6, leading
  // 1.6), and an auto-leading description (8.71466 -> advances of 1.2 x 8.71 x 3.202 = ~33.5
  // px). Box sessions keep Photoshop's raster on an unchanged apply, so the probe types and
  // deletes a character to force a re-render of identical text. The description face
  // (OpenSans) is not installed, so wrapping can differ from the author's -- the assertions
  // pin the size-driven invariants: the description advance (auto leading depends only on the
  // size) and the headline's height (Candara-Bold is installed).
  const auto path = patchy::test::local_psd_fixture_path("restaurant-menu-inside.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::Candara);

  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  patchy::Rect layer_bounds{};
  std::vector<AlphaRowBand> original_bands;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_chicken =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second.find("CHICKEN") != std::string::npos) {
              layer_id = layer.id();
              layer_bounds = layer.bounds();
              original_bands = alpha_row_bands(layer.pixels());
              for (auto& band : original_bands) {
                band.top += layer.bounds().y;
                band.bottom += layer.bounds().y;
              }
              found = true;
            }
          }
          find_chicken(layer.children());
        }
      };
  find_chicken(document.layers());
  CHECK(found);
  if (!found) {
    return;
  }
  CHECK(original_bands.size() >= 3);
  // The band assertions below are measured off Candara-Bold's ascender (the headline run), so
  // they need that face; it is a stock Windows font with no macOS/Linux equivalent.
  skip_without_font_face(QStringLiteral("Candara"), "restaurant-menu-inside.psd headline face");

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Chicken Card"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(0.5);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint click_doc(layer_bounds.x + layer_bounds.width / 2, layer_bounds.y + 10);
  const auto hit_point = canvas->widget_position_for_document_point(click_doc);
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->property("patchy.editingLayerId").toULongLong() == static_cast<qulonglong>(layer_id));
  // Type + delete: the text is unchanged but the session is marked edited, so applying
  // re-renders through Patchy's engine instead of keeping the source raster.
  auto cursor = editor->textCursor();
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  cursor.insertText(QStringLiteral("x"));
  QApplication::processEvents();
  cursor.deletePreviousChar();
  QApplication::processEvents();
  process_events_for(300);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

  auto* committed = live_document.find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return;
  }
  CHECK(committed->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
  auto committed_bands = alpha_row_bands(committed->pixels());
  for (auto& band : committed_bands) {
    band.top += committed->bounds().y;
    band.bottom += committed->bounds().y;
  }
  save_widget_artifact("ui_restaurant_menu_chicken_box_commit", *canvas);
  std::printf("  chicken: original raster %dx%d at (%d,%d), committed %dx%d at (%d,%d)\n",
              layer_bounds.width, layer_bounds.height, layer_bounds.x, layer_bounds.y,
              committed->pixels().width(), committed->pixels().height(), committed->bounds().x,
              committed->bounds().y);
  for (std::size_t i = 0; i < std::max(original_bands.size(), committed_bands.size()); ++i) {
    std::printf("    band %zu: orig %s committed %s\n", i,
                i < original_bands.size()
                    ? QStringLiteral("[%1,%2)").arg(original_bands[i].top).arg(original_bands[i].bottom).toUtf8().constData()
                    : "-",
                i < committed_bands.size()
                    ? QStringLiteral("[%1,%2)").arg(committed_bands[i].top).arg(committed_bands[i].bottom).toUtf8().constData()
                    : "-");
  }
  CHECK(committed_bands.size() == original_bands.size());
  if (committed_bands.size() != original_bands.size()) {
    return;
  }
  // Band bottoms ride the baselines. The box first baseline uses this machine's Candara-Bold
  // sTypoAscender while the author's raster reflects their font-era metrics, so allow a few
  // px; the glyph heights themselves are substitute-dependent and are not compared.
  for (std::size_t i = 0; i < original_bands.size(); ++i) {
    CHECK(std::abs(committed_bands[i].bottom - original_bands[i].bottom) <= 8);
  }
  CHECK(std::abs(committed_bands[0].top - original_bands[0].top) <= 14);
  // Description advances: auto leading = 1.2 x 8.71466 engine units x 3.202 = ~33.5 px,
  // independent of the substituted face.
  for (std::size_t i = 2; i < committed_bands.size(); ++i) {
    const auto advance = committed_bands[i].bottom - committed_bands[i - 1].bottom;
    CHECK(std::abs(advance - 34) <= 3);
  }
}

void ui_psd_sheared_point_text_edit_lands_on_glyphs() {
  // Regression (reported repro): mow_master.psd is a Photoshop CS-era file whose TySh descriptor
  // has no bounds/boundingBox fields.  Its sheared, center-justified "buttons" menu layer
  // therefore had no local glyph rect to align with, and the edit session fell back to the raw
  // transform origin -- the line-1 center anchor at the text baseline, ~(590, 277) -- while the
  // baked glyphs start at ~(547, 251).  The edit rect appeared off the text, and committing moved
  // the text to the wrong spot.  The document-space fallback pins the re-rendered glyphs to the
  // imported raster's visible bounds instead.
  const auto path = patchy::test::local_psd_fixture_path("mow_master.psd");
  patchy::test::skip_unless_exists(path);
  // The layer uses Arial Black.  ariblk.ttf's typographic family is "Arial" (subfamily "Black"),
  // so the offscreen FreeType database exposes it as a style of Arial rather than as an
  // "Arial Black" family; available_text_family_style_match() resolves that, so registering the
  // file is enough for the installed-font path (no substitution warning).  If the font is absent
  // the substitution path runs instead -- the first line's middle and the visible top hold either
  // way, because they are where Photoshop's anchor puts them for any face.
  register_test_fonts(TestFontRole::ArialBlack);
  const bool arial_black_available =
      QFontDatabase::families().contains(QStringLiteral("Arial Black")) ||
      QFontDatabase::styles(QStringLiteral("Arial")).contains(QStringLiteral("Black"));
  auto document = patchy::psd::DocumentIo::read_file(path);

  patchy::Rect text_bounds{};
  patchy::LayerId buttons_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_buttons =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found && layer.name() == "buttons" && layer.visible() &&
              layer.metadata().contains(patchy::kLayerMetadataText)) {
            text_bounds = layer.bounds();
            buttons_id = layer.id();
            found = true;
          }
          find_buttons(layer.children());
        }
      };
  find_buttons(document.layers());
  CHECK(found);
  if (!found) {
    return;  // fixture layout changed; nothing to assert against
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Mow Master Menu"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* buttons_before = live_document.find_layer(buttons_id);
  CHECK(buttons_before != nullptr);
  const auto source_pixels = std::as_const(*buttons_before).pixels();
  const auto source_visible =
      alpha_pixel_bounds_in_rows(buttons_before->pixels(), 0, buttons_before->pixels().height());
  CHECK(source_visible.has_value());
  if (!source_visible.has_value()) {
    return;
  }
  const QRect source_doc(text_bounds.x + source_visible->left(), text_bounds.y + source_visible->top(),
                         source_visible->width(), source_visible->height());
  const auto source_center_x = source_doc.left() + source_doc.width() / 2.0;

  live_document.set_active_layer(buttons_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint click_doc(source_doc.left() + source_doc.width() / 2, source_doc.top() + 16);
  // Record whether the missing-font warning appeared (and accept it so the test can proceed
  // when the font genuinely is unavailable).
  auto missing_font_dialog_seen = std::make_shared<bool>(false);
  QTimer::singleShot(0, [missing_font_dialog_seen] {
    auto* dialog = find_top_level_dialog(QStringLiteral("missingTextFontDialog"));
    if (dialog == nullptr) {
      return;
    }
    *missing_font_dialog_seen = true;
    answer_missing_font_question(*dialog, true);
  });
  send_mouse(*canvas, QEvent::MouseButtonPress, canvas->widget_position_for_document_point(click_doc),
             Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, canvas->widget_position_for_document_point(click_doc),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->toPlainText().contains(QStringLiteral("Options")));
  // The session shows the live render from entry (no waiting for the first keystroke).
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  save_widget_artifact("ui_mow_master_buttons_editing", *canvas);

  auto cursor = editor->textCursor();
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  cursor.insertText(QStringLiteral("!"));
  QApplication::processEvents();
  process_events_for(300);

  // The live preview must land on the imported glyphs, not at the raw transform origin (which is
  // ~42px right of and ~26px below the visible glyph top for this layer).  The block is
  // center-justified, so the first line's middle and top stay regardless of the face used. The
  // block's own middle does not: the other lines start with 4 to 13 spaces, which are narrower in a
  // substituted face and take their letters left (11 px without Arial Black).
  const auto first_line_middle = [](const patchy::PixelBuffer& pixels, int left) -> std::optional<double> {
    const auto bands = alpha_row_bands(pixels);
    const auto ink = bands.size() != 5
                         ? std::nullopt
                         : alpha_pixel_bounds_in_rows(pixels, bands.front().top, bands.front().bottom);
    return ink.has_value() ? std::optional(left + ink->left() + ink->width() / 2.0) : std::nullopt;
  };
  const auto source_middle = first_line_middle(source_pixels, text_bounds.x);
  const auto keeps_first_line_middle = [&](const patchy::Layer& layer) {
    const auto middle = first_line_middle(layer.pixels(), layer.bounds().x);
    return source_middle.has_value() && middle.has_value() && std::abs(*middle - *source_middle) <= 2.0;
  };
  if (auto* preview = preview_layer_for_editor(live_document, *editor); preview != nullptr) {
    const auto preview_visible =
        alpha_pixel_bounds_in_rows(preview->pixels(), 0, preview->pixels().height());
    CHECK(preview_visible.has_value());
    if (preview_visible.has_value()) {
      CHECK(keeps_first_line_middle(*preview));
      if (arial_black_available) {
        const auto preview_center_x = preview->bounds().x + preview_visible->left() +
                                      preview_visible->width() / 2.0;
        CHECK(std::abs(preview_center_x - source_center_x) <= 10.0);
      }
      CHECK(std::abs(preview->bounds().y + preview_visible->top() - source_doc.top()) <= 8);
    }
  }

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(100);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  save_widget_artifact("ui_mow_master_buttons_committed", *canvas);

  // Safe to assert dialog behavior now that the editor is closed (a failing CHECK while an inline
  // editor is alive aborts during unwind).  Registering ariblk.ttf must satisfy the availability
  // check through the family+style resolution -- no substitution warning.
  if (arial_black_available) {
    CHECK(!*missing_font_dialog_seen);
  }

  auto* buttons_after = live_document.find_layer(buttons_id);
  CHECK(buttons_after != nullptr);
  if (buttons_after == nullptr) {
    return;
  }
  // The PSD's own layer name is not auto-derived from the text, so the commit must keep it.
  CHECK(buttons_after->name() == "buttons");
  const auto committed_visible =
      alpha_pixel_bounds_in_rows(buttons_after->pixels(), 0, buttons_after->pixels().height());
  CHECK(committed_visible.has_value());
  if (!committed_visible.has_value()) {
    return;
  }
  const QRect committed_doc(buttons_after->bounds().x + committed_visible->left(),
                            buttons_after->bounds().y + committed_visible->top(),
                            committed_visible->width(), committed_visible->height());
  // The committed glyphs stay where the preview had them: the first line's middle and the visible top.
  CHECK(keeps_first_line_middle(*buttons_after));
  if (arial_black_available) {
    CHECK(std::abs(committed_doc.left() + committed_doc.width() / 2.0 - source_center_x) <= 10.0);
  }
  CHECK(std::abs(committed_doc.top() - source_doc.top()) <= 8);
}

void ui_duke_psd_text_runs_survive_reedit() {
  // Regression (reported repro): Duke nukem mobile.psd is a 2004-era file whose text uses \x03
  // control characters as line terminators -- the "I did all the programming..." layer's text
  // BEGINS with one, importing as a leading blank line.  Committing stored the layer text
  // trimmed() while the rich-text/paragraph runs kept full-document offsets, so the next edit
  // session applied every run shifted: colors/sizes broke mid-word and selection highlights
  // landed off the glyphs.  The text is now stored untrimmed and the rasterizer builds from the
  // same plain-text + runs construction the editor and caret layout use, so an edit/apply cycle
  // must be a fixed point: applying twice with no text change leaves metadata, bounds, and pixels
  // identical.
  const auto path = patchy::test::local_psd_fixture_path("Duke nukem mobile.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);

  patchy::Rect text_bounds{};
  patchy::LayerId body_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_body =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() &&
                it->second.find("I did all the programming") != std::string::npos && layer.visible()) {
              text_bounds = layer.bounds();
              body_id = layer.id();
              found = true;
            }
          }
          find_body(layer.children());
        }
      };
  find_body(document.layers());
  if (!found) {
    return;  // fixture layout changed; nothing to assert against
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Duke Text Reedit"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(0.25);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* body_before = live_document.find_layer(body_id);
  CHECK(body_before != nullptr);
  if (body_before == nullptr) {
    return;
  }
  const auto import_text = QString::fromStdString(body_before->metadata().at(patchy::kLayerMetadataText));
  // The PSD's leading \x03 imports as a leading blank line; it must survive the whole cycle.
  CHECK(import_text.startsWith(QLatin1Char('\n')));

  const auto metadata_value = [&live_document, body_id](const char* key) {
    auto* layer = live_document.find_layer(body_id);
    if (layer == nullptr) {
      return QString();
    }
    const auto found_value = layer->metadata().find(key);
    return found_value != layer->metadata().end() ? QString::fromStdString(found_value->second) : QString();
  };

  const auto run_session = [&](const char* artifact_name) {
    live_document.set_active_layer(body_id);
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    const QPoint click_doc(text_bounds.x + text_bounds.width / 2, text_bounds.y + text_bounds.height / 2);
    const auto hit_point = canvas->widget_position_for_document_point(click_doc);
    accept_missing_psd_text_font_warning_if_present();
    send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    process_events_for(250);
    auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return false;
    }
    CHECK(editor->toPlainText().contains(QStringLiteral("I did all the programming")));
    // The session shows the live render from entry, so selection/caret geometry (computed from
    // Patchy's layout) matches the on-screen glyphs even before the first keystroke.
    CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
    CHECK(editor->property("patchy.previewPaintsText").toBool());
    CHECK(preview_layer_for_editor(live_document, *editor) != nullptr);
    if (artifact_name != nullptr) {
      save_widget_artifact(artifact_name, *canvas);
    }
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    process_events_for(120);
    CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
    return true;
  };

  if (!run_session("ui_duke_text_first_apply")) {
    return;
  }
  auto* body_first = live_document.find_layer(body_id);
  CHECK(body_first != nullptr);
  if (body_first == nullptr) {
    return;
  }
  const auto text_first = metadata_value(patchy::kLayerMetadataText);
  const auto runs_first = metadata_value(patchy::kLayerMetadataTextRuns);
  const auto paragraph_runs_first = metadata_value(patchy::kLayerMetadataTextParagraphRuns);
  const auto bounds_first = body_first->bounds();
  const std::vector<std::uint8_t> pixels_first(body_first->pixels().data().begin(),
                                               body_first->pixels().data().end());
  // The committed text keeps the leading blank line so the run offsets stay valid.
  CHECK(text_first.startsWith(QLatin1Char('\n')));
  CHECK(metadata_value(patchy::kLayerMetadataTextRasterStatus) == QStringLiteral("patchy_raster"));

  if (!run_session("ui_duke_text_second_apply")) {
    return;
  }
  auto* body_second = live_document.find_layer(body_id);
  CHECK(body_second != nullptr);
  if (body_second == nullptr) {
    return;
  }
  // The corruption detector: re-applying with no text change must leave the stored text and run
  // offsets identical (the trim bug shifted every run here).
  CHECK(metadata_value(patchy::kLayerMetadataText) == text_first);
  CHECK(metadata_value(patchy::kLayerMetadataTextRuns) == runs_first);
  CHECK(metadata_value(patchy::kLayerMetadataTextParagraphRuns) == paragraph_runs_first);
  std::printf("  duke body: first apply %dx%d at (%d,%d) -> second %dx%d at (%d,%d)\n", bounds_first.width,
              bounds_first.height, bounds_first.x, bounds_first.y, body_second->bounds().width,
              body_second->bounds().height, body_second->bounds().x, body_second->bounds().y);
  std::fflush(stdout);
  // The first apply hands the layer from Photoshop's raster to Patchy's renderer: this box layer
  // drops the one-time metric calibration that squeezed the layout toward Photoshop's raster, so
  // the second apply may reflow slightly (a couple percent).  Stay in the neighborhood.  The
  // fixture's face (FuturaLT-ExtraBold) is installed nowhere, so what reflows is the substitute:
  // Windows keeps its measured 64/32 px, and the platforms whose substitute is not Windows' get a
  // tenth of the block instead (macOS moved 102 px, Linux 127).  This bound is the coarse guard;
  // the fixed point below -- identical metadata and a byte-identical third apply -- is the
  // assertion that catches a real regression.
#if defined(Q_OS_WIN)
  const int max_reflow_x = 64;
  const int max_reflow_y = 32;
#else
  const int max_reflow_x = std::max(64, bounds_first.width / 10);
  const int max_reflow_y = std::max(32, bounds_first.height / 10);
#endif
  CHECK(std::abs(body_second->bounds().x - bounds_first.x) <= max_reflow_x);
  CHECK(std::abs(body_second->bounds().y - bounds_first.y) <= max_reflow_y);
  const auto bounds_second = body_second->bounds();
  const std::vector<std::uint8_t> pixels_second(body_second->pixels().data().begin(),
                                                body_second->pixels().data().end());

  // ...and be byte-for-byte identical on the next apply.
  if (!run_session(nullptr)) {
    return;
  }
  auto* body_third = live_document.find_layer(body_id);
  CHECK(body_third != nullptr);
  if (body_third == nullptr) {
    return;
  }
  CHECK(metadata_value(patchy::kLayerMetadataText) == text_first);
  CHECK(metadata_value(patchy::kLayerMetadataTextRuns) == runs_first);
  CHECK(body_third->bounds().x == bounds_second.x);
  CHECK(body_third->bounds().y == bounds_second.y);
  CHECK(body_third->bounds().width == bounds_second.width);
  CHECK(body_third->bounds().height == bounds_second.height);
  const std::vector<std::uint8_t> pixels_third(body_third->pixels().data().begin(),
                                               body_third->pixels().data().end());
  CHECK(pixels_third == pixels_second);

  // After a real keystroke the painted caret must still sit on the rendered glyphs (reported
  // repro: deleting/adding a letter made the caret/selection drift off the text).
  live_document.set_active_layer(body_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint probe_click(body_third->bounds().x + body_third->bounds().width / 2,
                           body_third->bounds().y + body_third->bounds().height / 2);
  send_mouse(*canvas, QEvent::MouseButtonPress, canvas->widget_position_for_document_point(probe_click),
             Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, canvas->widget_position_for_document_point(probe_click),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);
  auto* probe_editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(probe_editor != nullptr);
  if (probe_editor == nullptr) {
    return;
  }
  auto probe_cursor = probe_editor->textCursor();
  probe_cursor.movePosition(QTextCursor::End);
  probe_editor->setTextCursor(probe_cursor);
  probe_cursor.insertText(QStringLiteral("x"));
  QApplication::processEvents();
  process_events_for(350);
  auto* probe_preview = preview_layer_for_editor(live_document, *probe_editor);
  CHECK(probe_preview != nullptr);
  if (probe_preview != nullptr) {
    const auto probe_bands = alpha_row_bands(probe_preview->pixels());
    CHECK(probe_bands.size() >= 4U);
    const auto zoom = canvas->zoom();
    const auto editor_doc_y = probe_editor->property("patchy.documentTextY").toInt();
    const auto caret_in_some_band = [&](const char* label) {
      QApplication::processEvents();
      const auto caret_rect = probe_editor->property("patchy.previewCaretRect").toRect();
      CHECK(!caret_rect.isEmpty());
      if (caret_rect.isEmpty()) {
        return;
      }
      const auto caret_center = (caret_rect.top() + caret_rect.bottom()) / 2.0;
      bool inside = false;
      double nearest = 1e9;
      for (const auto& band : probe_bands) {
        const auto top = (static_cast<double>(probe_preview->bounds().y + band.top) - editor_doc_y) * zoom;
        const auto bottom = (static_cast<double>(probe_preview->bounds().y + band.bottom) - editor_doc_y) * zoom;
        const auto pad = std::max(2.0, (bottom - top) * 0.4);
        if (caret_center > top - pad && caret_center < bottom + pad) {
          inside = true;
        }
        nearest = std::min(nearest, std::min(std::abs(caret_center - top), std::abs(caret_center - bottom)));
      }
      Q_UNUSED(label);
      Q_UNUSED(nearest);
      CHECK(inside);
    };
    const auto plain = probe_editor->toPlainText();
    const auto ask_index = plain.indexOf(QStringLiteral("Ask me"));
    CHECK(ask_index >= 0);
    if (ask_index >= 0) {
      auto mid_cursor = probe_editor->textCursor();
      mid_cursor.setPosition(static_cast<int>(ask_index) + 2);
      probe_editor->setTextCursor(mid_cursor);
      caret_in_some_band("Ask-line");
    }
    const auto did_index = plain.indexOf(QStringLiteral("I did all"));
    CHECK(did_index >= 0);
    if (did_index >= 0) {
      auto top_cursor = probe_editor->textCursor();
      top_cursor.setPosition(static_cast<int>(did_index) + 2);
      probe_editor->setTextCursor(top_cursor);
      caret_in_some_band("I-did-line");
    }
  }
  send_key(*probe_editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_text_tool_commits_rich_text_spans() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint text_document_point(96, 96);
  const auto text_widget_point = canvas->widget_position_for_document_point(text_document_point);
  send_mouse(*canvas, QEvent::MouseButtonPress, text_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, text_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->styleSheet().contains(QStringLiteral("selection-color: rgb(")));
  CHECK(!editor->styleSheet().contains(QStringLiteral("font-size:")));
  editor->setHtml(QStringLiteral(
      "<html><body><p style='margin:0px;'>"
      "<span style='font-family:Arial; font-size:56px; color:#e02020;'>Red </span>"
      "<span style='font-family:Times New Roman; font-size:56px; color:#2050f0; font-weight:700; font-style:italic;'>Blue</span>"
      "</p></body></html>"));
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

  const auto image = canvas->grab().toImage();
  bool saw_red = false;
  bool saw_blue = false;
  for (int y = 0; y < 110 && (!saw_red || !saw_blue); y += 2) {
    for (int x = 0; x < 360 && (!saw_red || !saw_blue); x += 2) {
      const auto widget_point = canvas->widget_position_for_document_point(text_document_point + QPoint(x, y));
      if (!image.rect().contains(widget_point)) {
        continue;
      }
      const auto color = image.pixelColor(widget_point);
      saw_red = saw_red || (color.red() > 150 && color.green() < 100 && color.blue() < 100);
      saw_blue = saw_blue || (color.blue() > 150 && color.red() < 100 && color.green() < 130);
    }
  }
  CHECK(saw_red);
  CHECK(saw_blue);
  save_widget_artifact("ui_text_tool_rich_text_spans", window);
}

void ui_text_options_follow_active_rich_text_span() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto* canvas = require_canvas(window);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto text_widget_point = canvas->widget_position_for_document_point(QPoint(96, 96));
  send_mouse(*canvas, QEvent::MouseButtonPress, text_widget_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, text_widget_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  auto* text_size = window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
  auto* style_combo = window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
  auto* text_color = window.findChild<QToolButton*>(QStringLiteral("textColorButton"));
  auto* foreground = window.findChild<QPushButton*>(QStringLiteral("foregroundColorButton"));
  CHECK(editor != nullptr);
  CHECK(text_size != nullptr);
  CHECK(style_combo != nullptr);
  CHECK(text_color != nullptr);
  CHECK(foreground != nullptr);

  editor->setHtml(QStringLiteral(
      "<html><body><p style='margin:0px;'>"
      "<span style='font-family:Arial; font-size:24px; color:#e02020;'>Red </span>"
      "<span style='font-family:Times New Roman; font-size:72px; color:#2050f0; font-weight:700; font-style:italic;'>Blue</span>"
      "</p></body></html>"));
  QApplication::processEvents();

  QTextCursor cursor(editor->document());
  cursor.setPosition(1);
  editor->setTextCursor(cursor);
  QApplication::processEvents();
  CHECK(std::abs(text_size->value() - text_points_for_pixels(24)) < 0.01);
  CHECK(style_combo->currentData().toString().isEmpty());  // the picker shows Regular

  cursor.select(QTextCursor::Document);
  editor->setTextCursor(cursor);
  QApplication::processEvents();
  CHECK(style_combo->currentData().toString().isEmpty());
  QTest::keyClick(editor, Qt::Key_B, Qt::ControlModifier);
  QApplication::processEvents();

  QTextCursor red_after_bold(editor->document());
  red_after_bold.setPosition(1);
  red_after_bold.setPosition(2, QTextCursor::KeepAnchor);
  const auto red_bold_format = red_after_bold.charFormat();
  CHECK(red_bold_format.font().pixelSize() == 24);
  CHECK(red_bold_format.font().family().contains(QStringLiteral("Arial"), Qt::CaseInsensitive));
  CHECK(red_bold_format.font().bold());
  CHECK(red_bold_format.foreground().color() == QColor(224, 32, 32));

  QTextCursor blue_after_bold(editor->document());
  const auto initial_blue_start = editor->toPlainText().indexOf(QStringLiteral("Blue"));
  blue_after_bold.setPosition(initial_blue_start);
  blue_after_bold.setPosition(initial_blue_start + 1, QTextCursor::KeepAnchor);
  const auto blue_bold_format = blue_after_bold.charFormat();
  CHECK(blue_bold_format.font().pixelSize() == 72);
  CHECK(blue_bold_format.font().family().contains(QStringLiteral("Times"), Qt::CaseInsensitive));
  CHECK(blue_bold_format.font().bold());
  CHECK(blue_bold_format.font().italic());
  CHECK(blue_bold_format.foreground().color() == QColor(32, 80, 240));

  cursor.setPosition(editor->toPlainText().indexOf(QStringLiteral("Blue")));
  cursor.setPosition(cursor.position() + 4, QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  QApplication::processEvents();
  CHECK(std::abs(text_size->value() - text_points_for_pixels(72)) < 0.01);
  CHECK(style_combo->currentData().toString().compare(QStringLiteral("Bold Italic"), Qt::CaseInsensitive) == 0);
  CHECK(editor->property("patchy.documentTextColor").value<QColor>() == QColor(32, 80, 240));

  text_color->click();
  QApplication::processEvents();
  bool changed_text_color = false;
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() != QStringLiteral("patchyColorDialog") || !widget->isVisible()) {
      continue;
    }
    auto* picker = widget->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
    CHECK(picker != nullptr);
    picker->setCurrentColor(QColor(20, 180, 90));
    QApplication::processEvents();
    widget->close();
    changed_text_color = true;
    break;
  }
  CHECK(changed_text_color);
  CHECK(editor->textCursor().hasSelection());
  CHECK(editor->styleSheet().contains(QStringLiteral("selection-color: rgb(20, 180, 90)")));

  QTextCursor blue_probe(editor->document());
  const auto blue_start = editor->toPlainText().indexOf(QStringLiteral("Blue"));
  blue_probe.setPosition(blue_start);
  blue_probe.setPosition(blue_start + 1, QTextCursor::KeepAnchor);
  const auto blue_format = blue_probe.charFormat();
  CHECK(blue_format.font().pixelSize() == 72);
  CHECK(blue_format.font().bold());
  CHECK(blue_format.font().italic());
  CHECK(blue_format.foreground().color() == QColor(20, 180, 90));

  QTextCursor red_probe(editor->document());
  red_probe.setPosition(1);
  red_probe.setPosition(2, QTextCursor::KeepAnchor);
  const auto red_format = red_probe.charFormat();
  CHECK(red_format.font().pixelSize() == 24);
  CHECK(red_format.foreground().color() == QColor(224, 32, 32));

  cursor.setPosition(blue_start);
  cursor.setPosition(blue_start + 4, QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  QApplication::processEvents();
  foreground->click();
  QApplication::processEvents();
  bool changed_foreground_color = false;
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() != QStringLiteral("patchyColorDialog") || !widget->isVisible()) {
      continue;
    }
    auto* picker = widget->findChild<patchy::ui::PatchyColorPicker*>(QStringLiteral("patchyAdvancedColorPicker"));
    CHECK(picker != nullptr);
    picker->setCurrentColor(QColor(140, 70, 220));
    QApplication::processEvents();
    widget->close();
    changed_foreground_color = true;
    break;
  }
  CHECK(changed_foreground_color);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == editor);
  CHECK(editor->textCursor().hasSelection());
  CHECK(editor->property("patchy.documentTextColor").value<QColor>() == QColor(140, 70, 220));
  CHECK(canvas->primary_color() == QColor(140, 70, 220));

  QTextCursor foreground_blue_probe(editor->document());
  foreground_blue_probe.setPosition(blue_start);
  foreground_blue_probe.setPosition(blue_start + 1, QTextCursor::KeepAnchor);
  CHECK(foreground_blue_probe.charFormat().foreground().color() == QColor(140, 70, 220));

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
}

}  // namespace

void ui_cli_append_text_rerenders_and_roundtrips() {
  // The --append-text half of the CLI export automation (MainWindow::run_cli_export):
  // every text layer gains the suffix through a real inline-editor session, re-renders
  // through Patchy's text engine (raster status becomes patchy_raster), and the
  // automation-mode saves land without any prompt. The Testy compatibility harness
  // (testy/) depends on this contract.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-fixed-leading.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);

  std::size_t text_layer_count = 0;
  patchy::LayerId text_layer_id = 0;
  std::function<void(const std::vector<patchy::Layer>&)> count_text_layers =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (patchy::layer_is_text(layer)) {
            ++text_layer_count;
            text_layer_id = layer.id();
          }
          count_text_layers(layer.children());
        }
      };
  count_text_layers(document.layers());
  CHECK(text_layer_count >= 1);
  if (text_layer_count == 0) {
    return;
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.set_cli_automation_mode(true);
  window.add_document_session(std::move(document), QStringLiteral("CLI Append Text"));
  require_canvas(window);

  const auto& live_document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto* original = live_document.find_layer(text_layer_id);
  CHECK(original != nullptr);
  if (original == nullptr) {
    return;
  }
  const auto original_pixels = original->pixels();
  const auto original_width = original->bounds().width;

  const auto suffix = QStringLiteral("~TESTY~");
  const int mutated = patchy::ui::MainWindowTestAccess::cli_append_text_to_text_layers(window, suffix);
  CHECK(static_cast<std::size_t>(mutated) == text_layer_count);

  const auto* appended = live_document.find_layer(text_layer_id);
  CHECK(appended != nullptr);
  if (appended == nullptr) {
    return;
  }
  const auto stored_text = QString::fromStdString(appended->metadata().at(patchy::kLayerMetadataText));
  CHECK(stored_text.endsWith(suffix));
  CHECK(appended->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
  // The suffix lengthens the last line, so the re-rendered raster cannot equal the import.
  const auto appended_data = appended->pixels().data();
  const auto original_data = original_pixels.data();
  const bool pixels_differ =
      appended_data.size() != original_data.size() ||
      !std::equal(appended_data.begin(), appended_data.end(), original_data.begin());
  CHECK(appended->bounds().width > original_width || pixels_differ);

  QTemporaryDir temp_dir;
  CHECK(temp_dir.isValid());
  const auto psd_path = temp_dir.filePath(QStringLiteral("cli_append_roundtrip.psd"));
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, psd_path,
                                                                patchy::ui::ImageSaveOptions{}));
  const auto png_path = temp_dir.filePath(QStringLiteral("cli_append_flat.png"));
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, png_path,
                                                                patchy::ui::ImageSaveOptions{}));
  CHECK(QFileInfo::exists(png_path));
  CHECK(QFileInfo(png_path).size() > 0);

  // Round trip: the appended text must survive a PSD save + reopen (fresh runtime ids, so
  // find the text layer by walking).
  const auto reread = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(psd_path));
  bool roundtrip_found = false;
  std::function<void(const std::vector<patchy::Layer>&)> check_roundtrip =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (patchy::layer_is_text(layer)) {
            const auto text = QString::fromStdString(layer.metadata().at(patchy::kLayerMetadataText));
            if (text.endsWith(suffix)) {
              roundtrip_found = true;
            }
          }
          check_roundtrip(layer.children());
        }
      };
  check_roundtrip(reread.layers());
  CHECK(roundtrip_found);
}

void ui_psd_text_caret_follows_photoshop_leading() {
  // photoshop-text-point-fixed-leading.psd: three "HHHH" lines whose baselines advance by the
  // fixed leading 40, while Qt's natural spacing for Arial 24pt is about 29. Caret and
  // selection geometry now come from the SAME line plan the glyphs are drawn from
  // (TextLineGeometry, ui/text_layout.hpp). Before that, the caret layout read Qt's natural
  // block origins and never set photoshop_layout at all, so the caret drifted about 11 px per
  // line off the text: by line three it sat a full line above the glyphs.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-fixed-leading.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_text_layer =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second.find("HHHH") != std::string::npos) {
              layer_id = layer.id();
              found = true;
            }
          }
          find_text_layer(layer.children());
        }
      };
  find_text_layer(document.layers());
  CHECK(found);
  if (!found) {
    return;
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Photoshop Caret Leading"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* source = live_document.find_layer(layer_id);
  CHECK(source != nullptr);
  if (source == nullptr) {
    return;
  }
  const auto bounds_now = source->bounds();
  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint click_doc(bounds_now.x + bounds_now.width / 2, bounds_now.y + std::min(12, bounds_now.height / 2));
  const auto hit_point = canvas->widget_position_for_document_point(click_doc);
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }

  // Gather everything while the session is live, then close it BEFORE asserting: a CHECK that
  // throws with an inline editor still open aborts during unwind (see docs/testing.md).
  const bool edits_probed_layer =
      editor->property("patchy.editingLayerId").toULongLong() == static_cast<qulonglong>(layer_id);
  const bool preview_paints_text = editor->property("patchy.previewPaintsText").toBool();
  const auto editor_doc_y = editor->property("patchy.documentTextY").toInt();

  std::vector<AlphaRowBand> bands;
  if (auto* preview = preview_layer_for_editor(live_document, *editor); preview != nullptr) {
    bands = alpha_row_bands(preview->pixels());
    for (auto& band : bands) {
      band.top += preview->bounds().y - editor_doc_y;
      band.bottom += preview->bounds().y - editor_doc_y;
    }
  }

  std::vector<int> block_positions;
  for (auto block = editor->document()->begin(); block.isValid(); block = block.next()) {
    if (!block.text().trimmed().isEmpty()) {
      block_positions.push_back(block.position());
    }
  }
  std::vector<QRect> carets;
  for (const auto position : block_positions) {
    auto cursor = editor->textCursor();
    cursor.setPosition(position + 2);
    editor->setTextCursor(cursor);
    QApplication::processEvents();
    carets.push_back(editor->property("patchy.previewCaretRect").toRect());
  }
  editor->selectAll();
  QApplication::processEvents();
  std::vector<QRect> selection;
  for (const auto& value : editor->property("patchy.previewSelectionRects").toList()) {
    selection.push_back(value.toRect());
  }

  save_widget_artifact("ui_psd_text_caret_follows_photoshop_leading", *canvas);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);

  CHECK(edits_probed_layer);
  CHECK(preview_paints_text);
  CHECK(block_positions.size() == 3);
  CHECK(carets.size() == 3);
  if (carets.size() != 3) {
    return;
  }
  for (const auto& caret : carets) {
    CHECK(!caret.isEmpty());
  }
  // The caret advances by the FIXED LEADING, not by Qt's natural line spacing (~29 px here).
  CHECK(std::abs((carets[1].top() - carets[0].top()) - 40) <= 1);
  CHECK(std::abs((carets[2].top() - carets[1].top()) - 40) <= 1);

  // And each caret spans its own line's ink: an "H" band runs from cap height down to the
  // baseline, which sits inside the caret's ascent-to-descent span.
  CHECK(bands.size() == 3);
  if (bands.size() == 3) {
    for (std::size_t i = 0; i < 3; ++i) {
      CHECK(carets[i].top() <= bands[i].top + 2);
      CHECK(carets[i].bottom() >= bands[i].bottom - 2);
    }
  }

  // Selection rows come from the same plan: three highlight rects advancing by the leading.
  CHECK(selection.size() == 3);
  if (selection.size() == 3) {
    CHECK(std::abs((selection[1].top() - selection[0].top()) - 40) <= 1);
    CHECK(std::abs((selection[2].top() - selection[1].top()) - 40) <= 1);
  }
}

void ui_psd_text_click_returns_to_the_caret_it_drew() {
  // The round trip that makes the mouse usable: put the caret at a position, click exactly where
  // it is drawn, and the caret must come back to that same position. It only holds when the
  // click and the caret resolve against ONE layout. QTextEdit's own hit-testing uses its
  // internal layout, laid out at an integer pixel size of round(size * zoom) with Qt's natural
  // line spacing, so on this fixed-leading fixture (40 px leading against Qt's ~29) a click on
  // the caret of a lower line answered a different line entirely.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-fixed-leading.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_text_layer =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second.find("HHHH") != std::string::npos) {
              layer_id = layer.id();
              found = true;
            }
          }
          find_text_layer(layer.children());
        }
      };
  find_text_layer(document.layers());
  CHECK(found);
  if (!found) {
    return;
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Photoshop Caret Round Trip"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* source = live_document.find_layer(layer_id);
  CHECK(source != nullptr);
  if (source == nullptr) {
    return;
  }
  const auto bounds_now = source->bounds();
  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint click_doc(bounds_now.x + bounds_now.width / 2, bounds_now.y + std::min(12, bounds_now.height / 2));
  const auto hit_point = canvas->widget_position_for_document_point(click_doc);
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }

  std::vector<int> requested;
  std::vector<int> resolved;
  for (auto block = editor->document()->begin(); block.isValid(); block = block.next()) {
    if (block.text().trimmed().isEmpty()) {
      continue;
    }
    const auto position = block.position() + 2;
    auto cursor = editor->textCursor();
    cursor.setPosition(position);
    editor->setTextCursor(cursor);
    QApplication::processEvents();
    const auto caret = editor->property("patchy.previewCaretRect").toRect();
    if (caret.isEmpty()) {
      continue;
    }
    // Click on the caret itself: its left edge is cursorToX(position), so the nearest cursor
    // boundary to that point IS position.
    const QPoint probe(caret.left(), (caret.top() + caret.bottom()) / 2);
    send_mouse(*editor->viewport(), QEvent::MouseButtonPress, probe, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*editor->viewport(), QEvent::MouseButtonRelease, probe, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    requested.push_back(position);
    resolved.push_back(editor->textCursor().position());
  }

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);

  CHECK(requested.size() == 3);
  CHECK(resolved.size() == requested.size());
  for (std::size_t i = 0; i < resolved.size() && i < requested.size(); ++i) {
    CHECK(resolved[i] == requested[i]);
  }
}

void ui_transformed_text_click_returns_to_the_caret_it_drew() {
  // Same round trip as the flat case, but through the transformed overlay: the canvas click is
  // inverse-mapped by the text transform and then resolved against the shared line plan. It used
  // to be handed to QTextEdit::cursorForPosition, so on a scaled or rotated layer the mouse could
  // not reliably select the glyph it was pointing at.
  //
  // The FIXED-LEADING fixture is the one that discriminates: its 40 px leading is far from Qt's
  // natural ~29 px, so the editor widget's internal layout answers a different line from the one
  // the glyphs were drawn on. (The pre-transformed fixture uses auto leading, which lands close
  // enough to Qt's own spacing that both layouts agree and nothing is proven.) The rotation is
  // applied through the layer's transform metadata, which is what a Free Transform commits.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-fixed-leading.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_text_layer =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second.find("HHHH") != std::string::npos) {
              layer_id = layer.id();
              found = true;
            }
          }
          find_text_layer(layer.children());
        }
      };
  find_text_layer(document.layers());
  CHECK(found);
  if (!found) {
    return;
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Transformed Caret Round Trip"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* source = live_document.find_layer(layer_id);
  CHECK(source != nullptr);
  if (source == nullptr) {
    return;
  }
  const auto bounds_now = source->bounds();
  QTransform rotated;
  rotated.translate(bounds_now.x, bounds_now.y);
  rotated.rotate(20.0);
  source->metadata()[patchy::kLayerMetadataTextTransform] = patchy::serialize_layer_affine_transform(
      patchy::LayerAffineTransform{rotated.m11(), rotated.m12(), rotated.m21(), rotated.m22(),
                                   rotated.dx(), rotated.dy()});
  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(
      QPoint(bounds_now.x + bounds_now.width / 2, bounds_now.y + 12));
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  const bool overlay_active = editor->property("patchy.transformedPreviewOverlayActive").toBool();
  auto* overlay = canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"));

  std::vector<int> block_positions;
  for (auto block = editor->document()->begin(); block.isValid(); block = block.next()) {
    if (!block.text().trimmed().isEmpty()) {
      block_positions.push_back(block.position() + 2);
    }
  }

  std::vector<int> requested;
  std::vector<int> resolved;
  bool session_survived = true;
  for (const auto position : block_positions) {
    // The session dies if a click misses the overlay: the canvas takes it and the focus-loss
    // auto-commit fires. That is itself a failure of the transformed hit-test, so record it.
    auto* live_editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    auto* live_overlay = canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"));
    if (live_editor == nullptr || live_overlay == nullptr) {
      session_survived = false;
      break;
    }
    auto cursor = live_editor->textCursor();
    cursor.setPosition(position);
    live_editor->setTextCursor(cursor);
    QApplication::processEvents();
    live_overlay->repaint();  // publishes patchy.transformedTextCaretPolygon for this cursor
    const auto polygon = live_overlay->property("patchy.transformedTextCaretPolygon").toList();
    if (polygon.size() != 4) {
      continue;
    }
    QPointF centre;
    for (const auto& value : polygon) {
      centre += value.toPointF();
    }
    centre /= 4.0;
    const auto probe = centre.toPoint();
    send_mouse(*canvas, QEvent::MouseButtonPress, probe, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, probe, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    auto* after = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    if (after == nullptr) {
      session_survived = false;
      break;
    }
    requested.push_back(position);
    resolved.push_back(after->textCursor().position());
  }

  if (canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr) {
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    process_events_for(150);
  }

  CHECK(overlay_active);
  CHECK(overlay != nullptr);
  CHECK(session_survived);
  CHECK(requested.size() == 3);
  CHECK(resolved.size() == requested.size());
  for (std::size_t i = 0; i < resolved.size() && i < requested.size(); ++i) {
    CHECK(resolved[i] == requested[i]);
  }
}

void ui_transformed_text_press_drag_from_outside_session_selects_range() {
  // The one-gesture press-drag (see ui_text_press_drag_from_outside_session_selects_range) on a
  // rotated layer: the drag half is inverse-mapped through the text transform like the overlay's
  // own clicks, so it selects the glyphs under the pointer and not their unrotated positions.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-fixed-leading.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_text_layer =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second.find("HHHH") != std::string::npos) {
              layer_id = layer.id();
              found = true;
            }
          }
          find_text_layer(layer.children());
        }
      };
  find_text_layer(document.layers());
  CHECK(found);
  if (!found) {
    return;
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Transformed Press Drag"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* source = live_document.find_layer(layer_id);
  CHECK(source != nullptr);
  if (source == nullptr) {
    return;
  }
  const auto bounds_now = source->bounds();
  QTransform rotated;
  rotated.translate(bounds_now.x, bounds_now.y);
  rotated.rotate(20.0);
  source->metadata()[patchy::kLayerMetadataTextTransform] = patchy::serialize_layer_affine_transform(
      patchy::LayerAffineTransform{rotated.m11(), rotated.m12(), rotated.m21(), rotated.m22(),
                                   rotated.dx(), rotated.dy()});
  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(
      QPoint(bounds_now.x + bounds_now.width / 2, bounds_now.y + 12));
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);

  const auto live_editor = [&] { return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); };
  auto* editor = live_editor();
  auto* overlay = canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"));
  CHECK(editor != nullptr);
  CHECK(overlay != nullptr);
  if (editor == nullptr || overlay == nullptr) {
    return;
  }
  CHECK(editor->property("patchy.transformedPreviewOverlayActive").toBool());

  // Where two carets of the SECOND line sit on the canvas, read from the open session. The
  // canvas hit-tests the opening press against the layer's stored (unrotated) bounds, and the
  // rotation pivots on the first baseline: the first line swings above those bounds, the start
  // of the second stays inside them.
  int line_start = -1;
  int lines_seen = 0;
  for (auto block = editor->document()->begin(); block.isValid() && line_start < 0; block = block.next()) {
    if (block.text().trimmed().size() >= 4 && ++lines_seen == 2) {
      line_start = block.position();
    }
  }
  CHECK(line_start >= 0);
  const auto caret_canvas_point = [&](int position) -> std::optional<QPoint> {
    auto cursor = editor->textCursor();
    cursor.setPosition(position);
    editor->setTextCursor(cursor);
    QApplication::processEvents();
    overlay->repaint();  // publishes patchy.transformedTextCaretPolygon for this cursor
    const auto polygon = overlay->property("patchy.transformedTextCaretPolygon").toList();
    if (polygon.size() != 4) {
      return std::nullopt;
    }
    QPointF centre;
    for (const auto& value : polygon) {
      centre += value.toPointF();
    }
    return (centre / 4.0).toPoint();
  };
  const auto drag_from = caret_canvas_point(line_start + 1);
  const auto drag_to = caret_canvas_point(line_start + 3);
  CHECK(drag_from.has_value());
  CHECK(drag_to.has_value());
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
  process_events_for(150);
  CHECK(live_editor() == nullptr);
  if (!drag_from.has_value() || !drag_to.has_value() || line_start < 0 || live_editor() != nullptr) {
    return;
  }

  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, *drag_from, Qt::LeftButton, Qt::LeftButton);
  // The press alone opened the session (on the layer, not as a new text box at release).
  CHECK(live_editor() != nullptr);
  send_mouse(*canvas, QEvent::MouseMove, (*drag_from + *drag_to) / 2, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, *drag_to, Qt::NoButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, *drag_to, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* entered = live_editor();
  CHECK(entered != nullptr);
  if (entered != nullptr) {
    CHECK(entered->textCursor().selectionStart() == line_start + 1);
    CHECK(entered->textCursor().selectionEnd() == line_start + 3);
    send_key(*entered, Qt::Key_Escape);
    QApplication::processEvents();
    process_events_for(150);
  }
}

void ui_psd_frame_text_highlight_matches_scaled_glyphs() {
  // A PSD-frame session keeps its runs in raw engine units and folds the frame transform's
  // vertical scale into the glyph sizes only at RENDER time. The caret/selection layout was built
  // without that scale, so on a scaled frame the highlight came out wrong by exactly that factor:
  // on Seth's 100.32 pt entry_poster frame, selecting one character highlighted one and a half.
  // Committing rewrote the layer without the frame, which is why re-entering looked correct.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-box-auto-leading.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_text_layer =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found && patchy::layer_is_text(layer) &&
              layer.metadata().contains(patchy::kLayerMetadataPsdTextBoxBounds)) {
            layer_id = layer.id();
            found = true;
          }
          find_text_layer(layer.children());
        }
      };
  find_text_layer(document.layers());
  CHECK(found);
  if (!found) {
    return;
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Scaled PSD Frame Text"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* source = live_document.find_layer(layer_id);
  CHECK(source != nullptr);
  if (source == nullptr) {
    return;
  }
  // Scale the frame 1.5x, matching on BOTH transform keys so the session still takes the
  // PSD-frame path (a patchy transform that diverges from the PSD one opts out of it).
  const auto bounds_now = source->bounds();
  QTransform scaled;
  scaled.translate(bounds_now.x, bounds_now.y);
  scaled.scale(1.5, 1.5);
  const auto affine = patchy::serialize_layer_affine_transform(patchy::LayerAffineTransform{
      scaled.m11(), scaled.m12(), scaled.m21(), scaled.m22(), scaled.dx(), scaled.dy()});
  source->metadata()[patchy::kLayerMetadataTextTransform] = affine;
  source->metadata()[patchy::kLayerMetadataPsdTextTransform] = affine;

  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(
      QPoint(bounds_now.x + bounds_now.width / 2, bounds_now.y + 12));
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(300);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  const bool uses_frame = editor->property("patchy.usesPsdTextFrame").toBool();
  const auto display_scale = editor->property("patchy.textSizeDisplayScale").toDouble();
  const auto editor_origin_x = editor->property("patchy.documentTextX").toInt();

  // One space-free line, so selecting all of it highlights glyphs and nothing else: a trailing
  // space legitimately gets highlighted despite having no ink, which would blur the comparison.
  editor->setPlainText(QStringLiteral("HHHHHH"));
  QApplication::processEvents();
  process_events_for(300);
  editor->selectAll();
  QApplication::processEvents();
  QRect highlight;
  for (const auto& value : editor->property("patchy.previewSelectionRects").toList()) {
    highlight = highlight.united(value.toRect());
  }
  // Where the glyphs actually are, straight off the rendered preview.
  QRect ink;
  if (auto* preview = preview_layer_for_editor(live_document, *editor); preview != nullptr) {
    if (const auto alpha = alpha_pixel_bounds_in_rows(preview->pixels(), 0, preview->pixels().height());
        alpha.has_value()) {
      ink = alpha->translated(preview->bounds().x, preview->bounds().y);
    }
  }

  // Click the MIDDLE OF THE GLYPHS, a point derived from the render rather than from the layout,
  // and the cursor has to land mid-text. Clicking the caret instead would prove nothing: the
  // click and the caret share a layout, so they agree even when that layout is wrong. Six equal
  // glyphs put the ink centre exactly at position 3; a layout built a third too small maps the
  // same point past the end of the text, which is why the mouse looked dead on this layer.
  int clicked_position = -1;
  if (!ink.isEmpty()) {
    auto clear_cursor = editor->textCursor();
    clear_cursor.setPosition(0);
    editor->setTextCursor(clear_cursor);
    QApplication::processEvents();
    const auto caret_now = editor->property("patchy.previewCaretRect").toRect();
    const QPoint probe(ink.center().x() - editor_origin_x,
                       caret_now.isEmpty() ? 8 : (caret_now.top() + caret_now.bottom()) / 2);
    send_mouse(*editor->viewport(), QEvent::MouseButtonPress, probe, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*editor->viewport(), QEvent::MouseButtonRelease, probe, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    if (auto* still_open = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
        still_open != nullptr) {
      clicked_position = still_open->textCursor().position();
    }
  }

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);

  CHECK(uses_frame);
  CHECK(std::abs(display_scale - 1.5) < 0.01);
  CHECK(!highlight.isEmpty());
  CHECK(!ink.isEmpty());
  if (highlight.isEmpty() || ink.isEmpty()) {
    return;
  }
  // Select-all highlights every glyph, so its span must match the rendered ink. Built without the
  // frame scale the layout misses by a third, far outside this tolerance.
  const auto highlight_left = editor_origin_x + highlight.left();
  const auto highlight_right = editor_origin_x + highlight.right();
  CHECK(clicked_position == 3);
  CHECK(std::abs(highlight_left - ink.left()) <= 6);
  CHECK(std::abs(highlight_right - ink.right()) <= 6);
}

// Seth's Title02 repro: on a Photoshop-layout point layer with tracking 400 (WWW.COCKPITMASTER.COM,
// Photoshop 5.x), the caret sat in the middle of the glyphs while a typed letter appeared at the
// end. Click the middle of the rendered ink and the cursor must land mid-text; select-all must
// highlight the ink's span.
void run_tracking_click_probe(double frame_scale) {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-point-fixed-leading.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_text_layer =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second.find("HHHH") != std::string::npos) {
              layer_id = layer.id();
              found = true;
            }
          }
          find_text_layer(layer.children());
        }
      };
  find_text_layer(document.layers());
  CHECK(found);
  if (!found) {
    return;
  }
  {
    auto* layer = document.find_layer(layer_id);
    CHECK(layer != nullptr);
    if (layer == nullptr) {
      return;
    }
    // One line of six equal glyphs, tracking 400 (0.4 em after every gap).
    const auto runs = QString::fromStdString(layer->metadata().at(patchy::kLayerMetadataTextRuns));
    const auto first_run = runs.split(QLatin1Char('\n')).value(1).split(QLatin1Char('\t'));
    CHECK(first_run.size() >= 7);
    if (first_run.size() < 7) {
      return;
    }
    layer->metadata()[patchy::kLayerMetadataText] = "HHHHHH";
    layer->metadata()[patchy::kLayerMetadataTextRuns] =
        QStringLiteral("v3\n0\t6\t%1\t0\t0\t%2\t%3\tauto\t400\t1\t1")
            .arg(first_run[2], first_run[5], first_run[6])
            .toStdString();
    layer->metadata()[patchy::kLayerMetadataTextParagraphRuns] = "v1\n0\t6\tleft";
    layer->metadata().erase(patchy::kLayerMetadataTextHtml);
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Tracked PSD Text"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* source = live_document.find_layer(layer_id);
  CHECK(source != nullptr);
  if (source == nullptr) {
    return;
  }
  const auto bounds_now = source->bounds();
  if (std::abs(frame_scale - 1.0) > 0.0001) {
    // A PSD-frame session, like the Title02 layer (0.7722 on both transform keys).
    QTransform scaled;
    scaled.translate(bounds_now.x, bounds_now.y);
    scaled.scale(frame_scale, frame_scale);
    const auto affine = patchy::serialize_layer_affine_transform(patchy::LayerAffineTransform{
        scaled.m11(), scaled.m12(), scaled.m21(), scaled.m22(), scaled.dx(), scaled.dy()});
    source->metadata()[patchy::kLayerMetadataTextTransform] = affine;
    source->metadata()[patchy::kLayerMetadataPsdTextTransform] = affine;
  }
  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(
      QPoint(bounds_now.x + bounds_now.width / 2, bounds_now.y + std::min(12, bounds_now.height / 2)));
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(300);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  const bool overlay_active = editor->property("patchy.transformedPreviewOverlayActive").toBool();
  const auto editor_origin_x = editor->property("patchy.documentTextX").toInt();
  auto* overlay = canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"));

  // Where the glyphs actually are, straight off the rendered preview (document space).
  QRect ink;
  if (auto* preview = preview_layer_for_editor(live_document, *editor); preview != nullptr) {
    if (const auto alpha = alpha_pixel_bounds_in_rows(preview->pixels(), 0, preview->pixels().height());
        alpha.has_value()) {
      ink = alpha->translated(preview->bounds().x, preview->bounds().y);
    }
  }
  // Flat session only: select-all must highlight the ink's span.
  QRect highlight;
  if (!overlay_active) {
    editor->selectAll();
    QApplication::processEvents();
    for (const auto& value : editor->property("patchy.previewSelectionRects").toList()) {
      highlight = highlight.united(value.toRect());
    }
  }

  // The caret drawn for position 3, in document space.
  double caret_three_x = -1.0;
  {
    auto mid = editor->textCursor();
    mid.setPosition(3);
    editor->setTextCursor(mid);
    QApplication::processEvents();
    if (overlay_active && overlay != nullptr) {
      overlay->repaint();
      const auto polygon = overlay->property("patchy.transformedTextCaretPolygon").toList();
      if (polygon.size() == 4) {
        QPointF centre;
        for (const auto& value : polygon) {
          centre += value.toPointF();
        }
        centre /= 4.0;
        caret_three_x = canvas->document_point_for_widget_position(centre).x();
      }
    } else {
      const auto caret = editor->property("patchy.previewCaretRect").toRect();
      if (!caret.isEmpty()) {
        caret_three_x = editor_origin_x + caret.left();
      }
    }
  }

  // Click the MIDDLE OF THE INK, a point derived from the render rather than from the layout,
  // and the cursor has to land at position 3 (six equal glyphs).
  int clicked_position = -1;
  if (!ink.isEmpty()) {
    auto clear_cursor = editor->textCursor();
    clear_cursor.setPosition(0);
    editor->setTextCursor(clear_cursor);
    QApplication::processEvents();
    if (overlay_active) {
      const auto probe = canvas->widget_position_for_document_point(ink.center());
      send_mouse(*canvas, QEvent::MouseButtonPress, probe, Qt::LeftButton, Qt::LeftButton);
      send_mouse(*canvas, QEvent::MouseButtonRelease, probe, Qt::LeftButton, Qt::NoButton);
    } else {
      const auto caret_now = editor->property("patchy.previewCaretRect").toRect();
      const QPoint probe(ink.center().x() - editor_origin_x,
                         caret_now.isEmpty() ? 8 : (caret_now.top() + caret_now.bottom()) / 2);
      send_mouse(*editor->viewport(), QEvent::MouseButtonPress, probe, Qt::LeftButton, Qt::LeftButton);
      send_mouse(*editor->viewport(), QEvent::MouseButtonRelease, probe, Qt::LeftButton, Qt::NoButton);
    }
    QApplication::processEvents();
    if (auto* still_open = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
        still_open != nullptr) {
      clicked_position = still_open->textCursor().position();
    }
  }

  if (canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr) {
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    process_events_for(150);
  }

  std::cout << "[tracking] scale " << frame_scale << " overlay " << overlay_active << " ink " << ink.left() << ".."
            << ink.right() << " highlight " << (editor_origin_x + highlight.left()) << ".."
            << (editor_origin_x + highlight.right()) << " clicked " << clicked_position << " caret@3 x "
            << caret_three_x << '\n';
  CHECK(!ink.isEmpty());
  if (ink.isEmpty()) {
    return;
  }
  CHECK(overlay_active == (std::abs(frame_scale - 1.0) > 0.0001));
  CHECK(clicked_position == 3);
  // The caret at position 3 stands in the middle of the ink (tracking after every gap, none
  // after the last glyph, so the midpoint sits slightly past the ink centre).
  CHECK(caret_three_x >= 0.0 && std::abs(caret_three_x - ink.center().x()) <= ink.width() / 8);
  if (!overlay_active) {
    CHECK(!highlight.isEmpty());
    const auto highlight_left = editor_origin_x + highlight.left();
    const auto highlight_right = editor_origin_x + highlight.right();
    CHECK(std::abs(highlight_left - ink.left()) <= 6);
    // Qt's letter spacing also trails the last glyph, so the highlight may run one gap past the ink.
    CHECK(highlight_right >= ink.right() - 6 && highlight_right <= ink.right() + ink.width() / 5);
  }
}

void ui_psd_text_tracking_click_lands_on_glyphs() {
  run_tracking_click_probe(1.0);
}

void ui_psd_frame_text_tracking_click_lands_on_glyphs() {
  run_tracking_click_probe(0.7722);
}

// Seth's report on Title02.psd (Photoshop 5.x, docs/psd-legacy-text.md): editing the tracking-400
// layer WWW.COCKPITMASTER.COM, the caret sat mid-string while a typed letter appeared at the
// end. Probe the real layer: the live preview must keep the imported raster's width, the caret
// for a mid-string position must stand mid-ink, a click mid-ink must land mid-string, and a
// letter typed there must widen the text where the caret was.
void ui_title02_tracked_legacy_text_caret_matches_glyphs_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("Title02.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto futura = patchy::ui::to_qstring(patchy::test::local_fixtures_root() / "fonts/FUTURABC.TTF");
  // Registered the way user fonts are: on macOS under the Windows names, so the face is
  // "Futura BdCn BT" + "Bold" everywhere instead of sharing Apple's "Futura" + "Bold" slot.
  const int futura_id = QFile::exists(futura) ? patchy::ui::add_application_font_by_windows_names(futura) : -1;
  const bool futura_registered = futura_id >= 0;
  if (!futura_registered) {
    patchy::test::skip("Futura fixture font missing or not registered: local-test-fixtures/fonts/FUTURABC.TTF");
  }
  // What the platform database made of the fixture: CoreText files FUTURABC.TTF under its
  // Macintosh names ("Futura" + "Bold"), the Windows engines under "Futura BdCn BT" + "Bold".
  // Every face the listed family holds is dumped with its PostScript name so a wrong face
  // (Apple's Futura Bold sharing the style slot) is visible in the log.
  for (const auto& family : QFontDatabase::applicationFontFamilies(futura_id)) {
    std::cout << "[title02] fixture family '" << family.toStdString() << "'";
    for (const auto& style : QFontDatabase::styles(family)) {
      const auto raw = QRawFont::fromFont(QFontDatabase::font(family, style, 12));
      const auto names = patchy::ui::parse_opentype_face_names(raw.fontTable("name"));
      std::cout << " | style '" << style.toStdString() << "' -> '" << raw.familyName().toStdString() << "'/'"
                << raw.styleName().toStdString() << "' ps '"
                << (names.has_value() ? names->postscript_name.toStdString() : std::string("?")) << "' win-family '"
                << (names.has_value() ? names->family.toStdString() : std::string("?")) << "' weight "
                << QFontDatabase::weight(family, style);
    }
    std::cout << '\n';
  }
  for (const auto& name : {QStringLiteral("Futura BdCn BT"), QStringLiteral("FuturaBT-BoldCondensed")}) {
    const auto match = patchy::ui::font_face_for_name_table_name(name);
    std::cout << "[title02] name-table '" << name.toStdString() << "' -> "
              << (match.has_value() ? ("'" + match->family.toStdString() + "'/'" + match->style.toStdString() + "'")
                                    : std::string("none"))
              << '\n';
  }
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  patchy::Rect source_bounds{};
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_text_layer =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second == "WWW.COCKPITMASTER.COM") {
              layer_id = layer.id();
              source_bounds = layer.bounds();
              found = true;
            }
          }
          find_text_layer(layer.children());
        }
      };
  find_text_layer(document.layers());
  CHECK(found);
  if (!found) {
    return;
  }
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Title02 tracked text"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* source = live_document.find_layer(layer_id);
  CHECK(source != nullptr);
  if (source == nullptr) {
    return;
  }
  const auto source_visible = alpha_pixel_bounds_in_rows(source->pixels(), 0, source->pixels().height());
  CHECK(source_visible.has_value());
  if (!source_visible.has_value()) {
    return;
  }
  const QRect source_ink = source_visible->translated(source_bounds.x, source_bounds.y);
  const auto missing_families = patchy::ui::missing_text_families_for_layer(*source);
  std::cout << "[title02] layer font '" << source->metadata().at(patchy::kLayerMetadataTextFont) << "' missing ["
            << missing_families.join(QStringLiteral(", ")).toStdString() << "]\n";

  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(
      QPoint(source_ink.left() + source_ink.width() / 2, source_ink.top() + source_ink.height() / 2));
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(300);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  const bool overlay_active = editor->property("patchy.transformedPreviewOverlayActive").toBool();
  const bool uses_frame = editor->property("patchy.usesPsdTextFrame").toBool();
  const auto display_scale = editor->property("patchy.textSizeDisplayScale").toDouble();
  const bool source_raster = editor->property("patchy.sourceRasterPreview").toBool();
  const auto editor_origin_x = editor->property("patchy.documentTextX").toInt();
  auto* overlay = canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"));
  const auto text = editor->toPlainText();
  // The family the session renders with, and the face Qt really hands it: CoreText lists the
  // fixture under "Futura" + "Bold" while the record (and every Windows database) says
  // "Futura BdCn BT", so the resolution has to bridge the two (docs/font-resolution.md).
  const auto session_family = editor->property("patchy.documentTextFamily").toString();
  const auto rendered_face = QRawFont::fromFont(editor->document()->begin().begin().fragment().charFormat().font());

  const auto preview_ink = [&]() -> QRect {
    if (auto* preview = preview_layer_for_editor(live_document, *editor); preview != nullptr) {
      if (const auto alpha = alpha_pixel_bounds_in_rows(preview->pixels(), 0, preview->pixels().height());
          alpha.has_value()) {
        return alpha->translated(preview->bounds().x, preview->bounds().y);
      }
    }
    return {};
  };
  const auto caret_document_x = [&](int position) -> double {
    auto cursor = editor->textCursor();
    cursor.setPosition(position);
    editor->setTextCursor(cursor);
    QApplication::processEvents();
    if (overlay_active && overlay != nullptr) {
      overlay->repaint();
      const auto polygon = overlay->property("patchy.transformedTextCaretPolygon").toList();
      if (polygon.size() != 4) {
        return -1.0;
      }
      QPointF centre;
      for (const auto& value : polygon) {
        centre += value.toPointF();
      }
      centre /= 4.0;
      return canvas->document_point_for_widget_position(centre).x();
    }
    const auto caret = editor->property("patchy.previewCaretRect").toRect();
    return caret.isEmpty() ? -1.0 : editor_origin_x + caret.left();
  };

  // Force the live render (a source-raster session shows Photoshop's pixels until the first
  // keystroke) with an edit that changes nothing: type and delete a space at the end.
  {
    auto cursor = editor->textCursor();
    cursor.movePosition(QTextCursor::End);
    editor->setTextCursor(cursor);
    cursor.insertText(QStringLiteral(" "));
    QApplication::processEvents();
    cursor.deletePreviousChar();
    QApplication::processEvents();
    process_events_for(300);
  }
  const auto ink_before = preview_ink();
  const auto override_now = editor->property("patchy.textTransformOverride").toString();
  const auto caret_mid = caret_document_x(10);  // after "WWW.COCKPI"

  int clicked_position = -1;
  if (!ink_before.isEmpty()) {
    auto clear_cursor = editor->textCursor();
    clear_cursor.setPosition(0);
    editor->setTextCursor(clear_cursor);
    QApplication::processEvents();
    if (overlay_active) {
      const auto probe = canvas->widget_position_for_document_point(ink_before.center());
      send_mouse(*canvas, QEvent::MouseButtonPress, probe, Qt::LeftButton, Qt::LeftButton);
      send_mouse(*canvas, QEvent::MouseButtonRelease, probe, Qt::LeftButton, Qt::NoButton);
    } else {
      const auto caret_now = editor->property("patchy.previewCaretRect").toRect();
      const QPoint probe(ink_before.center().x() - editor_origin_x,
                         caret_now.isEmpty() ? 8 : (caret_now.top() + caret_now.bottom()) / 2);
      send_mouse(*editor->viewport(), QEvent::MouseButtonPress, probe, Qt::LeftButton, Qt::LeftButton);
      send_mouse(*editor->viewport(), QEvent::MouseButtonRelease, probe, Qt::LeftButton, Qt::NoButton);
    }
    QApplication::processEvents();
    if (auto* still_open = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
        still_open != nullptr) {
      clicked_position = still_open->textCursor().position();
    }
  }

  // Type a wide letter at position 10: the ink to the LEFT of the caret must stay put and the
  // text must widen, so the new glyph lands where the caret was, not at the end.
  QRect ink_after;
  double caret_after = -1.0;
  if (canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr) {
    auto cursor = editor->textCursor();
    cursor.setPosition(10);
    editor->setTextCursor(cursor);
    QApplication::processEvents();
    cursor.insertText(QStringLiteral("W"));
    QApplication::processEvents();
    process_events_for(300);
    ink_after = preview_ink();
    caret_after = caret_document_x(11);
  }

  if (canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr) {
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    process_events_for(150);
  }

  std::cout << "[title02] override '" << override_now.toStdString() << "' futura " << futura_registered << " text '" << text.toStdString() << "' overlay "
            << overlay_active << " frame " << uses_frame << " display_scale " << display_scale << " source_raster "
            << source_raster << " source_ink " << source_ink.left() << ".." << source_ink.right() << " preview_ink "
            << ink_before.left() << ".." << ink_before.right() << " caret@10 " << caret_mid << " clicked "
            << clicked_position << " after_insert_ink " << ink_after.left() << ".." << ink_after.right()
            << " caret@11 " << caret_after << " family '" << session_family.toStdString() << "' face '"
            << rendered_face.familyName().toStdString() << "' / '" << rendered_face.styleName().toStdString() << "'\n";
  CHECK(text == QStringLiteral("WWW.COCKPITMASTER.COM"));
  CHECK(!ink_before.isEmpty());
  if (ink_before.isEmpty()) {
    return;
  }
  // The live render keeps the imported width (within 10%): tracking and size scale together.
  CHECK(std::abs(ink_before.width() - source_ink.width()) <= source_ink.width() / 10);
  // Position 10 of 21 sits near the middle of the ink.
  CHECK(caret_mid > ink_before.left() + ink_before.width() * 0.35 &&
        caret_mid < ink_before.left() + ink_before.width() * 0.62);
  CHECK(clicked_position >= 9 && clicked_position <= 12);
  // The inserted glyph widened the text and the caret after it moved right by about one cell.
  CHECK(ink_after.width() > ink_before.width() + 4);
  CHECK(caret_after > caret_mid + 4.0 && caret_after < ink_after.left() + ink_after.width() * 0.7);
}

void ui_psd_frame_text_second_session_still_takes_clicks() {
  // Seth's repro: click into a scaled PSD frame layer, click off without changing anything, then
  // click back in. The FIRST session takes mouse clicks; the second must too. Committing rewrites
  // the layer with a patchy transform, which opts the next session out of the PSD-frame path and
  // into a different one, and a click the session does not claim falls through to the canvas
  // where it reads as "clicking off" and commits.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-box-auto-leading.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_text_layer =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found && patchy::layer_is_text(layer) &&
              layer.metadata().contains(patchy::kLayerMetadataPsdTextBoxBounds)) {
            layer_id = layer.id();
            found = true;
          }
          find_text_layer(layer.children());
        }
      };
  find_text_layer(document.layers());
  CHECK(found);
  if (!found) {
    return;
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("PSD Frame Second Session"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* source = live_document.find_layer(layer_id);
  CHECK(source != nullptr);
  if (source == nullptr) {
    return;
  }
  const auto original_bounds = source->bounds();
  QTransform scaled;
  scaled.translate(original_bounds.x, original_bounds.y);
  scaled.scale(1.5, 1.5);
  const auto affine = patchy::serialize_layer_affine_transform(patchy::LayerAffineTransform{
      scaled.m11(), scaled.m12(), scaled.m21(), scaled.m22(), scaled.dx(), scaled.dy()});
  source->metadata()[patchy::kLayerMetadataTextTransform] = affine;
  source->metadata()[patchy::kLayerMetadataPsdTextTransform] = affine;

  // Session 1: enter and leave without changing anything.
  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  accept_missing_psd_text_font_warning_if_present();
  const auto first_hit = canvas->widget_position_for_document_point(
      QPoint(original_bounds.x + original_bounds.width / 2, original_bounds.y + 12));
  send_mouse(*canvas, QEvent::MouseButtonPress, first_hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, first_hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(300);
  const bool first_session_opened =
      canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr;
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(200);

  // Session 2: click back into the committed glyphs.
  auto* committed = live_document.find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return;
  }
  const auto committed_bounds = committed->bounds();
  live_document.set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  accept_missing_psd_text_font_warning_if_present();
  const auto second_hit = canvas->widget_position_for_document_point(
      QPoint(committed_bounds.x + committed_bounds.width / 2, committed_bounds.y + 12));
  send_mouse(*canvas, QEvent::MouseButtonPress, second_hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, second_hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(300);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  const bool second_session_opened = editor != nullptr;
  // Committing swaps the session off the PSD-frame path and onto the transformed overlay, so the
  // two sessions genuinely take different click routes. That is the point of the test.
  const bool second_session_uses_overlay =
      editor != nullptr && editor->property("patchy.transformedPreviewOverlayActive").toBool();
  bool session_survived_click = false;
  int clicked_position = -1;
  int before_click_position = -1;
  if (editor != nullptr) {
    auto cursor = editor->textCursor();
    cursor.setPosition(0);
    editor->setTextCursor(cursor);
    QApplication::processEvents();
    before_click_position = editor->textCursor().position();
    // Click on the glyphs, the way a user starts a selection.
    QRect ink;
    if (auto* preview = preview_layer_for_editor(live_document, *editor); preview != nullptr) {
      if (const auto alpha = alpha_pixel_bounds_in_rows(preview->pixels(), 0, preview->pixels().height());
          alpha.has_value()) {
        ink = alpha->translated(preview->bounds().x, preview->bounds().y);
      }
    }
    if (!ink.isEmpty()) {
      // Routed the way the window system routes it, which is the whole point: the overlay sits
      // over the text, and a Qt::NoFocus overlay hands focus to the canvas behind it, which the
      // focus-loss auto-commit reads as a click-off.
      click_widget_like_a_user(*canvas, canvas->widget_position_for_document_point(
                                            QPoint(ink.center().x(), ink.top() + ink.height() / 2)));
      if (auto* still_open = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
          still_open != nullptr) {
        session_survived_click = true;
        clicked_position = still_open->textCursor().position();
      }
    }
  }

  if (canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr) {
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    process_events_for(150);
  }

  CHECK(first_session_opened);
  CHECK(second_session_opened);
  CHECK(second_session_uses_overlay);
  // The click must be claimed by the session, not fall through to the canvas as a "click off".
  CHECK(session_survived_click);
  // And it must move the caret to where it landed, not leave it where it was.
  CHECK(clicked_position > before_click_position);
}

std::vector<patchy::test::TestCase> text_transform_commit_tests_part2() {
  return {
      {"ui_psd_centered_point_text_keeps_center_on_commit",
       ui_psd_centered_point_text_keeps_center_on_commit},
      {"ui_psd_frame_text_second_session_still_takes_clicks",
       ui_psd_frame_text_second_session_still_takes_clicks},
      {"ui_psd_frame_text_highlight_matches_scaled_glyphs",
       ui_psd_frame_text_highlight_matches_scaled_glyphs},
      {"ui_transformed_text_click_returns_to_the_caret_it_drew",
       ui_transformed_text_click_returns_to_the_caret_it_drew},
      {"ui_transformed_text_press_drag_from_outside_session_selects_range",
       ui_transformed_text_press_drag_from_outside_session_selects_range},
      {"ui_psd_text_caret_follows_photoshop_leading", ui_psd_text_caret_follows_photoshop_leading},
      {"ui_psd_text_click_returns_to_the_caret_it_drew", ui_psd_text_click_returns_to_the_caret_it_drew},
      {"ui_psd_text_fixed_leading_commit_matches_photoshop_row_bands",
       ui_psd_text_fixed_leading_commit_matches_photoshop_row_bands},
      {"ui_psd_text_auto_leading_commit_matches_photoshop_row_bands",
       ui_psd_text_auto_leading_commit_matches_photoshop_row_bands},
      {"ui_psd_text_transformed_commit_keeps_photoshop_leading",
       ui_psd_text_transformed_commit_keeps_photoshop_leading},
      {"ui_psd_text_box_and_tracking_rasterize_match_photoshop",
       ui_psd_text_box_and_tracking_rasterize_match_photoshop},
      {"ui_psd_text_hv_scale_rasterize_matches_photoshop",
       ui_psd_text_hv_scale_rasterize_matches_photoshop},
      {"ui_snes_box_rotated_hscale_commit_matches_if_available",
       ui_snes_box_rotated_hscale_commit_matches_if_available},
      {"ui_restaurant_menu_dishes_commit_matches_photoshop_bands_if_available",
       ui_restaurant_menu_dishes_commit_matches_photoshop_bands_if_available},
      {"ui_restaurant_menu_other_layers_commit_match_if_available",
       ui_restaurant_menu_other_layers_commit_match_if_available},
      {"ui_restaurant_menu_box_text_edit_commit_keeps_leading_if_available",
       ui_restaurant_menu_box_text_edit_commit_keeps_leading_if_available},
      {"ui_psd_centered_text_commit_rounds_line_start_like_photoshop",
       ui_psd_centered_text_commit_rounds_line_start_like_photoshop},
      {"ui_psd_left_text_commit_rounds_each_glyph_like_photoshop",
       ui_psd_left_text_commit_rounds_each_glyph_like_photoshop},
      {"ui_psd_tracked_text_sweep_matches_photoshop_if_available",
       ui_psd_tracked_text_sweep_matches_photoshop_if_available},
      {"ui_psd_trailing_space_sweep_matches_photoshop_if_available",
       ui_psd_trailing_space_sweep_matches_photoshop_if_available},
      {"ui_psd_end_spaces_align_like_photoshop", ui_psd_end_spaces_align_like_photoshop},
      {"ui_psd_slanted_lines_ending_in_a_space_match_photoshop_if_available",
       ui_psd_slanted_lines_ending_in_a_space_match_photoshop_if_available},
      {"ui_psd_tools_tracked_box_text_matches_photoshop_if_available",
       ui_psd_tools_tracked_box_text_matches_photoshop_if_available},
      {"ui_psd_tools_small_tracking_centred_glyph_matches_photoshop_if_available",
       ui_psd_tools_small_tracking_centred_glyph_matches_photoshop_if_available},
      {"ui_psd_small_tracking_sweep_matches_photoshop_if_available",
       ui_psd_small_tracking_sweep_matches_photoshop_if_available},
      {"ui_dungeon_scroll_psd_text_commit_keeps_placement_if_available",
       ui_dungeon_scroll_psd_text_commit_keeps_placement_if_available},
      {"ui_psd_strong_anti_alias_commit_keeps_photoshop_weight_if_available",
       ui_psd_strong_anti_alias_commit_keeps_photoshop_weight_if_available},
      {"ui_la_methode_psd_text_commit_keeps_glyph_overhang_if_available",
       ui_la_methode_psd_text_commit_keeps_glyph_overhang_if_available},
      {"ui_la_methode_psd_text_commit_is_zoom_and_edit_independent_if_available",
       ui_la_methode_psd_text_commit_is_zoom_and_edit_independent_if_available},
      {"ui_la_methode_psd_text_preview_sits_on_photoshop_ink_if_available",
       ui_la_methode_psd_text_preview_sits_on_photoshop_ink_if_available},
      {"ui_la_methode_psd_text_commit_scrolled_with_selection_if_available",
       ui_la_methode_psd_text_commit_scrolled_with_selection_if_available},
      {"ui_la_methode_script_text_setter_matches_interactive_commit_if_available",
       ui_la_methode_script_text_setter_matches_interactive_commit_if_available},
      {"ui_layer_effects_psd_faux_bold_commit_matches_photoshop_if_available",
       ui_layer_effects_psd_faux_bold_commit_matches_photoshop_if_available},
      {"ui_dungeon_scroll_faux_bold_reads_as_faux_not_bold_if_available",
       ui_dungeon_scroll_faux_bold_reads_as_faux_not_bold_if_available},
      {"ui_psd_sheared_point_text_edit_lands_on_glyphs",
       ui_psd_sheared_point_text_edit_lands_on_glyphs},
      {"ui_duke_psd_text_runs_survive_reedit", ui_duke_psd_text_runs_survive_reedit},
      {"ui_cli_append_text_rerenders_and_roundtrips", ui_cli_append_text_rerenders_and_roundtrips},
      {"ui_text_tool_commits_rich_text_spans", ui_text_tool_commits_rich_text_spans},
      {"ui_text_options_follow_active_rich_text_span",
       ui_text_options_follow_active_rich_text_span},
      {"ui_psd_text_tracking_click_lands_on_glyphs", ui_psd_text_tracking_click_lands_on_glyphs},
      {"ui_psd_frame_text_tracking_click_lands_on_glyphs", ui_psd_frame_text_tracking_click_lands_on_glyphs},
      {"ui_title02_tracked_legacy_text_caret_matches_glyphs_if_available",
       ui_title02_tracked_legacy_text_caret_matches_glyphs_if_available},
  };
}
