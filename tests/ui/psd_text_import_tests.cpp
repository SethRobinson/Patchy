#include <QAbstractTextDocumentLayout>
#include <QTextBlock>

#include "ui/canvas_widget.hpp"
#include "ui/compatibility_report.hpp"
#include "ui/qt_paths.hpp"
#include "ui/text_layout.hpp"
#include "ui/text_render.hpp"
#include "ui/text_font_service.hpp"
#include "core/layer_render_utils.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_depth.hpp"
#include "ui/font_picker.hpp"
#include "formats/acv_curves_io.hpp"
#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "ui/layer_list_widget.hpp"
#include "ui/main_window.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_text_runs.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "local_psd_fixtures.hpp"
#include "psd_dynamic_text_fixture.hpp"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QStringList>
#include <QTest>
#include <QTextCursor>
#include <QTextEdit>
#include <QTimer>
#include <QWidget>
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <functional>
#include <iostream>
#include <limits>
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

// dark_document_bounds with the Type tool's box resize handles hidden: canvas.grab() paints
// them (canvas children with dark borders, just outside the frame), so a re-edit measure that
// keeps them reads their squares as text ink. A re-edit right after a commit shows them since
// issue 631 (the old handles no longer get reused and then deleted).
std::optional<QRect> dark_text_bounds_without_box_handles(patchy::ui::CanvasWidget& canvas, QRect document_rect) {
  std::vector<QWidget*> hidden;
  for (auto* child : canvas.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (child->isVisible() && child->property("patchy.textResizeHandle").toBool()) {
      child->hide();
      hidden.push_back(child);
    }
  }
  auto bounds = dark_document_bounds(canvas, document_rect);
  for (auto* child : hidden) {
    child->show();
  }
  return bounds;
}

void ui_imported_psd_text_uses_photoshop_frame_after_commit() {
  ensure_artifact_dir();
  const auto saved_path =
      QFileInfo(QStringLiteral("test-artifacts/imported-psd-text-frame-roundtrip.psd")).absoluteFilePath();
  QFile::remove(saved_path);

  patchy::Document document(420, 240, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(420, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(180, 60, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 140, 42), QColor(20, 20, 20, 255));

  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Imported", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{110, 90, 180, 60});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Imported";
  text_layer.metadata()[patchy::kLayerMetadataTextHtml] =
      "<span style=\"font-family:'Arial'; font-size:32px; color:#202020;\">Imported</span>";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "box";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "32";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "0";
  text_layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] = "v1\n0\t8\tcenter";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "320";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "80";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 0 0";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoxBounds] = "40 70 360 150";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoundingBox] = "110 90 290 132";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Text"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(115, 95));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  const QPoint expected_editor_origin(40, 70);
  CHECK(editor->property("patchy.documentTextX").toInt() == expected_editor_origin.x());
  CHECK(editor->property("patchy.documentTextY").toInt() == expected_editor_origin.y());
  CHECK(editor->property("patchy.documentTextWidth").toInt() == 320);
  CHECK(editor->property("patchy.documentTextHeight").toInt() == 80);
  CHECK(editor->property("patchy.documentTextAntiAlias").toInt() == 0);
  CHECK((editor->alignment() & Qt::AlignHCenter) != 0);

  auto* bottom_right = canvas->findChild<QWidget*>(QStringLiteral("textBoxResizeHandleBottomRight"));
  CHECK(bottom_right != nullptr);
  const auto width_before_resize = editor->property("patchy.documentTextWidth").toInt();
  const auto height_before_resize = editor->property("patchy.documentTextHeight").toInt();
  const auto handle_center = bottom_right->geometry().center();
  drag(*canvas, handle_center, handle_center + QPoint(44, 24));
  QApplication::processEvents();
  const QPoint committed_editor_origin(editor->property("patchy.documentTextX").toInt(),
                                       editor->property("patchy.documentTextY").toInt());
  const auto committed_editor_width = editor->property("patchy.documentTextWidth").toInt();
  const auto committed_editor_height = editor->property("patchy.documentTextHeight").toInt();
  CHECK(committed_editor_origin == expected_editor_origin);
  CHECK(committed_editor_width > width_before_resize);
  CHECK(committed_editor_height > height_before_resize);

  QTextCursor imported_cursor(editor->document());
  imported_cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(imported_cursor);
  editor->insertPlainText(QStringLiteral("!"));
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  canvas->set_show_transform_controls(false);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  CHECK(count_blended_document_pixels(*canvas, QRect(1, expected_editor_origin.y(), 418, 80),
                                      QColor(32, 32, 32), QColor(Qt::white), 2) == 0);
  auto* text_item = require_layer_item(*layer_list, QStringLiteral("Imported!"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(text_item);
  text_item->setSelected(true);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->property("patchy.documentTextX").toInt() == committed_editor_origin.x());
  CHECK(editor->property("patchy.documentTextY").toInt() == committed_editor_origin.y());
  CHECK(editor->property("patchy.documentTextWidth").toInt() == committed_editor_width);
  CHECK(editor->property("patchy.documentTextHeight").toInt() == committed_editor_height);
  CHECK((editor->alignment() & Qt::AlignHCenter) != 0);
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();

  bool saved = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QFileDialog*>(find_top_level_dialog(QStringLiteral("saveAsFileDialog")));
    CHECK(dialog != nullptr);
    dialog->selectFile(saved_path);
    saved = true;
    static_cast<QDialog*>(dialog)->accept();
  }));
  require_action(window, "fileSaveAsAction")->trigger();
  CHECK(saved);
  CHECK(QFileInfo::exists(saved_path));

  auto reopened_document = patchy::psd::DocumentIo::read_file(patchy::ui::to_filesystem_path(saved_path));
  patchy::ui::MainWindow reopened_window;
  show_window(reopened_window);
  reopened_window.add_document_session(std::move(reopened_document), QStringLiteral("Reopened Imported PSD Text"),
                                       saved_path);
  auto* reopened_canvas = require_canvas(reopened_window);
  reopened_canvas->set_zoom(1.0);
  QApplication::processEvents();
  auto* reopened_layer_list = reopened_window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(reopened_layer_list != nullptr);
  auto* reopened_text_item = require_layer_item(*reopened_layer_list, QStringLiteral("Imported!"));
  reopened_layer_list->clearSelection();
  reopened_layer_list->setCurrentItem(reopened_text_item);
  reopened_text_item->setSelected(true);
  QApplication::processEvents();

  require_action_by_text(reopened_window, QStringLiteral("Type"))->trigger();
  const auto reopened_hit_point =
      reopened_canvas->widget_position_for_document_point(committed_editor_origin + QPoint(8, 8));
  send_mouse(*reopened_canvas, QEvent::MouseButtonPress, reopened_hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*reopened_canvas, QEvent::MouseButtonRelease, reopened_hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* reopened_editor = reopened_canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(reopened_editor != nullptr);
  CHECK(reopened_editor->toPlainText() == QStringLiteral("Imported!"));
  CHECK(reopened_editor->property("patchy.documentTextX").toInt() == committed_editor_origin.x());
  CHECK(reopened_editor->property("patchy.documentTextY").toInt() == committed_editor_origin.y());
  CHECK(reopened_editor->property("patchy.documentTextWidth").toInt() == committed_editor_width);
  CHECK(reopened_editor->property("patchy.documentTextHeight").toInt() == committed_editor_height);
  send_key(*reopened_editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_psd_point_text_edit_origin_stays_at_glyph_top_after_transform() {
  // Regression: an imported PSD point-text layer stores its text transform translation at the
  // typographic baseline, which sits well below the visible glyph top.  Re-editing a freshly
  // imported layer correctly anchors the editor at the glyph top, but after applying any free
  // transform the editor anchor used to leap down to the baseline (~40-48px), making the text
  // jump on edit.  This locks the editor origin at the glyph top before and after a transform.
  patchy::Document document(420, 260, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(420, 260, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  // Visible glyphs occupy the top of the layer; the baseline is 48px below the visible top.
  auto pixels = solid_pixels(240, 70, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 200, 44), QColor(24, 24, 24, 255));

  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Continue", std::move(pixels));
  const auto text_layer_id = text_layer.id();
  text_layer.set_bounds(patchy::Rect{100, 100, 240, 70});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Continue";
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] = "v1\n0\t8\t48\t0\t0\t#181818\tArial";
  text_layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] = "v1\n0\t8\tleft";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "48";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#181818";
  text_layer.metadata()[patchy::kLayerMetadataTextBold] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "3";
  // Baseline origin: Y = 148 = visible top (100) + 48px ascent.  Both transforms match on import.
  text_layer.metadata()[patchy::kLayerMetadataTextTransform] = "1 0 0 1 100 148";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 100 148";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  document.add_layer(std::move(text_layer));
  document.set_active_layer(text_layer_id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("PSD Point Text Transform Edit"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  // Before any transform the editor anchors at the visible glyph top (~100), not the baseline (148).
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto initial_hit = canvas->widget_position_for_document_point(QPoint(140, 118));
  send_mouse(*canvas, QEvent::MouseButtonPress, initial_hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, initial_hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->toPlainText() == QStringLiteral("Continue"));
  const int initial_y = editor->property("patchy.documentTextY").toInt();
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  // The editor anchors at the visible glyph top (~100), well above the baseline origin (148).
  CHECK(initial_y <= 118);

  // Apply a free transform via the numeric Move controls; the exact delta does not matter, only
  // that it routes through commit_free_transform's text branch (status -> patchy_raster) which is
  // the path that used to flip the editor anchor down to the baseline.
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(true);
  QApplication::processEvents();
  auto* x_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformXSpin"));
  auto* apply = window.findChild<QPushButton*>(QStringLiteral("freeTransformApplyButton"));
  CHECK(x_spin != nullptr);
  CHECK(apply != nullptr);
  x_spin->setValue(x_spin->value() + 40.0);
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  apply->click();
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  const auto* moved = patchy::ui::MainWindowTestAccess::document(window).find_layer(text_layer_id);
  CHECK(moved != nullptr);
  CHECK(moved->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
  const auto moved_bounds = moved->bounds();
  // The composed text transform's translation Y is the (post-move) baseline origin.
  const auto moved_xform =
      QString::fromStdString(moved->metadata().at(patchy::kLayerMetadataTextTransform)).split(QLatin1Char(' '));
  CHECK(moved_xform.size() == 6);
  const int baseline_y = static_cast<int>(std::lround(moved_xform.at(5).toDouble()));
  // The glyphs still occupy the top of the layer, so the baseline sits well below the glyph top.
  CHECK(baseline_y - moved_bounds.y >= 30);

  // Re-open the editor over the moved glyphs.  The origin must still sit at the glyph top, not jump
  // down to the baseline the way it did before the fix.
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto reedit_hit =
      canvas->widget_position_for_document_point(QPoint(moved_bounds.x + 40, moved_bounds.y + 18));
  send_mouse(*canvas, QEvent::MouseButtonPress, reedit_hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, reedit_hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* reedit = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(reedit != nullptr);
  CHECK(reedit->toPlainText() == QStringLiteral("Continue"));
  const int after_y = reedit->property("patchy.documentTextY").toInt();
  send_key(*reedit, Qt::Key_Escape);
  QApplication::processEvents();
  // Before the fix this parked the editor on the baseline (~the +48px jump the bug report describes).
  // The origin must stay near the glyph top, comfortably above the baseline.
  CHECK(after_y <= baseline_y - 30);
  CHECK(after_y <= moved_bounds.y + 16);
}

// One point-text layer per session, re-rendered through a numeric Free Transform (X + 40), so
// the raster comes back from the stored transform's anchor.
struct TextAnchorProbe {
  patchy::Rect bounds;
  std::vector<std::uint8_t> bytes;
  double tx{0.0};
  double ty{0.0};
};

TextAnchorProbe text_anchor_probe(patchy::ui::MainWindow& window, double anchor_y) {
  patchy::Document document(420, 260, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(420, 260, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(240, 70, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 200, 44), QColor(24, 24, 24, 255));
  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Anchor", std::move(pixels));
  const auto id = text_layer.id();
  text_layer.set_bounds(patchy::Rect{100, 100, 240, 70});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Anchor";
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] = "v1\n0\t6\t48\t0\t0\t#181818\tArial";
  text_layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] = "v1\n0\t6\tleft";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "48";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#181818";
  text_layer.metadata()[patchy::kLayerMetadataTextBold] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "3";
  text_layer.metadata()[patchy::kLayerMetadataTextTransform] =
      patchy::serialize_layer_affine_transform(patchy::LayerAffineTransform{1.0, 0.0, 0.0, 1.0, 100.0, anchor_y});
  document.add_layer(std::move(text_layer));
  document.set_active_layer(id);
  window.add_document_session(std::move(document), QStringLiteral("Text Anchor %1").arg(anchor_y));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  auto* x_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformXSpin"));
  auto* apply = window.findChild<QPushButton*>(QStringLiteral("freeTransformApplyButton"));
  CHECK(x_spin != nullptr);
  CHECK(apply != nullptr);
  if (x_spin == nullptr || apply == nullptr) {
    return {};
  }
  x_spin->setValue(x_spin->value() + 40.0);
  QApplication::processEvents();
  apply->click();
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  TextAnchorProbe probe;
  const auto* moved = std::as_const(patchy::ui::MainWindowTestAccess::document(window)).find_layer(id);
  CHECK(moved != nullptr);
  if (moved == nullptr) {
    return probe;
  }
  CHECK(moved->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
  probe.bounds = moved->bounds();
  const auto data = moved->pixels().data();
  probe.bytes.assign(data.begin(), data.end());
  const auto transform = patchy::parse_layer_affine_transform(moved->metadata().at(patchy::kLayerMetadataTextTransform));
  CHECK(transform.has_value());
  if (transform.has_value()) {
    probe.tx = (*transform)[4];
    probe.ty = (*transform)[5];
  }
  return probe;
}

// Photoshop rasterizes type from its anchor rounded to a whole pixel (halves up): ty 148.3
// renders exactly like 148.0 and 148.5 exactly like 149.0, while the stored transform keeps
// the fraction (photoshop-text-anchor-*.psd pin the same rule on Photoshop's own rasters).
void ui_text_transform_rerender_rounds_anchor_like_photoshop() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto whole = text_anchor_probe(window, 148.0);
  const auto below_half = text_anchor_probe(window, 148.3);
  const auto half = text_anchor_probe(window, 148.5);
  const auto next = text_anchor_probe(window, 149.0);
  CHECK(!whole.bytes.empty());

  CHECK(below_half.bounds.x == whole.bounds.x);
  CHECK(below_half.bounds.y == whole.bounds.y);
  CHECK(below_half.bounds.width == whole.bounds.width);
  CHECK(below_half.bounds.height == whole.bounds.height);
  CHECK(below_half.bytes == whole.bytes);

  CHECK(half.bounds.x == next.bounds.x);
  CHECK(half.bounds.y == next.bounds.y);
  CHECK(half.bounds.width == next.bounds.width);
  CHECK(half.bounds.height == next.bounds.height);
  CHECK(half.bytes == next.bytes);

  CHECK(next.bounds.x == whole.bounds.x);
  CHECK(next.bounds.y == whole.bounds.y + 1);
  CHECK(next.bytes == whole.bytes);

  // The numeric move composed a whole-pixel delta; the anchor's fraction survived it.
  CHECK(std::abs(whole.tx - 140.0) < 1e-9);
  CHECK(std::abs(below_half.ty - 148.3) < 1e-9);
  CHECK(std::abs(half.ty - 148.5) < 1e-9);
}

// Every /BoxBounds top written into the PSD's engine data, in layer order.
std::vector<double> box_bounds_tops_in_psd(const std::vector<std::uint8_t>& bytes) {
  std::vector<double> tops;
  const std::string haystack(bytes.begin(), bytes.end());
  const std::string key = "/BoxBounds [ ";
  std::size_t at = 0;
  while ((at = haystack.find(key, at)) != std::string::npos) {
    std::istringstream stream(haystack.substr(at + key.size(), 64));
    double left = 0.0;
    double top = 0.0;
    stream >> left >> top;
    tops.push_back(top);
    at += key.size();
  }
  return tops;
}

std::optional<double> layer_metric(const patchy::Layer& layer, const char* key) {
  const auto found = layer.metadata().find(key);
  if (found == layer.metadata().end()) {
    return std::nullopt;
  }
  return std::stod(found->second);
}

// Patchy-authored text re-renders in Photoshop where Patchy drew it: a box commit records how far
// Qt's first baseline sits below Photoshop's box rule (winAscent minus typo ascender at the size)
// and the writer moves /BoxBounds down by it; a point commit records its real first baseline and
// the writer anchors ty there (not at the ink bottom of the "y" descender); both record Qt's line
// pitch as the paragraph auto-leading fraction. The saved PSD reopens with the frame where it was
// (no jump entering the layer) and re-saves the same type blocks. The document is kept under
// test-artifacts so the Photoshop read-back can be re-measured by COM
// (docs/text-render-calibration-patchy-authored.md).
void ui_text_commit_records_photoshop_baseline_metrics_and_round_trips_psd() {
  skip_without_arial_for_psd_text_preview();
  patchy::ui::MainWindow window;
  show_window(window);
  // The second box reaches document y 890 at zoom 1, so the canvas must be taller than
  // show_window's 780 px window gives it. The window used to grow past that on its own
  // because the right column's panel floors exceeded the offscreen screen; they fit the
  // screen now (issue 108), so ask for the height explicitly.
  window.resize(1180, 1000);
  QApplication::processEvents();
  patchy::Document document(1200, 900, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(1200, 900, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  // 72 ppi so the options bar's 96 pt is 96 px (the default 300 ppi would make it 400 px).
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  window.add_document_session(std::move(document), QStringLiteral("Baseline Metrics"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  canvas->set_primary_color(QColor(0, 0, 0));
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  const auto set_type_tool = [&window] {
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    QApplication::processEvents();
    auto* font_combo = window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
    auto* size_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
    CHECK(font_combo != nullptr && size_spin != nullptr);
    if (font_combo != nullptr && size_spin != nullptr) {
      font_combo->setCurrentFont(QFont(QStringLiteral("Arial")));
      size_spin->setValue(96.0);  // 96 pt at the default 72 ppi = 96 px
      QApplication::processEvents();
    }
  };
  const auto commit_editor = [&window, canvas] {
    process_events_for(150);
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    process_events_for(150);
    CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
    return patchy::ui::MainWindowTestAccess::document(window).active_layer_id();
  };
  const auto create_box = [&](QPoint top_left, QPoint bottom_right, const QString& text) {
    set_type_tool();
    drag(*canvas, canvas->widget_position_for_document_point(top_left),
         canvas->widget_position_for_document_point(bottom_right));
    QApplication::processEvents();
    auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return std::optional<patchy::LayerId>{};
    }
    CHECK(editor->property("patchy.documentTextFlow").toString() == QStringLiteral("box"));
    editor->setPlainText(text);
    QApplication::processEvents();
    return commit_editor();
  };

  const QPoint box_top_left(100, 100);
  const auto box_id = create_box(box_top_left, QPoint(900, 380), QStringLiteral("Hey everyone!"));
  CHECK(box_id.has_value());

  set_type_tool();
  patchy::ui::MainWindowTestAccess::add_text_at(window, QPoint(100, 480));
  QApplication::processEvents();
  auto* point_editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(point_editor != nullptr);
  if (point_editor == nullptr) {
    return;
  }
  point_editor->setPlainText(QStringLiteral("Hey"));
  QApplication::processEvents();
  const auto point_id = commit_editor();
  CHECK(point_id.has_value());

  const auto two_line_id = create_box(QPoint(100, 620), QPoint(900, 890), QStringLiteral("Two\nlines"));
  CHECK(two_line_id.has_value());
  if (!box_id.has_value() || !point_id.has_value() || !two_line_id.has_value()) {
    return;
  }

  QFont arial(QStringLiteral("Arial"));
  arial.setPixelSize(96);
  const QFontMetricsF metrics(arial);
  const double expected_inset = metrics.ascent() - metrics.capHeight();
  std::printf("  Arial 96: ascent %.2f cap %.2f -> expected inset %.2f, line spacing %.2f\n", metrics.ascent(),
              metrics.capHeight(), expected_inset, metrics.lineSpacing());
  std::fflush(stdout);
  CHECK(expected_inset > 12.0);  // Arial: (0.905 - 0.716) em

  const auto* box_layer = std::as_const(live_document).find_layer(*box_id);
  const auto* point_layer = std::as_const(live_document).find_layer(*point_id);
  const auto* two_line_layer = std::as_const(live_document).find_layer(*two_line_id);
  CHECK(box_layer != nullptr && point_layer != nullptr && two_line_layer != nullptr);
  if (box_layer == nullptr || point_layer == nullptr || two_line_layer == nullptr) {
    return;
  }
  const auto box_inset = layer_metric(*box_layer, patchy::kLayerMetadataTextBoxBaselineInset);
  const auto box_baseline = layer_metric(*box_layer, patchy::kLayerMetadataTextFirstBaseline);
  const auto box_leading = layer_metric(*box_layer, patchy::kLayerMetadataTextAutoLeading);
  const auto point_baseline = layer_metric(*point_layer, patchy::kLayerMetadataTextFirstBaseline);
  const auto point_leading = layer_metric(*point_layer, patchy::kLayerMetadataTextAutoLeading);
  const auto two_line_leading = layer_metric(*two_line_layer, patchy::kLayerMetadataTextAutoLeading);
  CHECK(box_inset.has_value() && box_baseline.has_value() && box_leading.has_value());
  CHECK(point_baseline.has_value() && point_leading.has_value());
  CHECK(!point_layer->metadata().contains(patchy::kLayerMetadataTextBoxBaselineInset));
  CHECK(two_line_leading.has_value());
  if (!box_inset.has_value() || !box_baseline.has_value() || !box_leading.has_value() ||
      !point_baseline.has_value() || !two_line_leading.has_value()) {
    return;
  }
  std::printf("  box inset %.3f baseline %.3f leading %.4f | point baseline %.3f | two-line leading %.4f\n",
              *box_inset, *box_baseline, *box_leading, *point_baseline, *two_line_leading);
  std::fflush(stdout);
  CHECK(std::abs(*box_inset - expected_inset) < 0.75);
  // The box raster may start a bleed row or two above the frame; the baseline it records is from
  // its own top row, so raster top + baseline is the frame top + Qt's ascent.
  CHECK(std::abs((box_layer->bounds().y + *box_baseline) - (box_top_left.y() + metrics.ascent())) < 1.0);
  // Point text: the raster starts at the layout top, the baseline is one ascent down, and the
  // "y" descender puts the ink bottom well below it (the old anchor).
  CHECK(std::abs(*point_baseline - metrics.ascent()) < 1.0);
  const auto point_ink = patchy::visible_alpha_local_bounds(point_layer->pixels());
  CHECK(point_ink.has_value());
  if (point_ink.has_value()) {
    CHECK(point_ink->y + point_ink->height > *point_baseline + 10.0);
  }
  // Qt advances by the line height (ascent + descent + leading, whole pixels); the two-line layer
  // measured its real second baseline, the single-line ones the first line's height.
  CHECK(std::abs(*two_line_leading * 96.0 - std::ceil(metrics.lineSpacing())) < 1.5);
  CHECK(std::abs(*box_leading - *two_line_leading) < 0.02);
  CHECK(*two_line_leading > 1.0 && *two_line_leading < 1.3);

  // The saved PSD carries the metrics as Photoshop geometry.
  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(live_document);
  {
    std::filesystem::create_directories("test-artifacts");
    std::ofstream out("test-artifacts/text_baseline_check.psd", std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  const auto transforms = tysh_transforms_in_psd(bytes);
  const auto box_tops = box_bounds_tops_in_psd(bytes);
  CHECK(transforms.size() == 3U);
  CHECK(box_tops.size() == 2U);
  if (transforms.size() != 3U || box_tops.size() != 2U) {
    return;
  }
  // Layer order in the file: box, point, two-line (bottom to top). The box origins moved down by
  // the inset; /BoxBounds stays at the origin.
  CHECK(std::abs(transforms[0][5] - (box_top_left.y() + *box_inset)) < 1e-6);
  CHECK(std::abs(box_tops[0]) < 0.001);
  CHECK(std::abs(box_tops[1]) < 0.001);
  CHECK(std::abs(transforms[1][5] - (point_layer->bounds().y + *point_baseline)) < 0.001);
  const std::string haystack(bytes.begin(), bytes.end());
  bool found_fraction = false;
  const std::string key = "/AutoLeading ";
  for (auto at = haystack.find(key); at != std::string::npos; at = haystack.find(key, at + key.size())) {
    const auto value_text = haystack.substr(at + key.size(), 32);
    if (value_text.rfind("true", 0) == 0 || value_text.rfind("false", 0) == 0) {
      continue;
    }
    found_fraction = found_fraction || std::abs(std::strtod(value_text.c_str(), nullptr) - *two_line_leading) < 0.0001;
  }
  CHECK(found_fraction);

  // Reopen: the frame is back at the transform origin, entering the layer does not move it, and a
  // re-save writes the same type blocks.
  auto reopened_document = patchy::psd::DocumentIo::read(bytes);
  const patchy::Layer* reopened_box = nullptr;
  for (const auto& layer : reopened_document.layers()) {
    if (layer.name() == box_layer->name()) {
      reopened_box = &layer;
    }
  }
  CHECK(reopened_box != nullptr);
  if (reopened_box == nullptr) {
    return;
  }
  CHECK(!reopened_box->metadata().contains(patchy::kLayerMetadataTextLayoutMode));
  const auto reopened_inset = layer_metric(*reopened_box, patchy::kLayerMetadataTextBoxBaselineInset);
  CHECK(reopened_inset.has_value() && std::abs(*reopened_inset - *box_inset) < 0.001);
  CHECK(reopened_box->metadata().at(patchy::kLayerMetadataPsdTextBoxBounds).rfind("0 0 ", 0) == 0);
  CHECK(reopened_box->metadata().at(patchy::kLayerMetadataPsdTextBounds).rfind("0 0 ", 0) == 0);
  CHECK(reopened_box->bounds().y == box_layer->bounds().y);
  const auto reopened_box_transform =
      patchy::parse_layer_affine_transform(reopened_box->metadata().at(patchy::kLayerMetadataTextTransform));
  CHECK(reopened_box_transform.has_value());
  if (reopened_box_transform.has_value()) {
    CHECK(std::abs((*reopened_box_transform)[5] - box_top_left.y()) < 1e-9);
  }
  const auto reopened_bytes = patchy::psd::DocumentIo::write_layered_rgb8(reopened_document);
  const auto reopened_transforms = tysh_transforms_in_psd(reopened_bytes);
  const auto reopened_tops = box_bounds_tops_in_psd(reopened_bytes);
  CHECK(reopened_transforms.size() == 3U && reopened_tops.size() == 2U);
  if (reopened_transforms.size() == 3U && reopened_tops.size() == 2U) {
    for (std::size_t index = 0; index < 3U; ++index) {
      CHECK(std::abs(reopened_transforms[index][5] - transforms[index][5]) < 1e-6);
    }
    CHECK(std::abs(reopened_tops[0] - box_tops[0]) < 1e-6);
    CHECK(std::abs(reopened_tops[1] - box_tops[1]) < 1e-6);
  }

  patchy::ui::MainWindow reopened_window;
  show_window(reopened_window);
  reopened_window.add_document_session(std::move(reopened_document), QStringLiteral("Reopened Baseline Metrics"));
  auto* reopened_canvas = require_canvas(reopened_window);
  reopened_canvas->set_zoom(1.0);
  QApplication::processEvents();
  auto* reopened_layer_list = reopened_window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(reopened_layer_list != nullptr);
  if (reopened_layer_list == nullptr) {
    return;
  }
  auto* reopened_item = require_layer_item(*reopened_layer_list, QString::fromStdString(box_layer->name()));
  reopened_layer_list->clearSelection();
  reopened_layer_list->setCurrentItem(reopened_item);
  reopened_item->setSelected(true);
  QApplication::processEvents();
  require_action_by_text(reopened_window, QStringLiteral("Type"))->trigger();
  const auto hit = reopened_canvas->widget_position_for_document_point(box_top_left + QPoint(60, 60));
  send_mouse(*reopened_canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*reopened_canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* reopened_editor = reopened_canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(reopened_editor != nullptr);
  if (reopened_editor == nullptr) {
    return;
  }
  CHECK(reopened_editor->toPlainText() == QStringLiteral("Hey everyone!"));
  CHECK(reopened_editor->property("patchy.documentTextX").toInt() == box_top_left.x());
  CHECK(reopened_editor->property("patchy.documentTextY").toInt() == box_top_left.y());
  send_key(*reopened_editor, Qt::Key_Escape);
  QApplication::processEvents();
}

// A Patchy PSD saved before the layout metrics existed: point text anchored at its ink bottom
// (the "y" descender), no metrics. The post-open pass lays the text out again, records the
// metrics from that layout, moves ty onto the real first baseline (PSD transform and local rects
// along with it) and leaves the pixels alone; entering the layer afterwards does not move it, and
// the re-save is on the new convention.
void ui_reopened_old_convention_point_text_migrates_to_baseline_anchor() {
  skip_without_arial_for_psd_text_preview();
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::Document document(800, 400, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(800, 400, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  window.add_document_session(std::move(document), QStringLiteral("Old Convention"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  canvas->set_primary_color(QColor(0, 0, 0));
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  auto* font_combo = window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
  auto* size_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
  CHECK(font_combo != nullptr && size_spin != nullptr);
  if (font_combo == nullptr || size_spin == nullptr) {
    return;
  }
  font_combo->setCurrentFont(QFont(QStringLiteral("Arial")));
  size_spin->setValue(96.0);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::add_text_at(window, QPoint(100, 120));
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  editor->setPlainText(QStringLiteral("Hey"));
  QApplication::processEvents();
  process_events_for(150);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);
  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  const auto id = live_document.active_layer_id();
  CHECK(id.has_value());
  if (!id.has_value()) {
    return;
  }
  auto* layer = live_document.find_layer(*id);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  const auto first_baseline = layer_metric(*layer, patchy::kLayerMetadataTextFirstBaseline);
  CHECK(first_baseline.has_value());
  const auto ink = patchy::visible_alpha_local_bounds(layer->pixels());
  CHECK(ink.has_value());
  if (!first_baseline.has_value() || !ink.has_value()) {
    return;
  }
  const auto layer_name = layer->name();
  const auto original_bounds = layer->bounds();
  const double ink_bottom = ink->y + ink->height;
  CHECK(ink_bottom > *first_baseline + 10.0);
  // Strip the metrics: the writer falls back to the ink bottom, the pre-metrics convention.
  layer->metadata().erase(patchy::kLayerMetadataTextFirstBaseline);
  layer->metadata().erase(patchy::kLayerMetadataTextBoxBaselineInset);
  layer->metadata().erase(patchy::kLayerMetadataTextAutoLeading);
  const auto old_bytes = patchy::psd::DocumentIo::write_layered_rgb8(live_document);
  const auto old_transforms = tysh_transforms_in_psd(old_bytes);
  CHECK(old_transforms.size() == 1U);
  if (old_transforms.size() != 1U) {
    return;
  }
  CHECK(std::abs(old_transforms[0][5] - (original_bounds.y + ink_bottom)) < 0.001);

  auto reopened = patchy::psd::DocumentIo::read(old_bytes);
  patchy::ui::MainWindow reopened_window;
  show_window(reopened_window);
  patchy::ui::MainWindowTestAccess::record_text_layout_metrics_for_reopened_text(reopened_window, reopened);
  const patchy::Layer* migrated = nullptr;
  for (const auto& candidate : reopened.layers()) {
    if (candidate.name() == layer_name) {
      migrated = &candidate;
    }
  }
  CHECK(migrated != nullptr);
  if (migrated == nullptr) {
    return;
  }
  const auto migrated_baseline = layer_metric(*migrated, patchy::kLayerMetadataTextFirstBaseline);
  CHECK(migrated_baseline.has_value() && std::abs(*migrated_baseline - *first_baseline) < 0.01);
  CHECK(migrated->bounds().y == original_bounds.y);
  const auto migrated_transform =
      patchy::parse_layer_affine_transform(migrated->metadata().at(patchy::kLayerMetadataTextTransform));
  const auto migrated_psd_transform =
      patchy::parse_layer_affine_transform(migrated->metadata().at(patchy::kLayerMetadataPsdTextTransform));
  CHECK(migrated_transform.has_value() && migrated_psd_transform.has_value());
  if (!migrated_transform.has_value() || !migrated_psd_transform.has_value()) {
    return;
  }
  std::printf("  old ty %.2f -> migrated ty %.2f (raster top %d, baseline %.2f)\n", old_transforms[0][5],
              (*migrated_transform)[5], original_bounds.y, *first_baseline);
  std::fflush(stdout);
  CHECK(std::abs((*migrated_transform)[5] - (original_bounds.y + *first_baseline)) < 0.01);
  CHECK(std::abs((*migrated_transform)[5] - (*migrated_psd_transform)[5]) < 1e-9);
  const auto bounding_box = migrated->metadata().at(patchy::kLayerMetadataPsdTextBoundingBox);
  std::istringstream box_stream(bounding_box);
  double box_left = 0.0;
  double box_top = 0.0;
  double box_right = 0.0;
  double box_bottom = 0.0;
  box_stream >> box_left >> box_top >> box_right >> box_bottom;
  // Ink relative to the new origin: the descender hangs below the baseline.
  CHECK(std::abs(box_bottom - (ink_bottom - *first_baseline)) < 0.01);
  CHECK(std::abs(box_top - (ink->y - *first_baseline)) < 0.01);

  const auto new_bytes = patchy::psd::DocumentIo::write_layered_rgb8(reopened);
  const auto new_transforms = tysh_transforms_in_psd(new_bytes);
  CHECK(new_transforms.size() == 1U);
  if (new_transforms.size() == 1U) {
    CHECK(std::abs(new_transforms[0][5] - (original_bounds.y + *first_baseline)) < 0.01);
  }

  // Entering the migrated layer keeps it where it is.
  reopened_window.add_document_session(std::move(reopened), QStringLiteral("Reopened Old Convention"));
  auto* reopened_canvas = require_canvas(reopened_window);
  reopened_canvas->set_zoom(1.0);
  QApplication::processEvents();
  auto* reopened_layer_list = reopened_window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(reopened_layer_list != nullptr);
  if (reopened_layer_list == nullptr) {
    return;
  }
  auto* item = require_layer_item(*reopened_layer_list, QString::fromStdString(layer_name));
  reopened_layer_list->clearSelection();
  reopened_layer_list->setCurrentItem(item);
  item->setSelected(true);
  QApplication::processEvents();
  require_action_by_text(reopened_window, QStringLiteral("Type"))->trigger();
  const auto hit = reopened_canvas->widget_position_for_document_point(
      QPoint(original_bounds.x + ink->x + 10, original_bounds.y + ink->y + 10));
  send_mouse(*reopened_canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*reopened_canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* reopened_editor = reopened_canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(reopened_editor != nullptr);
  if (reopened_editor == nullptr) {
    return;
  }
  CHECK(reopened_editor->toPlainText() == QStringLiteral("Hey"));
  QTextCursor cursor(reopened_editor->document());
  cursor.movePosition(QTextCursor::End);
  reopened_editor->setTextCursor(cursor);
  reopened_editor->insertPlainText(QStringLiteral("!"));
  QApplication::processEvents();
  process_events_for(150);
  require_action_by_text(reopened_window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);
  const auto& reopened_document = patchy::ui::MainWindowTestAccess::document(reopened_window);
  const patchy::Layer* recommitted = nullptr;
  for (const auto& candidate : reopened_document.layers()) {
    if (candidate.name() == layer_name || candidate.name() == "Hey!") {
      recommitted = &candidate;
    }
  }
  CHECK(recommitted != nullptr);
  if (recommitted == nullptr) {
    return;
  }
  CHECK(recommitted->metadata().at(patchy::kLayerMetadataText) == "Hey!");
  std::printf("  recommit bounds %d,%d -> %d,%d\n", original_bounds.x, original_bounds.y, recommitted->bounds().x,
              recommitted->bounds().y);
  std::fflush(stdout);
  CHECK(std::abs(recommitted->bounds().y - original_bounds.y) <= 1);
  CHECK(std::abs(recommitted->bounds().x - original_bounds.x) <= 1);
}

// Photoshop keeps a fractional click point (tx 100.4, ty 60.6) and renders from its rounding.
// Editing box text without moving it keeps that fraction in the stored transform (so the layer
// reopens in Photoshop where it was) while the raster lands on the rounded origin.
void ui_box_text_edit_keeps_fractional_anchor() {
  patchy::Document document(420, 260, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(420, 260, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(180, 64, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 150, 40), QColor(32, 32, 32, 255));
  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Boxed", std::move(pixels));
  const auto id = text_layer.id();
  // Bounds at the ROUNDED anchor (100.4 -> 100, 60.6 -> 61), where a Photoshop import lands.
  text_layer.set_bounds(patchy::Rect{100, 61, 180, 64});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Boxed";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "box";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "36";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextBold] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "3";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "180";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "64";
  text_layer.metadata()[patchy::kLayerMetadataTextTransform] =
      patchy::serialize_layer_affine_transform(patchy::LayerAffineTransform{1.0, 0.0, 0.0, 1.0, 100.4, 60.6});
  document.add_layer(std::move(text_layer));
  document.set_active_layer(id);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Fractional Box Anchor"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(150, 90));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->toPlainText() == QStringLiteral("Boxed"));
  CHECK(editor->property("patchy.documentTextX").toInt() == 100);
  CHECK(editor->property("patchy.documentTextY").toInt() == 61);
  QTextCursor cursor(editor->document());
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  editor->insertPlainText(QStringLiteral("!"));
  QApplication::processEvents();

  // Ctrl+T commits the editor before starting its session; Escape then cancels the session.
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  send_key(*canvas, Qt::Key_Escape);
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  const auto* committed = std::as_const(patchy::ui::MainWindowTestAccess::document(window)).find_layer(id);
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return;
  }
  CHECK(committed->metadata().at(patchy::kLayerMetadataText) == "Boxed!");
  // The box raster is placed at the rounded frame origin; its buffer carries the line
  // clip band's top bleed above the frame, so y sits at most a few rows above 61.
  CHECK(committed->bounds().x == 100);
  CHECK(committed->bounds().y <= 61);
  CHECK(committed->bounds().y >= 57);
  const auto transform =
      patchy::parse_layer_affine_transform(committed->metadata().at(patchy::kLayerMetadataTextTransform));
  CHECK(transform.has_value());
  if (transform.has_value()) {
    CHECK(std::abs((*transform)[4] - 100.4) < 1e-9);
    CHECK(std::abs((*transform)[5] - 60.6) < 1e-9);
  }
}

void ui_imported_psd_text_preview_preserves_paragraph_layout() {
  skip_without_arial_for_psd_text_preview();
  patchy::Document document(520, 280, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(520, 280, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(340, 150, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 300, 120), QColor(20, 20, 20, 255));

  const std::string first = "Speed Mode - Hold down TAB and the entire game will run faster than usual.";
  const std::string second = "Saving your game - Find a Save Machine and use it.";
  const std::string text = first + "\n" + second;
  const auto first_length = static_cast<int>(first.size()) + 1;
  const auto second_length = static_cast<int>(second.size());

  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Imported Paragraph Layout", std::move(pixels));
  const auto text_layer_id = text_layer.id();
  text_layer.set_bounds(patchy::Rect{80, 80, 340, 150});
  text_layer.metadata()[patchy::kLayerMetadataText] = text;
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] =
      "v2\n0\t" + std::to_string(text.size()) + "\t28\t1\t0\t#202020\tArial\t86.4";
  text_layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] =
      "v2\n0\t" + std::to_string(first_length) + "\tleft\t-24\t24\t0\t0\t24\n" +
      std::to_string(first_length) + '\t' + std::to_string(second_length) + "\tleft\t-24\t24\t0\t0\t0";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "box";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "28";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextBold] = "true";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "3";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "300";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "150";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 0 0";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoxBounds] = "80 80 380 230";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoundingBox] = "80 80 380 210";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Paragraph Layout"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(90, 90));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  // Raster-preview sessions render live from entry.
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  const auto first_block = editor->document()->begin();
  CHECK(first_block.isValid());
  const auto first_format = first_block.blockFormat();
  CHECK(std::abs(first_format.leftMargin() - 24.0) < 0.5);
  CHECK(std::abs(first_format.textIndent() + 24.0) < 0.5);
  CHECK(std::abs(first_format.bottomMargin() - 24.0) < 0.5);

  QTextCursor cursor(editor->document());
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  editor->insertPlainText(QStringLiteral("!"));
  cursor = editor->textCursor();
  cursor.deletePreviousChar();
  editor->setTextCursor(cursor);
  process_events_for(120);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());

  const auto* layout = editor->document()->documentLayout();
  CHECK(layout != nullptr);
  const auto preview_first_block = editor->document()->begin();
  CHECK(preview_first_block.isValid());
  const auto* first_text_layout = preview_first_block.layout();
  CHECK(first_text_layout != nullptr);
  CHECK(first_text_layout->lineCount() >= 2);
  const auto second_block = preview_first_block.next();
  CHECK(second_block.isValid());
  const auto* second_text_layout = second_block.layout();
  CHECK(second_text_layout != nullptr);
  CHECK(second_text_layout->lineCount() >= 1);

  const auto first_block_rect = layout->blockBoundingRect(preview_first_block);
  const auto second_block_rect = layout->blockBoundingRect(second_block);
  const auto first_line = first_text_layout->lineAt(0);
  const auto wrapped_line = first_text_layout->lineAt(1);
  const auto last_wrapped_line = first_text_layout->lineAt(first_text_layout->lineCount() - 1);
  const auto second_line = second_text_layout->lineAt(0);
  const auto first_y = static_cast<int>(std::floor(first_block_rect.top() + first_line.y()));
  const auto wrapped_y = static_cast<int>(std::floor(first_block_rect.top() + wrapped_line.y()));
  const auto last_wrapped_y = static_cast<int>(std::floor(first_block_rect.top() + last_wrapped_line.y()));
  const auto second_y = static_cast<int>(std::floor(second_block_rect.top() + second_line.y()));
  CHECK(second_y - last_wrapped_y > static_cast<int>(std::round(last_wrapped_line.height())) + 12);

  const QPoint preview_origin(editor->property("patchy.documentTextX").toInt(),
                              editor->property("patchy.documentTextY").toInt());
  const auto preview_width = std::max(1, editor->property("patchy.documentTextWidth").toInt());
  const auto first_line_bounds =
      dark_document_bounds(*canvas, QRect(preview_origin.x(), preview_origin.y() + std::max(0, first_y - 2),
                                          preview_width, 36));
  const auto wrapped_line_bounds =
      dark_document_bounds(*canvas, QRect(preview_origin.x(), preview_origin.y() + std::max(0, wrapped_y - 2),
                                          preview_width, 40));
  const auto last_wrapped_line_bounds =
      dark_document_bounds(*canvas, QRect(preview_origin.x(), preview_origin.y() + std::max(0, last_wrapped_y - 2),
                                          preview_width, 40));
  const auto second_line_bounds =
      dark_document_bounds(*canvas, QRect(preview_origin.x(), preview_origin.y() + std::max(0, second_y - 2),
                                          preview_width, 40));
  CHECK(first_line_bounds.has_value());
  CHECK(wrapped_line_bounds.has_value());
  CHECK(last_wrapped_line_bounds.has_value());
  CHECK(second_line_bounds.has_value());
  CHECK(wrapped_line_bounds->left() >= first_line_bounds->left() + 16);
  CHECK(second_line_bounds->top() >= last_wrapped_line_bounds->bottom() + 12);

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
  const auto* committed_layer = patchy::ui::MainWindowTestAccess::document(window).find_layer(text_layer_id);
  CHECK(committed_layer != nullptr);
  const auto& committed_runs = committed_layer->metadata().at(patchy::kLayerMetadataTextRuns);
  CHECK(committed_runs.find("v2\n") == 0);
  CHECK(committed_runs.find("\t86.4") != std::string::npos ||
        committed_runs.find("\t86.400000000000006") != std::string::npos);
}

void ui_imported_psd_box_text_preview_uses_visual_bounds_after_edit() {
  skip_without_arial_for_psd_text_preview();
  patchy::Document document(360, 220, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(360, 220, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(220, 115, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 150, 95), QColor(24, 24, 24, 255));

  const std::string text = "Alpha Alpha\nBeta Beta\nGamma Gamma";
  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Imported Visual Bounds", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{50, 50, 220, 115});
  text_layer.metadata()[patchy::kLayerMetadataText] = text;
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] =
      "v1\n0\t" + std::to_string(text.size()) + "\t28\t1\t0\t#202020\tArial";
  text_layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] =
      "v1\n0\t" + std::to_string(text.size()) + "\tleft";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "box";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "28";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextBold] = "true";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "3";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "220";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "80";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 50 60";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoxBounds] = "0 0 220 80";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoundingBox] = "0 -10 180 105";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Visual Bounds"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(58, 64));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  // Raster-preview sessions render live from entry.
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.documentTextX").toInt() == 50);
  CHECK(editor->property("patchy.documentTextY").toInt() == 60);
  CHECK(editor->property("patchy.documentTextWidth").toInt() == 220);
  CHECK(editor->property("patchy.documentTextHeight").toInt() == 80);

  QTextCursor cursor(editor->document());
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  editor->insertPlainText(QStringLiteral("!"));
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  process_events_for(160);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());

  const auto bounds = dark_document_bounds(*canvas, QRect(40, 40, 250, 125));
  CHECK(bounds.has_value());
  CHECK(bounds->top() <= 52);
  CHECK(bounds->bottom() > 140);

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_imported_psd_box_text_preview_preserves_descender_bleed_after_edit() {
  skip_without_arial_for_psd_text_preview();
  patchy::Document document(320, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(180, 68, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 160, 56), QColor(24, 24, 24, 255));

  const std::string text = "play";
  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Imported Descender", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{40, 50, 180, 68});
  text_layer.metadata()[patchy::kLayerMetadataText] = text;
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] =
      "v1\n0\t" + std::to_string(text.size()) + "\t52\t1\t0\t#202020\tArial";
  text_layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] =
      "v1\n0\t" + std::to_string(text.size()) + "\tleft";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "box";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "52";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextBold] = "true";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "3";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "180";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "48";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 40 50";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoxBounds] = "0 0 180 48";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoundingBox] = "0 -2 160 48";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Descender Bounds"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(48, 58));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  // Raster-preview sessions render live from entry.
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());

  QTextCursor cursor(editor->document());
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  editor->insertPlainText(QStringLiteral("!"));
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  process_events_for(160);

  constexpr int kFrameBottom = 50 + 48;
  const auto descender_bounds = dark_document_bounds(*canvas, QRect(40, kFrameBottom, 180, 24));
  CHECK(descender_bounds.has_value());
  CHECK(descender_bounds->bottom() >= kFrameBottom + 4);

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_imported_psd_box_text_reedit_after_commit_preserves_descender_bleed() {
  skip_without_arial_for_psd_text_preview();
  patchy::Document document(340, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(340, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(190, 72, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 170, 58), QColor(24, 24, 24, 255));

  const std::string text = "play CD-i";
  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Imported Reedit Descender", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{40, 50, 190, 72});
  text_layer.metadata()[patchy::kLayerMetadataText] = text;
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] =
      "v1\n0\t" + std::to_string(text.size()) + "\t52\t1\t0\t#202020\tArial";
  text_layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] =
      "v1\n0\t" + std::to_string(text.size()) + "\tleft";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "box";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "52";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextBold] = "true";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "3";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "190";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "48";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 40 50";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoxBounds] = "0 0 190 48";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoundingBox] = "0 -2 170 48";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Reedit Descender Bounds"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(48, 58));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  const auto cd_i_index = editor->toPlainText().indexOf(QStringLiteral(" CD-i"));
  CHECK(cd_i_index >= 0);
  QTextCursor cursor(editor->document());
  cursor.setPosition(cd_i_index);
  cursor.setPosition(cd_i_index + 5, QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  send_key(*editor, Qt::Key_Backspace);
  CHECK(editor->toPlainText() == QStringLiteral("play"));
  process_events_for(160);
  CHECK(editor->property("patchy.previewPaintsText").toBool());

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  canvas->set_show_transform_controls(false);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

  constexpr int kFrameBottom = 50 + 48;
  save_widget_artifact("ui_imported_psd_reedit_descender_committed", *canvas);
  const auto first_committed_bounds = dark_document_bounds(*canvas, QRect(35, 35, 230, 100));
  CHECK(first_committed_bounds.has_value());
  const auto committed_descender_bounds = dark_document_bounds(*canvas, QRect(40, kFrameBottom, 190, 24));
  CHECK(committed_descender_bounds.has_value());
  CHECK(committed_descender_bounds->bottom() >= kFrameBottom);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->toPlainText() == QStringLiteral("play"));
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  CHECK(editor->property("patchy.textPreviewLayerId").isValid());
  process_events_for(160);
  // The re-edit right after the commit keeps its resize handles (issue 631).
  const auto* top_left_handle =
      canvas->findChild<QWidget*>(QStringLiteral("textBoxResizeHandleTopLeft"), Qt::FindDirectChildrenOnly);
  CHECK(top_left_handle != nullptr && top_left_handle->isVisible());
  const auto reedit_bounds = dark_text_bounds_without_box_handles(*canvas, QRect(35, 35, 230, 100));
  CHECK(reedit_bounds.has_value());
  CHECK(std::abs(reedit_bounds->top() - first_committed_bounds->top()) <= 1);
  CHECK(std::abs(reedit_bounds->bottom() - first_committed_bounds->bottom()) <= 1);

  const auto reedit_descender_bounds = dark_text_bounds_without_box_handles(*canvas, QRect(40, kFrameBottom, 190, 24));
  CHECK(reedit_descender_bounds.has_value());
  CHECK(reedit_descender_bounds->bottom() >= kFrameBottom);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  canvas->set_show_transform_controls(false);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  const auto second_committed_bounds = dark_document_bounds(*canvas, QRect(35, 35, 230, 100));
  CHECK(second_committed_bounds.has_value());
  CHECK(std::abs(second_committed_bounds->top() - first_committed_bounds->top()) <= 1);
  CHECK(std::abs(second_committed_bounds->bottom() - first_committed_bounds->bottom()) <= 1);
}

void ui_imported_psd_box_text_line_clip_renders_full_visible_line_after_edit() {
#ifndef Q_OS_WIN
  // Pins exact line y-positions of 32pt Arial as laid out by the Windows font stack; the
  // CoreText/fontconfig databases produce slightly different line metrics, shifting which
  // line straddles the box edge. The behavior under test is platform-independent; the
  // pinned numbers are not.
  patchy::test::skip("pins Windows Arial line metrics");
#else
  patchy::Document document(420, 220, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(420, 220, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(320, 112, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 250, 112), QColor(24, 24, 24, 255));

  // The 106 px frame holds the third line's baseline but not its descenders: the line keeps its
  // place and the live render draws it whole past the frame (a line whose baseline is past it
  // hides, issue 621).
  const std::string text = "Alpha line\nBeta line\nQuick state saves";
  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Imported Full Line Clip", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{50, 50, 320, 112});
  text_layer.metadata()[patchy::kLayerMetadataText] = text;
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] =
      "v1\n0\t" + std::to_string(text.size()) + "\t32\t1\t0\t#202020\tArial";
  text_layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] =
      "v1\n0\t" + std::to_string(text.size()) + "\tleft";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "box";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "32";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextBold] = "true";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "3";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "320";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "106";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 50 50";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoxBounds] = "0 0 320 106";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoundingBox] = "0 -2 250 112";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Full Line Clip"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(58, 58));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  // Raster-preview sessions render live from entry.
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());

  QTextCursor cursor(editor->document());
  cursor.setPosition(0);
  cursor.setPosition(1, QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  send_key(*editor, Qt::Key_Backspace);
  process_events_for(160);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());

  const auto quick_line = editor_document_line_rect_containing(*editor, QStringLiteral("Quick state saves"));
  CHECK(quick_line.has_value());
  CHECK(quick_line->top() < 50.0 + 106.0);
  CHECK(quick_line->bottom() > 50.0 + 106.0);
  const auto quick_lower_bounds = dark_bounds_in_editor_line_lower_half(*canvas, *quick_line);
  CHECK(quick_lower_bounds.has_value());
  CHECK(quick_lower_bounds->bottom() >= 50 + 106 + 2);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  canvas->set_show_transform_controls(false);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  const auto committed_bounds = dark_document_bounds(*canvas, QRect(40, 40, 340, 135));
  CHECK(committed_bounds.has_value());

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  process_events_for(160);
  const auto reedit_line = editor_document_line_rect_containing(*editor, QStringLiteral("Quick state saves"));
  CHECK(reedit_line.has_value());
  const auto reedit_lower_bounds = dark_bounds_in_editor_line_lower_half(*canvas, *reedit_line);
  CHECK(reedit_lower_bounds.has_value());
  const auto reedit_bounds = dark_text_bounds_without_box_handles(*canvas, QRect(40, 40, 340, 135));
  CHECK(reedit_bounds.has_value());
  CHECK(std::abs(reedit_bounds->top() - committed_bounds->top()) <= 1);
  // Both keep the third line. Known gap: the PSD-frame commit still crops that line's
  // descenders at the frame bottom (a few px) while the live preview draws them.
  const auto quick_middle = static_cast<int>(quick_line->center().y());
  CHECK(committed_bounds->bottom() > quick_middle);
  CHECK(reedit_bounds->bottom() > quick_middle);

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
#endif
}

void ui_imported_psd_box_text_line_clip_hides_overflow_after_edit() {
#ifndef Q_OS_WIN
  // Same Windows-Arial line-metric pinning as
  // ui_imported_psd_box_text_line_clip_renders_full_visible_line_after_edit above.
  patchy::test::skip("pins Windows Arial line metrics");
#else
  patchy::Document document(460, 250, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(460, 250, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(340, 74, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 260, 74), QColor(24, 24, 24, 255));

  const std::string text = "Alpha line\nBeta line\nQuick state saves\nHidden overflow text";
  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Imported Hidden Overflow", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{50, 50, 340, 74});
  text_layer.metadata()[patchy::kLayerMetadataText] = text;
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] =
      "v1\n0\t" + std::to_string(text.size()) + "\t32\t1\t0\t#202020\tArial";
  text_layer.metadata()[patchy::kLayerMetadataTextParagraphRuns] =
      "v1\n0\t" + std::to_string(text.size()) + "\tleft";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "box";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "32";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextBold] = "true";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "3";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "340";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "106";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 50 50";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoxBounds] = "0 0 340 106";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoundingBox] = "0 -2 260 74";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Hidden Overflow"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(58, 58));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  QTextCursor cursor(editor->document());
  cursor.setPosition(0);
  cursor.setPosition(1, QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  send_key(*editor, Qt::Key_Backspace);
  process_events_for(160);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());

  const auto quick_line = editor_document_line_rect_containing(*editor, QStringLiteral("Quick state saves"));
  CHECK(quick_line.has_value());
  const auto quick_lower_bounds = dark_bounds_in_editor_line_lower_half(*canvas, *quick_line);
  CHECK(quick_lower_bounds.has_value());

  const auto hidden_line = editor_document_line_rect_containing(*editor, QStringLiteral("Hidden overflow"));
  CHECK(hidden_line.has_value());
  CHECK(hidden_line->top() >= 50.0 + 106.0);
  const QRect hidden_sample(static_cast<int>(std::floor(hidden_line->left())) - 4,
                            static_cast<int>(std::floor(hidden_line->top())) + 4,
                            static_cast<int>(std::ceil(hidden_line->width())) + 8,
                            static_cast<int>(std::ceil(hidden_line->height())) + 4);
  CHECK(!dark_document_bounds(*canvas, hidden_sample).has_value());

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
#endif
}

// ag-psd's write/auto-lead/expected.psd (GitHub issue 272): a writer-made type layer with no
// raster at all. Photoshop 2026, after updating the layer, draws 12 pt (12 px at 72 PPI)
// "some text" with its first baseline on ty = 0: ink x 0..50, y -8..0, all above the canvas.
// Patchy drew its built-in placeholder (134 x 28, inside the canvas) instead. The open lays the
// text out at Photoshop's anchor, and a save writes those pixels under the file's own TySh.
void ui_raster_less_psd_type_layer_lays_out_at_the_photoshop_anchor_if_available() {
  const auto path = patchy::test::local_fixtures_root() / "ag-psd" / "auto-lead" / "expected.psd";
  patchy::test::skip_unless_exists(path);
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, patchy::ui::to_qstring(path));
  QApplication::processEvents();
  const auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.print_settings().vertical_ppi == 72.0);
  CHECK(document.layers().size() == 1U);
  if (document.layers().size() != 1U) {
    return;
  }
  const auto& layer = document.layers().front();
  CHECK(layer.metadata().at(patchy::kLayerMetadataTextRasterStatus) != "placeholder");
  const auto ink = patchy::visible_alpha_local_bounds(layer.pixels());
  CHECK(ink.has_value());
  if (!ink.has_value()) {
    return;
  }
  const auto ink_left = layer.bounds().x + ink->x;
  const auto ink_top = layer.bounds().y + ink->y;
  const auto ink_right = ink_left + ink->width;
  const auto ink_bottom = ink_top + ink->height;
  int canvas_row_alpha = 0;
  if (ink_bottom > 0) {
    for (std::int32_t x = 0; x < layer.pixels().width(); ++x) {
      canvas_row_alpha = std::max<int>(canvas_row_alpha, std::as_const(layer).pixels().pixel(x, -layer.bounds().y)[3]);
    }
  }
  std::printf("  laid out ink x %d..%d, y %d..%d, row 0 alpha up to %d (Photoshop: x 0..50, y -8..0); font %s\n",
              ink_left, ink_right, ink_top, ink_bottom, canvas_row_alpha,
              layer.metadata().at(patchy::kLayerMetadataTextFont).c_str());
  std::fflush(stdout);
  // "some text" has no descenders: its ink ends on the baseline, the canvas's top edge.
  CHECK(ink_bottom >= -1 && ink_bottom <= 1);
  // 12 px type: the 't' rises about 8 px. A substituted face may differ a little.
  CHECK(ink->height >= 6 && ink->height <= 12);
  CHECK(ink_left >= -1 && ink_left <= 3);
  CHECK(ink_right >= 35 && ink_right <= 70);
  // The text transform is still the file's (baseline anchored), not moved to a layout top.
  CHECK(layer.metadata().at(patchy::kLayerMetadataTextTransform) == "1 0 0 1 0 0");
  // Issue screenshot: the layer's transform box straddles the canvas top as in Photoshop.
  window.resize(1100, 720);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  auto* canvas = require_canvas(window);
  canvas->set_show_transform_controls(true);
  canvas->set_zoom(2.0);
  process_events_for(150);
  save_widget_artifact("issue272_auto_lead_window", window);

  // A save writes the laid-out pixels (above the canvas, a negative layer top, as Photoshop's
  // own save does) and the file's type block, which reopens on the same anchor.
  const auto saved = patchy::psd::DocumentIo::write_layered_rgb8(document);
  {
    // For the Photoshop open check (docs/photoshop-com.md).
    std::filesystem::create_directories("test-artifacts");
    std::ofstream out("test-artifacts/auto_lead_resaved.psd", std::ios::binary);
    out.write(reinterpret_cast<const char*>(saved.data()), static_cast<std::streamsize>(saved.size()));
  }
  const auto reread = patchy::psd::DocumentIo::read(saved);
  CHECK(reread.layers().size() == 1U);
  if (reread.layers().size() != 1U) {
    return;
  }
  const auto& reopened = reread.layers().front();
  CHECK(reopened.bounds().x == layer.bounds().x && reopened.bounds().y == layer.bounds().y);
  CHECK(reopened.bounds().width == layer.bounds().width && reopened.bounds().height == layer.bounds().height);
  CHECK(reopened.bounds().y < 0);
  CHECK(reopened.metadata().at(patchy::kLayerMetadataTextRasterStatus) == "psd_raster_preview");
  CHECK(reopened.metadata().at(patchy::kLayerMetadataTextTransform) == "1 0 0 1 0 0");
  CHECK(reread.print_settings().vertical_ppi == 72.0);
}

// The same pass without the fixture: a raster-less imported point layer ("HEH", Arial 32 px,
// no descenders) lays its first baseline on ty and its justification point on tx, left and
// centered; vertical type keeps the placeholder.
void ui_raster_less_imported_point_text_pins_baseline_and_justification() {
  skip_without_arial_for_psd_text_preview();
  const auto laid_out = [](const char* alignment, bool vertical) {
    patchy::Document document(240, 120, patchy::PixelFormat::rgba8());
    patchy::Layer text_layer(document.allocate_layer_id(), "Text: HEH",
                             solid_pixels(48, 28, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
    text_layer.set_bounds(patchy::Rect{0, 0, 48, 28});
    auto& metadata = text_layer.metadata();
    metadata[patchy::kLayerMetadataText] = "HEH";
    metadata[patchy::kLayerMetadataTextFont] = "Arial";
    metadata[patchy::kLayerMetadataTextSize] = "32";
    metadata[patchy::kLayerMetadataTextColor] = "#000000";
    metadata[patchy::kLayerMetadataTextFlow] = "point";
    metadata[patchy::kLayerMetadataTextParagraphRuns] = std::string("v1\n0\t3\t") + alignment;
    metadata[patchy::kLayerMetadataTextLayoutMode] = patchy::kTextLayoutModePhotoshop;
    metadata[patchy::kLayerMetadataTextSourceBlock] = "TySh";
    metadata[patchy::kLayerMetadataTextRasterStatus] = "placeholder";
    metadata[patchy::kLayerMetadataTextTransform] = "1 0 0 1 100 60";
    metadata[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 100 60";
    if (vertical) {
      metadata[patchy::kLayerMetadataTextOrientation] = patchy::kTextOrientationVertical;
    }
    document.add_layer(std::move(text_layer));
    patchy::ui::MainWindow window;
    patchy::ui::MainWindowTestAccess::lay_out_raster_less_imported_text(window, document);
    return document.layers().front();
  };

  const auto left = laid_out("left", false);
  CHECK(left.metadata().at(patchy::kLayerMetadataTextRasterStatus) == "psd_raster_preview");
  CHECK(left.metadata().at(patchy::kLayerMetadataTextTransform) == "1 0 0 1 100 60");
  const auto left_ink = patchy::visible_alpha_local_bounds(left.pixels());
  CHECK(left_ink.has_value());
  if (left_ink.has_value()) {
    const auto ink_left = left.bounds().x + left_ink->x;
    const auto ink_bottom = left.bounds().y + left_ink->y + left_ink->height;
    std::printf("  left: ink x %d..%d, bottom %d (tx 100, ty 60)\n", ink_left, ink_left + left_ink->width, ink_bottom);
    // Arial's H stands on the baseline and starts its side bearing (about 2.4 px) past the line start.
    CHECK(ink_bottom == 60);
    CHECK(ink_left >= 101 && ink_left <= 104);
    CHECK(left_ink->height >= 22 && left_ink->height <= 25);
  }

  const auto centered = laid_out("center", false);
  const auto centered_ink = patchy::visible_alpha_local_bounds(centered.pixels());
  CHECK(centered_ink.has_value());
  if (centered_ink.has_value() && left_ink.has_value()) {
    const auto ink_left = centered.bounds().x + centered_ink->x;
    const auto ink_middle = ink_left + centered_ink->width / 2.0;
    std::printf("  centered: ink x %d..%d (tx 100)\n", ink_left, ink_left + centered_ink->width);
    CHECK(centered.bounds().y + centered_ink->y + centered_ink->height == 60);
    CHECK(std::abs(ink_middle - 100.0) <= 2.0);
    // The same glyphs at another sub-pixel phase.
    CHECK(std::abs(centered_ink->width - left_ink->width) <= 1);
  }

  const auto vertical = laid_out("left", true);
  CHECK(vertical.metadata().at(patchy::kLayerMetadataTextRasterStatus) == "placeholder");
}

void ui_cdi_a4_title_text_import_edit_visual_bounds_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("CDi_A4.psd");
  patchy::test::skip_unless_exists(path);

  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("CDi A4 Text Import"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(0.25);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(230, 286));
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  // Raster-preview sessions render live from entry.
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.documentTextWidth").toInt() > 2000);
  CHECK(editor->property("patchy.documentTextHeight").toInt() > 290);

  const auto hyphen_index = editor->toPlainText().indexOf(QStringLiteral("CD-i"));
  CHECK(hyphen_index >= 0);
  QTextCursor cursor(editor->document());
  cursor.setPosition(hyphen_index);
  cursor.setPosition(hyphen_index + 4, QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  send_key(*editor, Qt::Key_Backspace);
  CHECK(!editor->toPlainText().contains(QStringLiteral("CD-i")));
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  process_events_for(500);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());

  const auto title_bounds = dark_document_bounds(*canvas, QRect(190, 245, 2050, 380));
  CHECK(title_bounds.has_value());
  CHECK(title_bounds->top() <= 270);
  CHECK(title_bounds->bottom() >= 570);
  save_widget_artifact("ui_cdi_a4_title_text_after_edit", *canvas);
  if (QFontDatabase::families().contains(QStringLiteral("BookmaniaW02"))) {
    const auto descender_bounds = dark_document_bounds(*canvas, QRect(1500, 560, 650, 36));
    CHECK(descender_bounds.has_value());
    CHECK(descender_bounds->bottom() >= 575);
  }

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  canvas->set_show_transform_controls(false);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(!editor->toPlainText().contains(QStringLiteral("CD-i")));
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  CHECK(editor->property("patchy.textPreviewLayerId").isValid());
  process_events_for(500);
  save_widget_artifact("ui_cdi_a4_title_text_reedit_after_commit", *canvas);

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_psd_point_text_edit_origin_survives_scale_transform_if_available() {
  // Regression (the reported repro): open ipad_main_v04.psd, scale/transform the "Continue" point
  // text layer, then re-edit it with the Type tool.  The editor origin must stay on the glyphs.
  // The bug parked it on the PSD baseline (~one ascent below the glyph top), so the text leapt down
  // ~40px on edit.  A scaled transform exercises the non-translation alignment path
  // (psd_point_text_local_bounds_transform_for_pixels), which used to bail once the user's transform
  // diverged from the PSD source.
  const auto path = patchy::test::local_psd_fixture_path("ipad_main_v04.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);
  std::function<const patchy::Layer*(const std::vector<patchy::Layer>&)> find_continue =
      [&](const std::vector<patchy::Layer>& layers) -> const patchy::Layer* {
    for (const auto& layer : layers) {
      const auto text_it = layer.metadata().find(patchy::kLayerMetadataText);
      const bool is_continue =
          text_it != layer.metadata().end() &&
          (QString::fromStdString(text_it->second).trimmed().compare(QStringLiteral("Continue"),
                                                                     Qt::CaseInsensitive) == 0 ||
           QString::fromStdString(layer.name()).contains(QStringLiteral("Continue"), Qt::CaseInsensitive));
      if (is_continue) {
        return &layer;
      }
      if (const auto* found = find_continue(layer.children()); found != nullptr) {
        return found;
      }
    }
    return nullptr;
  };
  const auto* continue_layer = find_continue(document.layers());
  if (continue_layer == nullptr || !continue_layer->metadata().contains(patchy::kLayerMetadataPsdTextTransform)) {
    return;  // fixture layout changed
  }
  const auto text_layer_id = continue_layer->id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("iPad Continue Scale Edit"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  // Opens the Type editor over the (current) glyph centre and returns its document-Y origin, then
  // dismisses the editor and returns to the Move tool.
  auto open_editor_y = [&]() -> int {
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    const auto* live = patchy::ui::MainWindowTestAccess::document(window).find_layer(text_layer_id);
    CHECK(live != nullptr);
    const auto b = live->bounds();
    const QPoint click_doc(b.x + b.width / 2, b.y + b.height / 2);
    const auto hit_point = canvas->widget_position_for_document_point(click_doc);
    accept_missing_psd_text_font_warning_if_present();
    send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    const int doc_y = editor->property("patchy.documentTextY").toInt();
    send_key(*editor, Qt::Key_Escape);
    QApplication::processEvents();
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    return doc_y;
  };

  const int pre_y = open_editor_y();

  // Scale the layer (non-translation transform) and commit through the free-transform text branch.
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(true);
  QApplication::processEvents();
  auto* scale_y_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleYSpin"));
  auto* apply = window.findChild<QPushButton*>(QStringLiteral("freeTransformApplyButton"));
  CHECK(scale_y_spin != nullptr);
  CHECK(apply != nullptr);
  scale_y_spin->setValue(120.0);
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  apply->click();
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  const auto* moved = patchy::ui::MainWindowTestAccess::document(window).find_layer(text_layer_id);
  CHECK(moved != nullptr);
  CHECK(moved->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
  // The composed transform translation Y is the (scaled) PSD baseline origin.
  const auto moved_xform =
      QString::fromStdString(moved->metadata().at(patchy::kLayerMetadataTextTransform)).split(QLatin1Char(' '));
  CHECK(moved_xform.size() == 6);
  const int baseline_y = static_cast<int>(std::lround(moved_xform.at(5).toDouble()));

  const int post_y = open_editor_y();

  // The editor must re-open on the glyphs, well above the baseline, and must not have leapt down by
  // roughly an ascent relative to where it opened before the transform.
  CHECK(baseline_y - post_y >= 30);
  CHECK(std::abs(post_y - pre_y) <= 30);
}

void ui_psd_point_text_installed_font_scales_and_edits_crisply() {
  // The user's real scenario (FZ SCRIPT 25 installed): a PSD point-text layer scales crisply, its
  // free-transform bounds hug the glyphs (not ~3x wider), and EDITING it stays crisp instead of
  // dropping to a blocky resample.  The test machine lacks that font, so retarget the "Continue" layer
  // to an installed font (Arial) to exercise the installed-font PSD path end to end.
  const auto path = patchy::test::local_psd_fixture_path("ipad_main_v04.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);
  std::function<const patchy::Layer*(const std::vector<patchy::Layer>&)> find_continue =
      [&](const std::vector<patchy::Layer>& layers) -> const patchy::Layer* {
    for (const auto& layer : layers) {
      const auto it = layer.metadata().find(patchy::kLayerMetadataText);
      if (it != layer.metadata().end() &&
          QString::fromStdString(it->second).trimmed().compare(QStringLiteral("Continue"), Qt::CaseInsensitive) ==
              0) {
        return &layer;
      }
      if (const auto* found = find_continue(layer.children()); found != nullptr) {
        return found;
      }
    }
    return nullptr;
  };
  const auto* continue_layer = find_continue(document.layers());
  if (continue_layer == nullptr || !continue_layer->metadata().contains(patchy::kLayerMetadataPsdTextTransform)) {
    return;
  }
  const auto id = continue_layer->id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("iPad Continue Installed Font"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  // Retarget the glyphs to an installed font so the crisp PSD path (font-gated) runs.
  if (auto* l = patchy::ui::MainWindowTestAccess::document(window).find_layer(id); l != nullptr) {
    l->metadata()[patchy::kLayerMetadataTextFont] = "Arial";
    l->metadata().erase(patchy::kLayerMetadataTextRuns);
    l->metadata().erase(patchy::kLayerMetadataTextHtml);
  }

  const auto sharpest_ramp = [](const QImage& img) {
    int sharpest = 9999;
    for (int y = 0; y < img.height(); ++y) {
      int x = 0;
      while (x < img.width()) {
        if (qAlpha(img.pixel(x, y)) <= 20) {
          ++x;
          continue;
        }
        int ramp = 0;
        while (x < img.width() && qAlpha(img.pixel(x, y)) > 20 && qAlpha(img.pixel(x, y)) < 235) {
          ++ramp;
          ++x;
        }
        if (x < img.width() && qAlpha(img.pixel(x, y)) >= 235 && ramp > 0) {
          sharpest = std::min(sharpest, ramp);
        }
        while (x < img.width() && qAlpha(img.pixel(x, y)) > 20) {
          ++x;
        }
      }
    }
    return sharpest;
  };
  const auto visible_width = [](const QImage& img) {
    int minx = img.width(), maxx = -1;
    for (int y = 0; y < img.height(); ++y) {
      for (int x = 0; x < img.width(); ++x) {
        if (qAlpha(img.pixel(x, y)) > 20) {
          minx = std::min(minx, x);
          maxx = std::max(maxx, x);
        }
      }
    }
    return maxx >= minx ? maxx - minx + 1 : 0;
  };

  // Make the layer active.
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  {
    const auto* live = patchy::ui::MainWindowTestAccess::document(window).find_layer(id);
    const auto b = live->bounds();
    const auto hit = canvas->widget_position_for_document_point(QPoint(b.x + b.width / 2, b.y + b.height / 2));
    accept_missing_psd_text_font_warning_if_present();
    send_mouse(*canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    if (auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); editor != nullptr) {
      send_key(*editor, Qt::Key_Escape);
      QApplication::processEvents();
    }
  }

  const auto scale = [&](double pct) {
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    canvas->set_show_transform_controls(true);
    QApplication::processEvents();
    require_action(window, "editFreeTransformAction")->trigger();
    QApplication::processEvents();
    CHECK(canvas->free_transform_active());
    window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleXSpin"))->setValue(pct);
    window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleYSpin"))->setValue(pct);
    QApplication::processEvents();
    send_key(*canvas, Qt::Key_Return);
    QApplication::processEvents();
    CHECK(!canvas->free_transform_active());
  };

  scale(250.0);
  const auto* scaled = patchy::ui::MainWindowTestAccess::document(window).find_layer(id);
  CHECK(scaled != nullptr);
  const auto scaled_img = image_from_pixels_for_visuals(scaled->pixels());
  ensure_artifact_dir();
  CHECK(flattened_on_white(scaled->pixels())
            .save(QStringLiteral("test-artifacts/ui_psd_continue_installed_font_scaled.png")));
  CHECK(scaled_img.height() > 40);
  // Crisp (sharp alpha edge somewhere) ...
  CHECK(sharpest_ramp(scaled_img) <= 3);
  // ... and the bounds hug the glyphs (no ~3x transparent margin): visible width ~ full image width.
  CHECK(scaled_img.width() - visible_width(scaled_img) <= 6);

  // Now EDIT it and commit: must stay crisp (the S3 fix), not drop to a blocky resample.
  const auto scaled_rect = canvas->active_layer_document_rect();
  CHECK(scaled_rect.has_value());
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  accept_missing_psd_text_font_warning_if_present();
  const auto edit_hit = canvas->widget_position_for_document_point(scaled_rect->center());
  send_mouse(*canvas, QEvent::MouseButtonPress, edit_hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, edit_hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();

  const auto* edited = patchy::ui::MainWindowTestAccess::document(window).find_layer(id);
  CHECK(edited != nullptr);
  const auto edited_img = image_from_pixels_for_visuals(edited->pixels());
  CHECK(flattened_on_white(edited->pixels())
            .save(QStringLiteral("test-artifacts/ui_psd_continue_installed_font_edited.png")));
  CHECK(sharpest_ramp(edited_img) <= 3);
}

// Opens the synthetic Photoshop Dynamic Text file (tests/psd_dynamic_text_fixture.hpp) with its text layer
// active.
patchy::LayerId open_dynamic_text_fixture(patchy::ui::MainWindow& window,
                                          const std::vector<patchy::psd::DynamicTextLine>& lines =
                                              patchy::test::dynamic_text_fixture_lines(),
                                          std::string_view shape = {}) {
  auto document = patchy::psd::DocumentIo::read(patchy::test::dynamic_text_fixture_psd(lines, 1.0, shape));
  const auto id = document.layers().back().id();
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Dynamic Text"));
  require_canvas(window)->set_zoom(1.0);
  QApplication::processEvents();
  return id;
}

// The font sizes of a text layer's runs, each once, in order.
std::vector<double> text_run_sizes(const patchy::Layer& layer) {
  std::vector<double> sizes;
  for (const auto& run : patchy::psd::text_style_runs_from_layer(layer)) {
    if (sizes.empty() || std::abs(sizes.back() - run.size) > 0.05) {
      sizes.push_back(run.size);
    }
  }
  return sizes;
}

void ui_psd_dynamic_text_edit_keeps_line_sizes_and_says_so() {
  patchy::ui::MainWindow window;
  const auto id = open_dynamic_text_fixture(window);
  auto* canvas = require_canvas(window);
  const auto warnings =
      patchy::ui::compatibility_warnings_for_document(patchy::ui::MainWindowTestAccess::document(window));
  CHECK(warnings.join(QLatin1Char('\n')).contains(QStringLiteral("Dynamic Text")));

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit = canvas->widget_position_for_document_point(QPoint(140, 110));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->toPlainText() == QStringLiteral("SUMMER\nbig sale\nthis week"));
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("Every line keeps its size")));
  save_widget_artifact("ui_psd_dynamic_text_edit_notice", window);

  QTextCursor cursor(editor->document());
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  editor->insertPlainText(QStringLiteral("!"));
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

  const auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* edited = document.find_layer(id);
  CHECK(edited != nullptr);
  CHECK(edited->metadata().at(patchy::kLayerMetadataText) == "SUMMER\nbig sale\nthis week!");
  CHECK(!patchy::layer_is_photoshop_dynamic_text(*edited));
  const auto sizes = text_run_sizes(*edited);
  CHECK(sizes.size() == 3U);
  CHECK(std::abs(sizes[0] - 100.0) < 0.6 && std::abs(sizes[1] - 120.0) < 0.6 && std::abs(sizes[2] - 80.0) < 0.6);
  // Three lines of about 100, 120 and 80 px with their baselines 217 px apart; one size of 40 px filled
  // about a third of that.
  CHECK(edited->bounds().height > 250);
  CHECK(edited->bounds().width > 380);

  const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  CHECK(!patchy::layer_is_photoshop_dynamic_text(reread.layers().back()));
  CHECK(text_run_sizes(reread.layers().back()).size() == 3U);
}

void ui_psd_dynamic_text_stays_dynamic_through_a_transform() {
  patchy::ui::MainWindow window;
  const auto id = open_dynamic_text_fixture(window);
  auto* canvas = require_canvas(window);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(true);
  QApplication::processEvents();
  auto* scale_x_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleXSpin"));
  auto* scale_y_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleYSpin"));
  auto* apply = window.findChild<QPushButton*>(QStringLiteral("freeTransformApplyButton"));
  CHECK(scale_x_spin != nullptr && scale_y_spin != nullptr && apply != nullptr);
  scale_x_spin->setValue(50.0);
  scale_y_spin->setValue(50.0);
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  apply->click();
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  const auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* scaled = document.find_layer(id);
  CHECK(scaled != nullptr);
  CHECK(patchy::layer_is_photoshop_dynamic_text(*scaled));
  // Half of three big lines, drawn again from the line sizes rather than from the 40 px the file names.
  CHECK(scaled->bounds().height > 120 && scaled->bounds().height < 170);
  const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  CHECK(patchy::layer_is_photoshop_dynamic_text(reread.layers().back()));
  const auto transform =
      patchy::parse_layer_affine_transform(reread.layers().back().metadata().at(patchy::kLayerMetadataPsdTextTransform));
  CHECK(transform.has_value() && std::abs((*transform)[0] - 0.5) < 0.01 && std::abs((*transform)[3] - 0.5) < 0.01);
}

// Ordinary text that names the shape "none", as Photoshop 2025 writes it: no Dynamic Text report or note, and a
// transform draws it from its letters.
void ui_psd_dynamic_text_no_shape_mark_is_ordinary_text() {
  patchy::ui::MainWindow window;
  const auto id = open_dynamic_text_fixture(window, {}, "TxNM");
  auto* canvas = require_canvas(window);
  const auto warnings =
      patchy::ui::compatibility_warnings_for_document(patchy::ui::MainWindowTestAccess::document(window));
  CHECK(!warnings.join(QLatin1Char('\n')).contains(QStringLiteral("Dynamic Text")));

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(true);
  QApplication::processEvents();
  auto* scale_x_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleXSpin"));
  auto* scale_y_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleYSpin"));
  auto* apply = window.findChild<QPushButton*>(QStringLiteral("freeTransformApplyButton"));
  CHECK(scale_x_spin != nullptr && scale_y_spin != nullptr && apply != nullptr);
  scale_x_spin->setValue(50.0);
  scale_y_spin->setValue(50.0);
  QApplication::processEvents();
  apply->click();
  QApplication::processEvents();
  const auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* scaled = document.find_layer(id);
  CHECK(scaled != nullptr);
  // The file's picture is a block of 500 by 300 px. Two lines of 40 px text at half size are far lower.
  CHECK(scaled->bounds().height > 20 && scaled->bounds().height < 80);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto bounds = scaled->bounds();
  const auto hit = canvas->widget_position_for_document_point(QPoint(bounds.x + 20, bounds.y + 8));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(!window.statusBar()->currentMessage().contains(QStringLiteral("Every line keeps its size")));
  editor->moveCursor(QTextCursor::End);
  editor->insertPlainText(QStringLiteral("!"));
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document));
  const auto& saved = reread.layers().back();
  CHECK(!patchy::layer_is_photoshop_dynamic_text(saved));
  CHECK(saved.metadata().at(patchy::kLayerMetadataText) == "SUMMER\nbig sale this week!");
}

void ui_psd_point_text_transform_scales_crisply() {
  // PSD-imported type with an INSTALLED font is re-rasterized crisply through the glyph-top-aligned
  // transform; with a MISSING font it keeps the resampled bitmap so the decorative glyph shapes are
  // preserved rather than swapped for a substitute face.  ipad_main_v04.psd uses a game font that is
  // not installed in the test environment, so this exercises the missing-font path: the scaled layer
  // must NOT become a crisp substitute render.  Before/after artifacts are saved for inspection.
  const auto path = patchy::test::local_psd_fixture_path("ipad_main_v04.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);
  std::function<const patchy::Layer*(const std::vector<patchy::Layer>&)> find_continue =
      [&](const std::vector<patchy::Layer>& layers) -> const patchy::Layer* {
    for (const auto& layer : layers) {
      const auto text_it = layer.metadata().find(patchy::kLayerMetadataText);
      if (text_it != layer.metadata().end() &&
          QString::fromStdString(text_it->second).trimmed().compare(QStringLiteral("Continue"),
                                                                    Qt::CaseInsensitive) == 0) {
        return &layer;
      }
      if (const auto* found = find_continue(layer.children()); found != nullptr) {
        return found;
      }
    }
    return nullptr;
  };
  const auto* continue_layer = find_continue(document.layers());
  if (continue_layer == nullptr || !continue_layer->metadata().contains(patchy::kLayerMetadataPsdTextTransform)) {
    return;
  }
  const auto text_layer_id = continue_layer->id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("iPad Continue Crisp Scale"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  ensure_artifact_dir();
  {
    const auto* before = patchy::ui::MainWindowTestAccess::document(window).find_layer(text_layer_id);
    CHECK(before != nullptr);
    CHECK(flattened_on_white(before->pixels())
              .save(QStringLiteral("test-artifacts/ui_psd_continue_before_scale.png")));
  }

  // Make the layer active by briefly opening its editor, then scale it through the free-transform
  // text branch.
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  {
    const auto* live = patchy::ui::MainWindowTestAccess::document(window).find_layer(text_layer_id);
    const auto b = live->bounds();
    const auto hit = canvas->widget_position_for_document_point(QPoint(b.x + b.width / 2, b.y + b.height / 2));
    accept_missing_psd_text_font_warning_if_present();
    send_mouse(*canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    if (auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); editor != nullptr) {
      send_key(*editor, Qt::Key_Escape);
      QApplication::processEvents();
    }
  }
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_show_transform_controls(true);
  QApplication::processEvents();
  auto* scale_x_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleXSpin"));
  auto* scale_y_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleYSpin"));
  auto* apply = window.findChild<QPushButton*>(QStringLiteral("freeTransformApplyButton"));
  CHECK(scale_x_spin != nullptr);
  CHECK(scale_y_spin != nullptr);
  CHECK(apply != nullptr);
  scale_x_spin->setValue(250.0);
  scale_y_spin->setValue(250.0);
  QApplication::processEvents();
  CHECK(canvas->free_transform_active());
  apply->click();
  QApplication::processEvents();
  CHECK(!canvas->free_transform_active());

  const auto* scaled = patchy::ui::MainWindowTestAccess::document(window).find_layer(text_layer_id);
  CHECK(scaled != nullptr);
  const auto image = image_from_pixels_for_visuals(scaled->pixels());
  CHECK(flattened_on_white(scaled->pixels())
            .save(QStringLiteral("test-artifacts/ui_psd_continue_after_scale.png")));
  // The layer scaled up (~2.5x taller than the imported ~36px glyphs).
  CHECK(image.height() > 70);
  CHECK(image.width() > 70);

  // Missing-font safeguard: the result must NOT be a crisp substitute render.  A 2.5x bitmap upscale
  // leaves soft, multi-pixel anti-aliased edges everywhere; a crisp vector render would leave many
  // hard 1px edges.  Count rows whose sharpest alpha transition is a single pixel -- there should be
  // very few if the imported bitmap was preserved.
  int hard_edge_rows = 0;
  for (int y = 0; y < image.height(); ++y) {
    int x = 0;
    int row_sharpest = 9999;
    while (x < image.width()) {
      if (qAlpha(image.pixel(x, y)) <= 20) {
        ++x;
        continue;
      }
      int ramp = 0;
      while (x < image.width() && qAlpha(image.pixel(x, y)) > 20 && qAlpha(image.pixel(x, y)) < 235) {
        ++ramp;
        ++x;
      }
      if (x < image.width() && qAlpha(image.pixel(x, y)) >= 235 && ramp > 0) {
        row_sharpest = std::min(row_sharpest, ramp);
      }
      while (x < image.width() && qAlpha(image.pixel(x, y)) > 20) {
        ++x;
      }
    }
    if (row_sharpest <= 1) {
      ++hard_edge_rows;
    }
  }
  CHECK(hard_edge_rows < image.height() / 4);
}

void ui_imported_psd_box_text_follows_markers_after_edit_if_available() {
  // Regression: editing an imported PSD box text layer and then dragging its bounding-box markers
  // must move the rendered glyphs together with the caret/markers. The bug pinned the glyphs at
  // their original import position because the marker-drag handler dropped the editor's transform
  // override, so the preview fell back to the layer's original Photoshop transform.
  const auto path = patchy::test::local_psd_fixture_path("ipad_main_v04.psd");
  patchy::test::skip_unless_exists(path);
  auto document = patchy::psd::DocumentIo::read_file(path);

  // Locate the "Continue" text layer (the reported repro) anywhere in the layer/group tree.
  std::function<const patchy::Layer*(const std::vector<patchy::Layer>&)> find_continue =
      [&](const std::vector<patchy::Layer>& layers) -> const patchy::Layer* {
    for (const auto& layer : layers) {
      const auto text_it = layer.metadata().find(patchy::kLayerMetadataText);
      const bool is_continue =
          (text_it != layer.metadata().end() &&
           QString::fromStdString(text_it->second).contains(QStringLiteral("Continue"), Qt::CaseInsensitive)) ||
          QString::fromStdString(layer.name()).contains(QStringLiteral("Continue"), Qt::CaseInsensitive);
      if (text_it != layer.metadata().end() && is_continue) {
        return &layer;
      }
      if (const auto* found = find_continue(layer.children()); found != nullptr) {
        return found;
      }
    }
    return nullptr;
  };
  const auto* continue_layer = find_continue(document.layers());
  if (continue_layer == nullptr) {
    return;  // fixture layout changed; nothing to assert against
  }
  const auto layer_bounds = continue_layer->bounds();
  if (layer_bounds.width <= 0 || layer_bounds.height <= 0) {
    return;
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("iPad Continue Marker Move"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint click_doc(layer_bounds.x + layer_bounds.width / 2, layer_bounds.y + layer_bounds.height / 2);
  const auto hit_point = canvas->widget_position_for_document_point(click_doc);
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  constexpr int kDragUp = 60;  // canvas px == document px at zoom 1.0

  auto drag_top_marker_up = [&]() {
    auto* handle = canvas->findChild<QWidget*>(QStringLiteral("textBoxResizeHandleTopLeft"));
    CHECK(handle != nullptr);
    const auto handle_center = handle->geometry().center();
    drag(*canvas, handle_center, handle_center + QPoint(0, -kDragUp));
    process_events_for(200);
  };

  // First drag converts the point text to a moved/resized box and builds the live glyph preview.
  drag_top_marker_up();
  auto* preview1 = preview_layer_for_editor(live_document, *editor);
  CHECK(preview1 != nullptr);
  const auto preview_y1 = preview1->bounds().y;
  const auto doc_y1 = editor->property("patchy.documentTextY").toInt();

  // Second identical drag moves the box origin up by another kDragUp.
  drag_top_marker_up();
  auto* preview2 = preview_layer_for_editor(live_document, *editor);
  CHECK(preview2 != nullptr);
  const auto preview_y2 = preview2->bounds().y;
  const auto doc_y2 = editor->property("patchy.documentTextY").toInt();
  save_widget_artifact("ui_ipad_continue_after_marker_move", *canvas);

  // The markers/caret followed the second drag (box origin moved up). This always holds; the
  // regression is specifically that the rendered glyphs did NOT follow.
  const auto origin_delta = doc_y1 - doc_y2;
  CHECK(origin_delta >= kDragUp / 2);

  // The rendered glyph layer must move up with the box. Before the fix the marker-drag handler
  // dropped the text transform override, so the preview fell back to the layer's original import
  // transform and stayed pinned (preview_delta ~ 0 while origin_delta ~ kDragUp).
  const auto preview_delta = preview_y1 - preview_y2;
  CHECK(std::abs(preview_delta - origin_delta) <= 12);

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_box_text_metric_scale_narrows_the_drawn_glyphs() {
  // The session's advance calibration (patchy.textMetricScale) narrows every font so imported
  // box text wraps like Photoshop's raster. The width residual that makes up for whole-percent
  // font stretch used to read that narrowing as lost stretch and widen the glyphs back through
  // the matrix: the text wrapped narrow, drew at full width past its frame (tips.psd: 716 px of
  // ink in a 574 px box), and every re-edit grew the render rect by the same factor again. One
  // unwrapped word measures it without depending on any face: its ink follows the scale.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto path = patchy::test::committed_psd_fixture_path("photoshop-text-box-auto-leading.psd");
  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::LayerId layer_id = 0;
  patchy::Rect layer_bounds{};
  for (const auto& layer : document.layers()) {
    if (patchy::layer_is_text(layer) && layer.metadata().contains(patchy::kLayerMetadataPsdTextBoxBounds)) {
      layer_id = layer.id();
      layer_bounds = layer.bounds();
    }
  }
  CHECK(layer_id != 0);
  if (layer_id == 0) {
    return;
  }

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Box Text Metric Scale"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();
  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  live_document.set_active_layer(layer_id);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(
      QPoint(layer_bounds.x + layer_bounds.width / 2, layer_bounds.y + 12));
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->property("patchy.usesPsdTextFrame").toBool());

  const auto preview_ink = [&]() -> QRect {
    process_events_for(300);
    if (auto* preview = preview_layer_for_editor(live_document, *editor); preview != nullptr) {
      if (const auto alpha = alpha_pixel_bounds_in_rows(preview->pixels(), 0, preview->pixels().height());
          alpha.has_value()) {
        return alpha->translated(preview->bounds().x, preview->bounds().y);
      }
    }
    return QRect();
  };
  editor->setPlainText(QStringLiteral("HHHHHHHH"));
  const auto natural_ink = preview_ink();
  CHECK(natural_ink.width() > 40);

  constexpr double kScale = 0.75;
  editor->setProperty("patchy.textMetricScale", kScale);
  editor->setPlainText(QStringLiteral("HHHHHHHH"));
  const auto scaled_ink = preview_ink();
  CHECK(!scaled_ink.isEmpty());
  // Whole-pixel glyph origins and the stem widths leave a few pixels of slack either way; the
  // regression drew the scaled text at the natural width.
  CHECK(std::abs(scaled_ink.width() - natural_ink.width() * kScale) <= 4.0);
  CHECK(scaled_ink.height() == natural_ink.height());

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  const auto* committed = std::as_const(live_document).find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return;
  }
  const auto committed_ink =
      alpha_pixel_bounds_in_rows(committed->pixels(), 0, committed->pixels().height());
  CHECK(committed_ink.has_value());
  CHECK(committed_ink.has_value() && committed_ink->width() == scaled_ink.width());
}

void ui_text_line_bands_keep_connected_punctuation_at_all_depths() {
  patchy::PixelBuffer source(1080, 32, patchy::PixelFormat::rgba8());
  // At this width, six samples at alpha 12/255 qualify a row. Five samples can
  // connect two qualifying sections of a glyph, but cannot start or extend a line.
  const QColor ink(0, 0, 0, 12);
  fill_pixel_rect(source, QRect(400, 0, 5, 15), ink);
  fill_pixel_rect(source, QRect(400, 3, 6, 3), ink);
  fill_pixel_rect(source, QRect(400, 10, 6, 3), ink);
  fill_pixel_rect(source, QRect(400, 15, 6, 3), QColor(0, 0, 0, 11));
  fill_pixel_rect(source, QRect(400, 18, 6, 3), ink);
  fill_pixel_rect(source, QRect(400, 21, 5, 3), ink);
  fill_pixel_rect(source, QRect(400, 27, 5, 4), ink);

  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16, patchy::BitDepth::Float32}) {
    const auto pixels = patchy::convert_pixel_buffer_depth(source, depth, patchy::SampleKind::Color);
    const auto bands = alpha_row_bands(pixels);
    CHECK(bands.size() == 2U);
    CHECK(bands[0].top == 3 && bands[0].bottom == 13);
    CHECK(bands[1].top == 18 && bands[1].bottom == 21);
  }
}

void ui_arduboy_psd_text_update_preserves_line_breaks_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("Arduboy.psd");
  patchy::test::skip_unless_exists(path);
  skip_without_arial_for_psd_text_preview();
  const auto source = patchy::psd::DocumentIo::read_file(path);
  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(source, QStringLiteral("Arduboy"));
  require_action(window, "typeUpdateAllTextLayersAction")->trigger();

  const auto& updated = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  int text_layers = 0;
  for (const auto& saved : source.layers()) {
    if (!saved.metadata().contains(patchy::kLayerMetadataText)) {
      continue;
    }
    ++text_layers;
    const auto* rendered = updated.find_layer(saved.id());
    CHECK(rendered != nullptr);
    CHECK(rendered->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");

    // Both Arial boxes have a 100 px baseline pitch. Measure each line in its own
    // document rows, including the blank lines and the semicolon's thin tail.
    // The third paragraph in the taller frame ends with "one." on a line of its own.
    constexpr int pitch = 100;
    const auto line_ink = [](const patchy::Layer& layer, int top) -> std::optional<QRect> {
      const auto local_top = top - layer.bounds().y;
      if (const auto ink = alpha_pixel_bounds_in_rows(layer.pixels(), local_top, local_top + pitch)) {
        return ink->translated(layer.bounds().x, layer.bounds().y);
      }
      return std::nullopt;
    };
    int visible_lines = 0;
    for (int top = saved.bounds().y - 8; top < saved.bounds().y + saved.bounds().height; top += pitch) {
      const auto expected = line_ink(saved, top);
      const auto actual = line_ink(*rendered, top);
      CHECK(actual.has_value() == expected.has_value());
      if (expected) {
        ++visible_lines;
        CHECK(std::abs(actual->left() - expected->left()) <= 4);
        CHECK(std::abs(actual->right() - expected->right()) <= 8);
        CHECK(std::abs(actual->top() - expected->top()) <= 4);
        CHECK(std::abs(actual->bottom() - expected->bottom()) <= 4);
      }
    }
    CHECK(visible_lines == (saved.bounds().height > 1000 ? 15 : 4));
  }
  CHECK(text_layers == 2);
}

void ui_tips_psd_speed_mode_line_clip_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("tips.psd");
  patchy::test::skip_unless_exists(path);

  auto document = patchy::psd::DocumentIo::read_file(path);
  std::vector<AlphaRowBand> source_bands;
  std::function<bool(const std::vector<patchy::Layer>&)> find_source_bands =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (const auto found = layer.metadata().find(patchy::kLayerMetadataText);
              found != layer.metadata().end() && found->second.find("Hold down TAB") != std::string::npos) {
            source_bands = alpha_row_bands(layer.pixels());
            return true;
          }
          if (find_source_bands(layer.children())) {
            return true;
          }
        }
        return false;
      };
  CHECK(find_source_bands(document.layers()));
  CHECK(source_bands.size() >= 5U);
  const auto source_span = alpha_row_band_span(source_bands);
  CHECK(source_span > 100);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Tips PSD Text Import"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  QListWidgetItem* speed_item = nullptr;
  for (int row = 0; row < layer_list->count(); ++row) {
    if (layer_list->item(row)->text().contains(QStringLiteral("Hold down TAB"), Qt::CaseInsensitive)) {
      speed_item = layer_list->item(row);
      break;
    }
  }
  CHECK(speed_item != nullptr);
  layer_list->clearSelection();
  layer_list->setCurrentItem(speed_item);
  speed_item->setSelected(true);
  QApplication::processEvents();
  const auto edited_layer_id =
      static_cast<patchy::LayerId>(speed_item->data(patchy::ui::kLayerIdRole).toULongLong());

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(116, 166));
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->toPlainText().contains(QStringLiteral("Speed Mode")));
  CHECK(editor->toPlainText().contains(QStringLiteral("Hold down TAB")));
  CHECK(editor->toPlainText().contains(QStringLiteral("Quick state saves")));
  CHECK(editor->property("patchy.textMetricScale").isValid());
  CHECK(editor->property("patchy.textMetricScale").toDouble() < 0.98);

  const auto mode_index = editor->toPlainText().indexOf(QStringLiteral("Speed Mode"));
  CHECK(mode_index >= 0);
  QTextCursor cursor(editor->document());
  cursor.setPosition(mode_index + QStringLiteral("Speed Mode").size() - 1);
  cursor.setPosition(mode_index + QStringLiteral("Speed Mode").size(), QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  send_key(*editor, Qt::Key_Backspace);
  process_events_for(500);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  auto* preview_layer =
      preview_layer_for_editor(patchy::ui::MainWindowTestAccess::document(window), *editor);
  CHECK(preview_layer != nullptr);
  const auto preview_bands = alpha_row_bands(preview_layer->pixels());
  CHECK(preview_bands.size() == source_bands.size());
  CHECK(std::abs(alpha_row_band_span(preview_bands) - source_span) <= 24);
  CHECK(preview_bands.back().bottom - preview_bands.back().top >=
        source_bands.back().bottom - source_bands.back().top - 4);
  // The calibrated advances wrap the text inside the frame, and the glyphs are drawn at those
  // advances: the ink stays in the frame instead of running 1 / scale past its right edge.
  const auto frame_right =
      editor->property("patchy.documentTextX").toInt() + editor->property("patchy.documentTextWidth").toInt();
  const auto preview_ink =
      alpha_pixel_bounds_in_rows(preview_layer->pixels(), 0, preview_layer->pixels().height());
  CHECK(preview_ink.has_value());
  CHECK(preview_ink.has_value() && preview_layer->bounds().x + preview_ink->right() <= frame_right + 4);
  save_widget_artifact("ui_tips_psd_speed_mode_after_edit", *canvas);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  canvas->set_show_transform_controls(false);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  auto* committed_layer = patchy::ui::MainWindowTestAccess::document(window).find_layer(edited_layer_id);
  CHECK(committed_layer != nullptr);
  const auto committed_bands = alpha_row_bands(committed_layer->pixels());
  CHECK(committed_bands.size() == source_bands.size());
  CHECK(std::abs(alpha_row_band_span(committed_bands) - source_span) <= 24);
  const auto committed_width = committed_layer->pixels().width();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->toPlainText().contains(QStringLiteral("Speed Mod")));
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  process_events_for(500);
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  CHECK(editor->property("patchy.textMetricScale").isValid());
  CHECK(editor->property("patchy.textMetricScale").toDouble() < 0.98);
  preview_layer = preview_layer_for_editor(patchy::ui::MainWindowTestAccess::document(window), *editor);
  CHECK(preview_layer != nullptr);
  const auto reedit_bands = alpha_row_bands(preview_layer->pixels());
  for (std::size_t i = 0; i < reedit_bands.size() && i < committed_bands.size() && i < preview_bands.size(); ++i) {
    std::fprintf(stderr, "band %d: source %d-%d preview %d-%d committed %d-%d reedit %d-%d\n", static_cast<int>(i),
                 source_bands[i].top, source_bands[i].bottom, preview_bands[i].top, preview_bands[i].bottom,
                 committed_bands[i].top, committed_bands[i].bottom, reedit_bands[i].top, reedit_bands[i].bottom);
  }
  CHECK(reedit_bands.size() == committed_bands.size());
  CHECK(std::abs(alpha_row_band_span(reedit_bands) - alpha_row_band_span(committed_bands)) <= 4);
  // Re-entering renders the same lines into the same rect: the buffer must not grow (it used
  // to widen by 1 / scale per session), and every line keeps its rows.
  CHECK(std::abs(preview_layer->pixels().width() - committed_width) <= 4);
  for (std::size_t i = 0; i < reedit_bands.size() && i < committed_bands.size(); ++i) {
    CHECK(reedit_bands[i].top == committed_bands[i].top);
    CHECK(reedit_bands[i].bottom == committed_bands[i].bottom);
  }
  save_widget_artifact("ui_tips_psd_speed_mode_reedit", *canvas);

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_horror_virtualboy_caret_tracks_zoom_if_available() {
  const auto path = patchy::test::local_psd_fixture_path("Horror VirtualBoy.psd");
  patchy::test::skip_unless_exists(path);

  auto document = patchy::psd::DocumentIo::read_file(path);
  patchy::Rect text_bounds{};
  std::string body_text;
  std::function<bool(const std::vector<patchy::Layer>&)> find_body =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (const auto found = layer.metadata().find(patchy::kLayerMetadataText);
              found != layer.metadata().end() && found->second.find("Necronomicon") != std::string::npos) {
            text_bounds = layer.bounds();
            body_text = found->second;
            return true;
          }
          if (find_body(layer.children())) {
            return true;
          }
        }
        return false;
      };
  CHECK(find_body(document.layers()));
  CHECK(text_bounds.width > 0 && text_bounds.height > 0);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Horror VirtualBoy Caret"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(0.3);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint document_click(text_bounds.x + text_bounds.width / 2, text_bounds.y + 12);
  const auto hit_point = canvas->widget_position_for_document_point(document_click);
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->property("patchy.previewPaintsText").toBool());

  const auto caret_document_position = [&](double zoom) -> QPointF {
    canvas->set_zoom(zoom);
    QApplication::processEvents();
    QTextCursor cursor(editor->document());
    cursor.movePosition(QTextCursor::End);
    editor->setTextCursor(cursor);
    QApplication::processEvents();
    auto caret = editor->property("patchy.previewCaretRect").toRect();
    if (caret.isEmpty()) {
      caret = editor->cursorRect();
    }
    const double doc_x = editor->property("patchy.documentTextX").toInt() + caret.center().x() / zoom;
    const double doc_y = editor->property("patchy.documentTextY").toInt() + caret.center().y() / zoom;
    return QPointF(doc_x, doc_y);
  };

  const auto caret_full = caret_document_position(1.0);
  const auto caret_zoomed = caret_document_position(0.3);
  // The caret marks the same character in document space regardless of zoom, so its
  // document-space position must stay stable across zoom levels.
  CHECK(std::abs(caret_full.x() - caret_zoomed.x()) <= 3.0);
  CHECK(std::abs(caret_full.y() - caret_zoomed.y()) <= 3.0);

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_imported_psd_raster_point_text_renders_live_when_font_available_if_available() {
  // Regression (reported repro): open a PSD whose imported point-text layer is a "psd_raster_preview"
  // (no regeneratable outer effect) and edit it with the Type tool.  The layer kept Photoshop's baked
  // glyphs on screen while the caret/selection were derived from Patchy's own Qt layout of the same
  // installed font; Photoshop and Qt advance the glyphs slightly differently, so the caret/selection
  // drifted against the visible text until the first edit swapped the display to Patchy's live render.
  // When the font is available, render live from the start so the caret lands on the glyphs -- but
  // still restore Photoshop's original pixels if the session ends without a real edit.
  const auto path = patchy::test::local_psd_fixture_path("Horror VirtualBoy.psd");
  patchy::test::skip_unless_exists(path);
  // The reported machine has Verdana installed (it ships with Windows).  The offscreen Qt platform
  // does not auto-enumerate system fonts, so register Verdana before import to take the live path.
  // (Leaving it registered is harmless: the only test that relies on Verdana being absent --
  // ui_horror_virtualboy_caret_tracks_zoom -- runs earlier, and QFontDatabase::removeApplicationFont
  // can crash when invalidating an in-use font cache.)
  register_test_fonts(TestFontRole::Verdana);
  if (!QFontDatabase::families().contains(QStringLiteral("Verdana"))) {
    patchy::test::skip("Verdana is unavailable, so the live path cannot be exercised");
  }
  auto document = patchy::psd::DocumentIo::read_file(path);

  patchy::Rect text_bounds{};
  patchy::LayerId body_id = 0;
  bool found = false;
  std::function<void(const std::vector<patchy::Layer>&)> find_body =
      [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& layer : layers) {
          if (!found) {
            const auto flow = layer.metadata().count(patchy::kLayerMetadataTextFlow) != 0
                                  ? layer.metadata().at(patchy::kLayerMetadataTextFlow)
                                  : std::string("point");
            if (const auto it = layer.metadata().find(patchy::kLayerMetadataText);
                it != layer.metadata().end() && it->second.find("Did you know") != std::string::npos &&
                layer.metadata().count(patchy::kLayerMetadataTextRasterStatus) != 0 &&
                layer.metadata().at(patchy::kLayerMetadataTextRasterStatus) == "psd_raster_preview" &&
                flow != "box") {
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
  CHECK(text_bounds.width > 0 && text_bounds.height > 0);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Horror Did You Know Live Edit"));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* body_before = live_document.find_layer(body_id);
  CHECK(body_before != nullptr);
  const bool body_was_visible = body_before->visible();
  // Deep-copy the imported (Photoshop-rendered) pixels so we can prove a no-edit session preserves them.
  const std::vector<std::uint8_t> original_bytes(body_before->pixels().data().begin(),
                                                 body_before->pixels().data().end());
  const auto original_w = body_before->pixels().width();
  const auto original_h = body_before->pixels().height();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const QPoint click_doc(text_bounds.x + text_bounds.width / 2, text_bounds.y + 12);
  const auto hit_point = canvas->widget_position_for_document_point(click_doc);
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(200);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(QString::fromStdString(editor->toPlainText().toStdString()).contains(QStringLiteral("Did you know")));
  process_events_for(300);  // let the live baked preview render

  // The fix: with the font available, the edit is driven through the live baked-preview path (the same
  // render_text_pixels rasterizer the committed layer uses), so the caret/selection track the glyphs AND
  // the text does not shift or change antialiasing on entering/leaving edit.
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.forceBakedPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  auto* preview = preview_layer_for_editor(live_document, *editor);
  CHECK(preview != nullptr);
  // The live preview must land on the original glyphs, not jump: its top-left stays near the imported
  // layer's, so entering edit doesn't visibly move the text.
  CHECK(std::abs(preview->bounds().x - text_bounds.x) <= 24);
  CHECK(std::abs(preview->bounds().y - text_bounds.y) <= 24);
  // The original Photoshop layer is hidden while the live baked preview is shown in its place.
  auto* body_during = live_document.find_layer(body_id);
  CHECK(body_during != nullptr);
  CHECK(!body_during->visible());
  save_widget_artifact("ui_horror_did_you_know_live_edit", *canvas);

  // Escape the session: Photoshop's original pixels must come back byte-for-byte -- Escape is the
  // way to leave the imported render untouched.
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
  process_events_for(100);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  auto* body_after = live_document.find_layer(body_id);
  CHECK(body_after != nullptr);
  CHECK(body_after->visible() == body_was_visible);
  CHECK(body_after->pixels().width() == original_w);
  CHECK(body_after->pixels().height() == original_h);
  const std::vector<std::uint8_t> after_bytes(body_after->pixels().data().begin(),
                                              body_after->pixels().data().end());
  CHECK(after_bytes == original_bytes);

  // Re-enter and APPLY without a real edit (switching tools applies).  Applying keeps the live
  // render the session was showing -- the layer becomes a Patchy raster in place, instead of
  // snapping back to Photoshop's pixels.
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  accept_missing_psd_text_font_warning_if_present();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(300);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(100);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

  auto* body_applied = live_document.find_layer(body_id);
  CHECK(body_applied != nullptr);
  if (body_applied == nullptr) {
    return;
  }
  CHECK(body_applied->visible() == body_was_visible);
  CHECK(body_applied->metadata().at(patchy::kLayerMetadataTextRasterStatus) == "patchy_raster");
  // The committed render stays on the original glyphs.
  CHECK(std::abs(body_applied->bounds().x - text_bounds.x) <= 24);
  CHECK(std::abs(body_applied->bounds().y - text_bounds.y) <= 24);
}

void ui_imported_psd_raster_preview_keeps_layer_fx_on_entry() {
  skip_without_arial_for_psd_text_preview();
  patchy::Document document(340, 220, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(340, 220, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(120, 70, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(20, 20, 70, 32), QColor(25, 25, 25, 255));

  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Imported Styled", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{90, 70, 120, 70});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Styled";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "34";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#191919";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  patchy::LayerStroke stroke;
  stroke.enabled = true;
  stroke.blend_mode = patchy::BlendMode::Normal;
  stroke.color = patchy::RgbColor{230, 35, 45};
  stroke.opacity = 1.0F;
  stroke.size = 6.0F;
  stroke.position = patchy::LayerStrokePosition::Outside;
  text_layer.layer_style().strokes.push_back(stroke);
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Styled Raster Preview"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  const QPoint stroke_sample(107, 100);
  CHECK(color_close(canvas_pixel(*canvas, stroke_sample), QColor(230, 35, 45), 70));

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(120, 94));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  process_events_for(150);
  // Point text now shows the live render from session entry (no waiting for the first
  // keystroke); the preview layer carries the source's layer style, so the stroke must still be
  // visible on the canvas the moment the edit opens.
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.previewPaintsText").toBool());
  CHECK(editor->property("patchy.textPreviewLayerId").isValid());
  CHECK(color_close(canvas_pixel(*canvas, stroke_sample), QColor(230, 35, 45), 70));

  QTextCursor cursor(editor->document());
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  editor->insertPlainText(QStringLiteral("!"));
  process_events_for(120);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.textPreviewLayerId").isValid());

  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_imported_psd_point_text_reedit_uses_auto_width() {
  patchy::Document document(420, 240, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(420, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(72, 28, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 58, 24), QColor(20, 20, 20, 255));

  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Imported Point", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{116, 86, 72, 28});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Point label";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "32";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "4";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "72";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "28";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 116 112";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBounds] = "0 -32 140 8";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoundingBox] = "0 -24 72 0";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoxBounds] = "0 0 72 28";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Point Text"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(126, 96));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(shown_text_anti_alias(window) == patchy::kTextAntiAliasSharp);
  CHECK(editor->property("patchy.documentTextAntiAlias").toInt() == 4);
  CHECK(editor->property("patchy.documentTextFlow").toString() == QStringLiteral("point"));
  CHECK(editor->property("patchy.documentTextX").toInt() <= 116);
  CHECK(editor->property("patchy.documentTextX").toInt() > 96);
  CHECK(editor->property("patchy.documentTextY").toInt() < 86);
  CHECK(editor->property("patchy.documentTextY").toInt() > 56);
  CHECK(editor->lineWrapMode() == QTextEdit::NoWrap);
  CHECK(editor->property("patchy.documentTextWidth").toInt() >= 160);
  CHECK(editor->width() >= static_cast<int>(std::round(160.0 * canvas->zoom())));
  CHECK(editor->document()->blockCount() == 1);
  editor->setPlainText(QStringLiteral("Point label extended"));
  QApplication::processEvents();
  CHECK(editor->property("patchy.documentTextWidth").toInt() >= 160);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  canvas->set_show_transform_controls(false);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  // The name does not match the auto-derived form of the layer's text, so the commit keeps it.
  auto* text_item = require_layer_item(*layer_list, QStringLiteral("Text: Imported Point"));
  layer_list->clearSelection();
  layer_list->setCurrentItem(text_item);
  text_item->setSelected(true);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->property("patchy.documentTextFlow").toString() == QStringLiteral("point"));
  CHECK(editor->property("patchy.documentTextX").toInt() <= 116);
  CHECK(editor->property("patchy.documentTextX").toInt() > 96);
  CHECK(editor->property("patchy.documentTextY").toInt() < 86);
  CHECK(editor->property("patchy.documentTextY").toInt() > 56);
  CHECK(editor->lineWrapMode() == QTextEdit::NoWrap);
  CHECK(editor->property("patchy.documentTextWidth").toInt() >= 160);
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_imported_psd_point_text_baseline_origin_converts_in_place() {
  skip_without_arial_for_psd_text_preview();
  patchy::Document document(900, 620, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(900, 620, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(235, 47, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 235, 47), QColor(20, 20, 20, 255));

  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Continue", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{536, 479, 235, 47});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Continue";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "72";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "4";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "235";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "47";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  text_layer.metadata()[patchy::kLayerMetadataTextTransform] = "1 0 0 1 536 525";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] = "1 0 0 1 536 525";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBounds] = "0 -60.264404296875 276.5489501953125 18";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoundingBox] =
      "3.0625 -50.000030517578125 273.4150695800781 1.0000152587890625";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoxBounds] = "0 0 276.5489501953125 78.264404296875";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Continue Text"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  canvas->set_show_transform_controls(false);
  QApplication::processEvents();
  const auto original_bounds = dark_document_bounds(*canvas, QRect(520, 460, 320, 100));
  CHECK(original_bounds.has_value());
  CHECK(original_bounds->left() == 536);
  CHECK(original_bounds->top() == 479);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(546, 489));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->property("patchy.documentTextFlow").toString() == QStringLiteral("point"));
  CHECK(editor->property("patchy.documentTextX").toInt() <= original_bounds->left());
  CHECK(editor->property("patchy.documentTextX").toInt() > original_bounds->left() - 24);
  CHECK(editor->property("patchy.documentTextY").toInt() < original_bounds->top());
  CHECK(editor->property("patchy.documentTextY").toInt() < 474);
  CHECK(editor->property("patchy.documentTextY").toInt() > original_bounds->top() - 32);

  QTextCursor cursor(editor->document());
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  editor->insertPlainText(QStringLiteral("!"));
  process_events_for(80);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.documentTextY").toInt() < original_bounds->top());

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  canvas->set_show_transform_controls(false);
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  auto* text_item = require_layer_item(*layer_list, QStringLiteral("Continue!"));
  layer_list->setCurrentItem(text_item);
  text_item->setSelected(true);
  QApplication::processEvents();

  const auto converted_bounds = dark_document_bounds(*canvas, QRect(520, 460, 320, 100));
  CHECK(converted_bounds.has_value());
  CHECK(std::abs(converted_bounds->left() - original_bounds->left()) <= 2);
  CHECK(std::abs(converted_bounds->top() - original_bounds->top()) <= 2);

  const QPoint move_delta(44, 32);
  const auto move_start_doc = QPoint(converted_bounds->left() + 20, converted_bounds->top() + 20);
  const auto move_end_doc = move_start_doc + move_delta;
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  canvas->set_auto_select_layer(false);
  canvas->set_show_transform_controls(false);
  send_mouse(*canvas, QEvent::MouseButtonPress, canvas->widget_position_for_document_point(move_start_doc),
             Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseMove, canvas->widget_position_for_document_point(move_end_doc), Qt::NoButton,
             Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, canvas->widget_position_for_document_point(move_end_doc),
             Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  // The release leaves the Move hover outline on the layer, a near-black line one pixel
  // outside it; the pointer leaving the canvas drops it, so the scan below sees only text.
  QEvent leave_event(QEvent::Leave);
  QApplication::sendEvent(canvas, &leave_event);
  QApplication::processEvents();
  const auto moved_bounds = dark_document_bounds(*canvas, QRect(540, 480, 360, 140));
  CHECK(moved_bounds.has_value());
  CHECK(moved_bounds->left() > converted_bounds->left() + 24);
  CHECK(moved_bounds->top() > converted_bounds->top() + 12);
  const auto moved_layer_rect = canvas->active_layer_document_rect();
  CHECK(moved_layer_rect.has_value());
  canvas->set_show_transform_controls(true);
  QApplication::processEvents();
  const auto bounds_state = canvas->transform_controls_state();
  CHECK(bounds_state.has_value());
  CHECK(bounds_state->reference_position.x() > original_bounds->left() + 8);
  CHECK(bounds_state->reference_position.y() > original_bounds->top() + 8);
  CHECK(canvas->active_layer_document_rect() == moved_layer_rect);
  layer_list->setCurrentItem(text_item);
  text_item->setSelected(true);
  QApplication::processEvents();

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto moved_hit_point =
      canvas->widget_position_for_document_point(QPoint(moved_bounds->left() + 10, moved_bounds->top() + 10));
  send_mouse(*canvas, QEvent::MouseButtonPress, moved_hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, moved_hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());
  CHECK(editor->property("patchy.documentTextX").toInt() > original_bounds->left() + 8);
  CHECK(editor->property("patchy.documentTextX").toInt() <= moved_bounds->left());
  CHECK(editor->property("patchy.documentTextX").toInt() > moved_bounds->left() - 32);
  CHECK(editor->property("patchy.documentTextY").toInt() > original_bounds->top() + 8);
  CHECK(editor->property("patchy.documentTextY").toInt() <= moved_bounds->top());
  CHECK(editor->property("patchy.documentTextY").toInt() > moved_bounds->top() - 40);
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

void ui_imported_psd_mirrored_point_text_uses_local_bounds() {
  skip_without_arial_for_psd_text_preview();
  patchy::Document document(2200, 320, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(2200, 320, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(1951, 167, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 1951, 167), QColor(20, 20, 20, 255));

  patchy::Layer text_layer(document.allocate_layer_id(), "C2KYOTO SIMULATOR", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{130, 59, 1951, 167});
  text_layer.metadata()[patchy::kLayerMetadataText] = "C2KYOTO SIMULATOR";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "178";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextAntiAlias] = "4";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxWidth] = "1951";
  text_layer.metadata()[patchy::kLayerMetadataTextBoxHeight] = "167";
  text_layer.metadata()[patchy::kLayerMetadataTextSourceBlock] = "TySh";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  text_layer.metadata()[patchy::kLayerMetadataTextTransform] =
      "-1.25787768018 0 0.154447958630465 -1.26247300797873 2093.50075867214 62.2146424698701";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextTransform] =
      "-1.25787768018 0 0.154447958630465 -1.26247300797873 2093.50075867214 62.2146424698701";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBounds] =
      "0 -152.1534881591797 1556.326904296875 40.30317306518555";
  text_layer.metadata()[patchy::kLayerMetadataPsdTextBoundingBox] = "4 -130 1553.7626953125 2";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Imported PSD Mirrored Point Text"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  canvas->set_zoom(0.25);
  canvas->set_show_transform_controls(false);
  QApplication::processEvents();
  const auto original_bounds = dark_document_bounds(*canvas, QRect(100, 20, 2050, 240));
  CHECK(original_bounds.has_value());
  CHECK(std::abs(original_bounds->top() - 59) <= 4);

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(160, 80));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  process_events_for(80);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->property("patchy.documentTextFlow").toString() == QStringLiteral("point"));
  CHECK(editor->property("patchy.transformedPreviewOverlayActive").toBool());
  auto* overlay = canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"));
  CHECK(overlay != nullptr);
  const auto editor_polygon_points = overlay->property("patchy.transformedTextEditorPolygon").toList();
  CHECK(editor_polygon_points.size() == 4);
  const auto document_origin = canvas->widget_position_for_document_point(QPoint(0, 0));
  auto polygon_top = std::numeric_limits<double>::max();
  for (const auto& value : editor_polygon_points) {
    const auto point = value.toPointF();
    polygon_top = std::min(polygon_top, (point.y() - static_cast<double>(document_origin.y())) / canvas->zoom());
  }
  CHECK(polygon_top > static_cast<double>(original_bounds->top()) - 70.0);
  CHECK(polygon_top < static_cast<double>(original_bounds->bottom()) + 20.0);

  QTextCursor cursor(editor->document());
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  editor->insertPlainText(QStringLiteral("!"));
  cursor = editor->textCursor();
  cursor.deletePreviousChar();
  editor->setTextCursor(cursor);
  process_events_for(80);
  CHECK(!editor->property("patchy.sourceRasterPreview").toBool());

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);
  auto* text_item = require_layer_item(*layer_list, QStringLiteral("C2KYOTO SIMULATOR"));
  layer_list->setCurrentItem(text_item);
  text_item->setSelected(true);
  QApplication::processEvents();

  const auto converted_bounds = dark_document_bounds(*canvas, QRect(80, 0, 2100, 300));
  CHECK(converted_bounds.has_value());
  CHECK(converted_bounds->top() > original_bounds->top() - 45);
  CHECK(converted_bounds->top() < original_bounds->top() + 90);
  CHECK(converted_bounds->bottom() > original_bounds->top() + 40);
  CHECK(converted_bounds->bottom() < original_bounds->bottom() + 90);
  save_widget_artifact("ui_imported_psd_mirrored_point_text", window);
}

void ui_imported_psd_raster_preview_warns_before_missing_font_substitution() {
  patchy::Document document(320, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));

  patchy::Layer text_layer(document.allocate_layer_id(), "Text: Missing Font", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{86, 62, 118, 36});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Missing";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "PatchyDefinitelyMissingFont123456";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "28";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  document.add_layer(std::move(text_layer));

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Missing Font PSD Text"));
  auto* canvas = require_canvas(window);
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(92, 68));

  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  bool saw_cancel_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("missingTextFontDialog"));
    CHECK(dialog != nullptr);
    CHECK(missing_font_question(*dialog).contains(QStringLiteral("PatchyDefinitelyMissingFont123456")));
    CHECK(missing_font_question(*dialog).contains(QStringLiteral("is not on this computer")));
    saw_cancel_dialog = true;
    answer_missing_font_question(*dialog, false);
  }));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(saw_cancel_dialog);
  CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) == nullptr);

  bool saw_continue_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("missingTextFontDialog"));
    CHECK(dialog != nullptr);
    saw_continue_dialog = true;
    answer_missing_font_question(*dialog, true);
  }));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(saw_continue_dialog);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  CHECK(editor->toPlainText() == QStringLiteral("Missing"));
  send_key(*editor, Qt::Key_Escape);
  QApplication::processEvents();
}

// A family that RESOLVES but cannot draw the layer's characters is missing in every way the
// user cares about. The repro is Patchy's own bundled Noto Naskh Arabic (third_party/fonts):
// the family is in the database, so the old installed-only check said "font available", and a
// Latin type layer set in it then rendered entirely in the Latin fallback with no warning and no
// mark in the layer panel (the NeoGeo label sheet: "Blazing Star" set in NotoNaskhArabic-Bold,
// whose whole ASCII coverage is space, ! , . : and the digits).
void ui_text_layer_font_without_glyph_coverage_counts_as_missing() {
  const auto noto_path = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts/noto_naskh_arabic/NotoNaskhArabic-Bold.ttf");
  if (!QFileInfo::exists(noto_path)) {
    patchy::test::skip("bundled Noto Naskh Arabic font is not staged");
  }
  CHECK(QFontDatabase::addApplicationFont(noto_path) >= 0);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto family = QStringLiteral("Noto Naskh Arabic");
  CHECK(QFontDatabase::families().contains(family));
  if (!QFontDatabase::families().contains(family)) {
    return;
  }

  patchy::Document document(320, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  const auto add_text_layer = [&document](const char* name, const QString& font, const char* text, int top) {
    auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
    fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));
    patchy::Layer layer(document.allocate_layer_id(), name, std::move(pixels));
    layer.set_bounds(patchy::Rect{86, top, 118, 36});
    layer.metadata()[patchy::kLayerMetadataText] = text;
    layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
    layer.metadata()[patchy::kLayerMetadataTextFont] = font.toStdString();
    layer.metadata()[patchy::kLayerMetadataTextSize] = "28";
    layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
    layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
    return document.add_layer(std::move(layer)).id();
  };
  // Same text, one in the coverage-less family and one in a family that really can draw it. The
  // control family has to be whatever the suite actually registered -- Arial on Windows and
  // macOS, Liberation Sans on Linux -- or the control is itself a missing font.
  const auto control_family = patchy::test::visual_test_font().family();
  CHECK(QFontDatabase::families().contains(control_family));
  // Kept apart vertically: a Type click activates the TOPMOST text layer under it.
  const auto naskh_id = add_text_layer("Latin in Naskh", family, "Blazing Star", 20);
  add_text_layer("Latin in Control", control_family, "Blazing Star", 110);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Coverage"));
  QApplication::processEvents();

  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  const auto thumbnail_for = [layer_list](const QString& name) -> QLabel* {
    auto* item = require_layer_item(*layer_list, name);
    auto* row = item == nullptr ? nullptr : layer_list->itemWidget(item);
    return row == nullptr ? nullptr : row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  };
  auto* naskh_thumbnail = thumbnail_for(QStringLiteral("Latin in Naskh"));
  auto* arial_thumbnail = thumbnail_for(QStringLiteral("Latin in Control"));
  CHECK(naskh_thumbnail != nullptr && arial_thumbnail != nullptr);
  if (naskh_thumbnail == nullptr || arial_thumbnail == nullptr) {
    return;
  }
  // The panel names the font in the tooltip and marks the tile; the covered layer keeps the
  // plain text-layer tooltip and an unmarked tile.
  // The font is installed, so the tooltip names the real cause instead of calling it missing.
  CHECK(naskh_thumbnail->toolTip().contains(family));
  CHECK(naskh_thumbnail->toolTip().contains(QStringLiteral("No glyphs for this text in")));
  CHECK(!naskh_thumbnail->toolTip().contains(QStringLiteral("Font is missing on this computer")));
  CHECK(arial_thumbnail->toolTip() == QStringLiteral("Text layer"));
  CHECK(naskh_thumbnail->pixmap().toImage() != arial_thumbnail->pixmap().toImage());

  // And the Type tool warns before substituting, which it could not do while the family looked
  // available.
  auto* canvas = require_canvas(window);
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(92, 26));
  // Select the probed row the way a user would: setting the document's active layer directly is
  // undone by the next layer-list refresh, which re-syncs it from the list's current item.
  layer_list->setCurrentItem(require_layer_item(*layer_list, QStringLiteral("Latin in Naskh")));
  QApplication::processEvents();
  CHECK(patchy::ui::MainWindowTestAccess::document(window).active_layer_id() == naskh_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  bool warned = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("missingTextFontDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    CHECK(missing_font_question(*dialog).contains(family));
    CHECK(missing_font_question(*dialog).contains(QStringLiteral("has no glyphs for this text")));
    CHECK(!missing_font_question(*dialog).contains(QStringLiteral("not on this computer")));
    warned = true;
    answer_missing_font_question(*dialog, false);
  }));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  CHECK(warned);
}

// Reported repro: click into an imported type layer whose font is missing, accept the
// substitution warning, add a letter, click out. The text visibly re-renders in the substituted
// face, but the badge stays -- accepting the warning used to open the session on the missing
// family, so the commit stored that name back over a raster drawn in something else. Continuing
// past the warning has to move the session ONTO the face that draws.
void ui_editing_past_the_missing_font_warning_substitutes_the_font() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto missing = QStringLiteral("PatchyDefinitelyMissingFont123456");
  patchy::Document document(320, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));
  patchy::Layer text_layer(document.allocate_layer_id(), "SCORE", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{40, 40, 118, 36});
  text_layer.metadata()[patchy::kLayerMetadataText] = "SC\n\nORE";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = missing.toStdString();
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "24";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  // A blank line among the runs: its family lives in a BLOCK char format with no fragment, and a
  // separator run is still serialized from it.
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] =
      QStringLiteral("v1\n0\t2\t24\t0\t0\t#202020\t%1\n2\t1\t24\t0\t0\t#202020\t%1\n3\t1\t24\t0\t0\t#202020\t%1"
                     "\n4\t3\t24\t0\t0\t#202020\t%1")
          .arg(missing)
          .toStdString();
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  const auto layer_id = document.add_layer(std::move(text_layer)).id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Missing Font Substitution"));
  auto* canvas = require_canvas(window);
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  QApplication::processEvents();
  const auto badge_tooltip = [layer_list] {
    auto* item = require_layer_item(*layer_list, QStringLiteral("SCORE"));
    auto* row = item == nullptr ? nullptr : layer_list->itemWidget(item);
    auto* thumbnail = row == nullptr ? nullptr : row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
    return thumbnail == nullptr ? QString() : thumbnail->toolTip();
  };
  CHECK(badge_tooltip().contains(QStringLiteral("Font is missing on this computer")));

  patchy::ui::MainWindowTestAccess::document(window).set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  bool warned = false;
  QTimer::singleShot(0, guarded([&warned] {
    auto* dialog = find_top_level_dialog(QStringLiteral("missingTextFontDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    warned = true;
    answer_missing_font_question(*dialog, true);
  }));
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(60, 52));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);
  CHECK(warned);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  // Only a text edit: the font controls are never touched, exactly as reported.
  auto cursor = editor->textCursor();
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  QTest::keyClicks(editor, QStringLiteral("S"));
  QApplication::processEvents();
  process_events_for(250);
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(250);

  const auto* committed = patchy::ui::MainWindowTestAccess::document(window).find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return;
  }
  const auto family = committed->metadata().find(patchy::kLayerMetadataTextFont);
  CHECK(family != committed->metadata().end());
  if (family != committed->metadata().end()) {
    const auto stored = QString::fromStdString(family->second);
    CHECK(stored != missing);
    CHECK(QFontDatabase::families().contains(stored));
  }
  const auto runs = committed->metadata().find(patchy::kLayerMetadataTextRuns);
  CHECK(runs != committed->metadata().end());
  if (runs != committed->metadata().end()) {
    CHECK(!QString::fromStdString(runs->second).contains(missing));
  }
  CHECK(!badge_tooltip().contains(QStringLiteral("Font is missing on this computer")));
}

// Issue 16 (Balmoral LET): the PSD reader used to store DirectWrite's derived "family + face"
// name, which the Windows font database (GDI names) does not list when DirectWrite regroups a
// font under a weight-stretch-style family, so editing an imported layer set in an INSTALLED
// font raised the Missing Font prompt ("Balmoral LET Plain Medium"). Franklin Gothic Medium is
// the same split on a stock Windows font (DirectWrite: family "Franklin Gothic" + face "Medium";
// GDI: family "Franklin Gothic Medium"). A Patchy save names the face by PostScript name exactly
// as Photoshop does, so the reader resolves it through DirectWrite on the way back: the stored
// family has to be one the database lists, the layer panel must not badge it, and entering the
// editor on the imported raster must not warn.
void ui_imported_gdi_family_edits_without_the_missing_font_prompt() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::FranklinGothicMedium);
  const auto family = QStringLiteral("Franklin Gothic Medium");
  skip_without_font_face(family, "GDI-versus-DirectWrite family naming fixture face");

  patchy::Document authored(320, 180, patchy::PixelFormat::rgba8());
  authored.add_pixel_layer("Background", solid_pixels(320, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));
  patchy::Layer text_layer(authored.allocate_layer_id(), "Method", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{86, 62, 118, 36});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Method";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = family.toStdString();
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "28";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextBold] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "false";
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] = "v1\n0\t6\t28\t0\t0\t#202020\tFranklin%20Gothic%20Medium";
  text_layer.metadata()[patchy::kLayerMetadataTextRasterStatus] = "patchy_raster";
  authored.add_layer(std::move(text_layer));

  auto document = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(authored));
  patchy::Layer* imported = nullptr;
  for (auto& layer : document.layers()) {
    if (layer.metadata().count(patchy::kLayerMetadataText) != 0) {
      imported = &layer;
    }
  }
  CHECK(imported != nullptr);
  if (imported == nullptr) {
    return;
  }
  // The PostScript name Patchy wrote ("FranklinGothic-Medium") came back as the GDI family, not
  // as DirectWrite's "Franklin Gothic" (a family the database has never heard of).
  const auto stored = QString::fromStdString(imported->metadata().at(patchy::kLayerMetadataTextFont));
  CHECK(stored == family);
  if (stored != family) {
    return;
  }
  const auto runs = QString::fromStdString(imported->metadata().at(patchy::kLayerMetadataTextRuns));
  CHECK(runs.contains(QStringLiteral("Franklin%20Gothic%20Medium")));
  CHECK(!runs.contains(QStringLiteral("\tMedium")));
  // Photoshop's raster is the state in which the substitution warning is asked.
  imported->metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  const auto layer_id = imported->id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("GDI family"));
  QApplication::processEvents();
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  auto* item = require_layer_item(*layer_list, QStringLiteral("Method"));
  auto* row = item == nullptr ? nullptr : layer_list->itemWidget(item);
  auto* thumbnail = row == nullptr ? nullptr : row->findChild<QLabel*>(QStringLiteral("layerContentThumbnail"));
  CHECK(thumbnail != nullptr);
  if (thumbnail != nullptr) {
    CHECK(thumbnail->toolTip() == QStringLiteral("Text layer"));
  }

  patchy::ui::MainWindowTestAccess::document(window).set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  bool warned = false;
  QTimer::singleShot(0, [&warned] {
    auto* dialog = find_top_level_dialog(QStringLiteral("missingTextFontDialog"));
    if (dialog == nullptr) {
      return;
    }
    warned = true;
    answer_missing_font_question(*dialog, false);
  });
  auto* canvas = require_canvas(window);
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(92, 68));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);
  CHECK(!warned);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor != nullptr) {
    CHECK(editor->toPlainText() == QStringLiteral("Method"));
    send_key(*editor, Qt::Key_Escape);
    QApplication::processEvents();
  }
}

// A family the font database does not have cannot be a row, so a control set to one (a tool
// setting saved on a machine that had the font, a face uninstalled since) parks on some OTHER
// family while its current font still names the missing one. Picking the family the control is
// ALREADY showing then committed through setCurrentIndex alone -- a no-op at an unchanged index --
// so the pick was silently dropped and whatever the pick was meant to fix stayed broken.
void ui_font_picker_applies_a_pick_the_control_already_shows() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto missing = QStringLiteral("PatchyDefinitelyMissingFont123456");
  patchy::ui::MainWindow window;
  show_window(window);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  auto* picker = window.findChild<patchy::ui::FontPickerCombo*>(QStringLiteral("textFontCombo"));
  CHECK(picker != nullptr);
  if (picker == nullptr) {
    return;
  }

  // Asking for a family the database lacks makes some platforms fill in their font-family
  // aliases lazily (CoreText does, fontconfig does on first miss too), and that repopulation
  // re-emits the combo's current row, whose handler writes the displayed family back into the
  // control -- so the first set is swallowed there. Aliases fill in once, so the second set
  // sticks; assert it did rather than testing a state the control is not in.
  picker->setCurrentFont(QFont(missing));
  QApplication::processEvents();
  if (picker->currentFont().family() != missing) {
    picker->setCurrentFont(QFont(missing));
    QApplication::processEvents();
  }
  const auto displayed = picker->currentText();
  CHECK(!displayed.isEmpty());
  CHECK(displayed != missing);                          // the list cannot show a family it lacks
  CHECK(picker->currentFont().family() == missing);     // ... while the control still holds it

  int font_changes = 0;
  QObject::connect(picker, &QFontComboBox::currentFontChanged, picker,
                   [&font_changes](const QFont&) { ++font_changes; });
  picker->showPopup();
  QApplication::processEvents();
  QWidget* popup = nullptr;
  for (auto* widget : QApplication::topLevelWidgets()) {
    if (widget->objectName() == QString::fromLatin1(patchy::ui::kFontPickerPopupObjectName) && widget->isVisible()) {
      popup = widget;
    }
  }
  CHECK(popup != nullptr);
  if (popup == nullptr) {
    return;
  }
  auto* search = popup->findChild<QLineEdit*>(QStringLiteral("textFontPickerSearchEdit"));
  auto* list = popup->findChild<QListView*>(QStringLiteral("textFontPickerList"));
  CHECK(search != nullptr && list != nullptr);
  if (search == nullptr || list == nullptr) {
    return;
  }
  auto* model = list->model();
  for (int row = 0; row < model->rowCount(); ++row) {
    if (model->index(row, 0).data(Qt::DisplayRole).toString() == displayed) {
      list->setCurrentIndex(model->index(row, 0));
      break;
    }
  }
  QTest::keyClick(search, Qt::Key_Return);
  QApplication::processEvents();

  // The pick is heard even though the row never moved, and exactly once.
  CHECK(font_changes == 1);
  CHECK(picker->currentFont().family() == displayed);
}

// Reported repro: click into an imported type layer, press the options-bar Italic button, and
// nothing happens. Not an italic problem -- Qt's mergeCurrentCharFormat only sets the format the
// NEXT typed character gets, so with a bare caret every options-bar control (family, size, bold,
// italic, colour) left the existing runs untouched and they won at render time. Photoshop applies
// the change to the whole type object when nothing is selected.
void ui_text_options_apply_to_the_whole_layer_without_a_selection() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::Document document(320, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));
  patchy::Layer text_layer(document.allocate_layer_id(), "Slanted", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{40, 40, 118, 36});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Jumble";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "24";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "true";
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] = "v1\n0\t6\t24\t0\t1\t#202020\tArial";
  const auto layer_id = document.add_layer(std::move(text_layer)).id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Options Without Selection"));
  auto* canvas = require_canvas(window);
  QApplication::processEvents();

  patchy::ui::MainWindowTestAccess::document(window).set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(60, 52));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);

  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(!editor->textCursor().hasSelection());
  // The layer opens italic; Ctrl+I (the face toggle, now that the bar has no I button) with a
  // bare caret must clear the whole type object.
  QTest::keyClick(editor, Qt::Key_I, Qt::ControlModifier);
  QApplication::processEvents();
  process_events_for(250);

  // Every fragment of the layer has to have dropped italic, not just the typing format.
  bool saw_fragment = false;
  for (auto block = editor->document()->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto fragment = it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      saw_fragment = true;
      CHECK(!fragment.charFormat().font().italic());
    }
  }
  CHECK(saw_fragment);
  // ... and the caret must not have been left holding a select-all.
  CHECK(!editor->textCursor().hasSelection());

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);
  const auto* committed = patchy::ui::MainWindowTestAccess::document(window).find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed != nullptr) {
    const auto runs = committed->metadata().find(patchy::kLayerMetadataTextRuns);
    CHECK(runs != committed->metadata().end());
    if (runs != committed->metadata().end()) {
      // start len size bold italic ... -- the italic column is now 0.
      CHECK(runs->second.find("\t0\t0\t") != std::string::npos);
    }
  }
}

// Bold and italic are two of the four faces those flags can name; a family's real style list is
// arbitrary. The options-bar picker offers that list, and choosing a face the flags cannot say
// has to survive the commit as the runs v5 style column instead of collapsing onto Bold.
void ui_text_style_picker_selects_a_face_the_flags_cannot_name() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::ArialBlack);
  // ariblk.ttf's typographic family is "Arial" with subfamily "Black", so the offscreen database
  // exposes it as a STYLE of Arial -- exactly the case bold+italic cannot express.
  const auto family = QStringLiteral("Arial");
  const auto style = QStringLiteral("Black");
  if (!QFontDatabase::styles(family).contains(style)) {
    patchy::test::skip("no Arial Black face on this machine");
  }

  patchy::Document document(320, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));
  patchy::Layer text_layer(document.allocate_layer_id(), "Styled", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{40, 40, 118, 36});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Weight";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = family.toStdString();
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "24";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] = "v1\n0\t6\t24\t0\t0\t#202020\tArial";
  const auto layer_id = document.add_layer(std::move(text_layer)).id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Style Picker"));
  auto* canvas = require_canvas(window);
  QApplication::processEvents();

  patchy::ui::MainWindowTestAccess::document(window).set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(60, 52));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }

  auto* style_combo = window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
  CHECK(style_combo != nullptr);
  if (style_combo == nullptr) {
    return;
  }
  // Regular is first (Arial has no lighter face), and the family's own faces follow.
  CHECK(style_combo->itemData(0).toString().isEmpty());
  const auto black_index = style_combo->findData(style);
  CHECK(black_index > 0);
  if (black_index <= 0) {
    return;
  }
  style_combo->setCurrentIndex(black_index);
  QApplication::processEvents();
  process_events_for(250);

  bool saw_styled_fragment = false;
  for (auto block = editor->document()->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto fragment = it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      saw_styled_fragment = true;
      CHECK(fragment.charFormat().property(patchy::ui::kTextStyleNameFormatProperty).toString() == style);
      CHECK(fragment.charFormat().font().styleName() == style);
    }
  }
  CHECK(saw_styled_fragment);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);
  const auto* committed = patchy::ui::MainWindowTestAccess::document(window).find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed == nullptr) {
    return;
  }
  const auto runs = committed->metadata().find(patchy::kLayerMetadataTextRuns);
  CHECK(runs != committed->metadata().end());
  if (runs != committed->metadata().end()) {
    CHECK(runs->second.rfind("v5", 0) == 0);
    CHECK(runs->second.find("\tBlack") != std::string::npos);
  }
}

// Photoshop's style list order for a many-weight family (issue 649, from the reporter's Photoshop
// screenshot of Roboto): upright normal width, upright Condensed, Italic, Condensed Italic, each
// block from Thin to Black, with Regular at its weight rather than on top. Pure: no font database.
void ui_text_style_order_follows_photoshop_blocks() {
  const QStringList photoshop{
      QStringLiteral("Thin"), QStringLiteral("ExtraLight"), QStringLiteral("Light"), QStringLiteral("Regular"),
      QStringLiteral("Medium"), QStringLiteral("SemiBold"), QStringLiteral("Bold"), QStringLiteral("ExtraBold"),
      QStringLiteral("Black"),
      QStringLiteral("Condensed Thin"), QStringLiteral("Condensed ExtraLight"), QStringLiteral("Condensed Light"),
      QStringLiteral("Condensed Regular"), QStringLiteral("Condensed Medium"), QStringLiteral("Condensed SemiBold"),
      QStringLiteral("Condensed Bold"), QStringLiteral("Condensed ExtraBold"), QStringLiteral("Condensed Black"),
      QStringLiteral("Thin Italic"), QStringLiteral("ExtraLight Italic"), QStringLiteral("Light Italic"),
      QStringLiteral("Italic"), QStringLiteral("Medium Italic"), QStringLiteral("SemiBold Italic"),
      QStringLiteral("Bold Italic"), QStringLiteral("ExtraBold Italic"), QStringLiteral("Black Italic"),
      QStringLiteral("Condensed Thin Italic"), QStringLiteral("Condensed ExtraLight Italic"),
      QStringLiteral("Condensed Light Italic"), QStringLiteral("Condensed Italic"),
      QStringLiteral("Condensed Medium Italic"), QStringLiteral("Condensed SemiBold Italic"),
      QStringLiteral("Condensed Bold Italic"), QStringLiteral("Condensed ExtraBold Italic"),
      QStringLiteral("Condensed Black Italic")};
  // The reporter's jumbled order first (the old fixed four, then database order), then the rest.
  QStringList jumbled{QStringLiteral("Regular"), QStringLiteral("Italic"), QStringLiteral("Bold"),
                      QStringLiteral("Bold Italic"), QStringLiteral("Light"), QStringLiteral("Condensed Light Italic"),
                      QStringLiteral("Condensed Thin"), QStringLiteral("Condensed ExtraBold Italic"),
                      QStringLiteral("Condensed Black"), QStringLiteral("Thin"), QStringLiteral("Black Italic"),
                      QStringLiteral("Medium")};
  for (const auto& style : photoshop) {
    if (!jumbled.contains(style)) {
      jumbled.append(style);
    }
  }
  CHECK(jumbled.size() == photoshop.size());
  const auto facts_for = [](const QStringList& styles) {
    std::vector<patchy::ui::TextStyleSortFacts> facts;
    for (const auto& style : styles) {
      facts.push_back(patchy::ui::TextStyleSortFacts{style, -1, false});
    }
    return facts;
  };
  // Names alone (the database knows nothing), in either input order.
  CHECK(patchy::ui::text_styles_in_photoshop_order(facts_for(jumbled)) == photoshop);
  QStringList reversed(photoshop.crbegin(), photoshop.crend());
  CHECK(patchy::ui::text_styles_in_photoshop_order(facts_for(reversed)) == photoshop);

  // The database's weight and italic win over the name when it knows them: a "Book" face the
  // font declares at 350 sorts above Regular, and a "Kursiv" face it calls italic joins the
  // italic block.
  const std::vector<patchy::ui::TextStyleSortFacts> database{
      {QStringLiteral("Kursiv"), 400, true},
      {QStringLiteral("Regular"), 400, false},
      {QStringLiteral("Book"), 350, false},
      {QStringLiteral("Bold"), 700, false}};
  CHECK((patchy::ui::text_styles_in_photoshop_order(database) ==
         QStringList{QStringLiteral("Book"), QStringLiteral("Regular"), QStringLiteral("Bold"),
                     QStringLiteral("Kursiv")}));

  // Name spellings: spaces and hyphens inside a word, the width word read before the weight
  // (ExtraCondensed Light is a Light face, not ExtraLight), condensed widths nearest normal
  // first, then the expanded ones, and Oblique as italic.
  const auto key = [](const QString& style) {
    return patchy::ui::text_style_order_key(patchy::ui::TextStyleSortFacts{style, -1, false});
  };
  CHECK((key(QStringLiteral("Extra Light")) == patchy::ui::TextStyleOrderKey{0, 0, 200}));
  CHECK((key(QStringLiteral("Semi-Bold Oblique")) == patchy::ui::TextStyleOrderKey{1, 0, 600}));
  CHECK((key(QStringLiteral("ExtraCondensed Light")) == patchy::ui::TextStyleOrderKey{0, 38, 300}));
  CHECK((key(QStringLiteral("Narrow Bold")) == patchy::ui::TextStyleOrderKey{0, 25, 700}));
  CHECK((key(QStringLiteral("Heavy")) == patchy::ui::TextStyleOrderKey{0, 0, 900}));
  CHECK((patchy::ui::text_styles_in_photoshop_order(facts_for(
             {QStringLiteral("Expanded"), QStringLiteral("ExtraCondensed"), QStringLiteral("SemiCondensed"),
              QStringLiteral("Regular"), QStringLiteral("Condensed")})) ==
         QStringList{QStringLiteral("Regular"), QStringLiteral("SemiCondensed"), QStringLiteral("Condensed"),
                     QStringLiteral("ExtraCondensed"), QStringLiteral("Expanded")}));
}

// The picker lists a family's REAL faces in Photoshop's order, and a face-baked display family
// left behind by older imports (the shape "Bookman Old Style Italic" took: the whole family
// declares weight 500, which used to trip the reader's keep-the-real-face rule) still resolves
// through the family+face split. Asked with the unsplit name, the font database lists nothing at
// all, which is what emptied the picker down to a lone Regular row and made Ctrl+B/Ctrl+I divert
// to faux. Probed with "Arial Italic" so no new family registration can move later tests'
// missing-font fallback metrics; the weight-500 Bookman resolution itself is pinned in the core
// suite (psd_text_flag_expressible_face_never_bakes_into_the_family).
void ui_text_style_combo_lists_real_faces_in_photoshop_order() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto family = QStringLiteral("Arial");
  const auto installed_styles = QFontDatabase::styles(family);
  for (const auto& required : {QStringLiteral("Regular"), QStringLiteral("Italic"),
                               QStringLiteral("Bold"), QStringLiteral("Bold Italic")}) {
    if (!installed_styles.contains(required)) {
      patchy::test::skip("this machine lacks the four-face Arial family the probe needs");
    }
  }

  patchy::Document document(320, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));
  patchy::Layer text_layer(document.allocate_layer_id(), "Jumble", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{40, 40, 118, 36});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Jumble";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial Italic";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "24";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "true";
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] =
      "v1\n0\t6\t24\t0\t1\t#202020\tArial%20Italic";
  const auto layer_id = document.add_layer(std::move(text_layer)).id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Faces In Order"));
  auto* canvas = require_canvas(window);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::document(window).set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(60, 52));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }

  auto* style_combo = window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
  CHECK(style_combo != nullptr);
  if (style_combo != nullptr) {
    // Photoshop's order (issue 649): upright faces by weight, then the italic ones. An earlier
    // test may have registered Arial Black, a style of Arial here; it is the heaviest upright
    // face, so it lands between Bold and Italic. No duplicate rows.
    CHECK(style_combo->count() >= 4);
    QStringList seen;
    for (int index = 0; index < style_combo->count(); ++index) {
      const auto face = style_combo->itemData(index).toString();
      CHECK(!seen.contains(face, Qt::CaseInsensitive));
      seen.append(face);
    }
    QStringList expected{QString(), QStringLiteral("Bold")};
    if (seen.contains(QStringLiteral("Black"))) {
      expected.append(QStringLiteral("Black"));
    }
    expected.append({QStringLiteral("Italic"), QStringLiteral("Bold Italic")});
    QStringList known_rows;
    for (const auto& face : seen) {
      if (face.isEmpty() || expected.contains(face)) {
        known_rows.append(face);
      }
    }
    CHECK(known_rows == expected);
    // The run's italic flag lands the picker on the face it describes.
    CHECK(style_combo->currentData().toString() == QStringLiteral("Italic"));
  }
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);
}

// Picking "Bold" in the dropdown says the same thing the bold flag records, so the commit stays
// on the flag columns with NO recorded style: ordinary bold text keeps round-tripping through
// runs v1-v4 exactly as before the picker existed, and only a face the flags cannot express
// (Black, Demi) escalates to v5.
void ui_picking_bold_in_style_combo_stays_flag_expressible() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto family = QStringLiteral("Arial");
  if (!QFontDatabase::styles(family).contains(QStringLiteral("Bold"))) {
    patchy::test::skip("no real Arial Bold face registered on this machine");
  }

  patchy::Document document(320, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));
  patchy::Layer text_layer(document.allocate_layer_id(), "Weight", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{40, 40, 118, 36});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Weight";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = family.toStdString();
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "24";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] = "v1\n0\t6\t24\t0\t0\t#202020\tArial";
  const auto layer_id = document.add_layer(std::move(text_layer)).id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Flag Expressible"));
  auto* canvas = require_canvas(window);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::document(window).set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(60, 52));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  auto* style_combo = window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
  CHECK(editor != nullptr);
  CHECK(style_combo != nullptr);
  if (editor == nullptr || style_combo == nullptr) {
    return;
  }
  const auto bold_index = style_combo->findData(QStringLiteral("Bold"));
  CHECK(bold_index > 0);
  if (bold_index <= 0) {
    return;
  }
  style_combo->setCurrentIndex(bold_index);
  QApplication::processEvents();
  process_events_for(250);

  bool saw_fragment = false;
  for (auto block = editor->document()->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto fragment = it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      saw_fragment = true;
      CHECK(fragment.charFormat().font().bold());
      CHECK(fragment.charFormat().property(patchy::ui::kTextStyleNameFormatProperty).toString().isEmpty());
    }
  }
  CHECK(saw_fragment);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);
  const auto* committed = patchy::ui::MainWindowTestAccess::document(window).find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed != nullptr) {
    const auto runs = committed->metadata().find(patchy::kLayerMetadataTextRuns);
    CHECK(runs != committed->metadata().end());
    if (runs != committed->metadata().end()) {
      CHECK(runs->second.rfind("v5", 0) != 0);
      CHECK(runs->second.find("\t1\t0\t#202020\tArial") != std::string::npos);
    }
  }
}

// The Dungeon Scroll Quit button: a Bookman Old Style run on the real Italic face. Bookman
// declares its whole line light (Regular 300, Bold 600 on the Windows database), so
// QFontDatabase::bold() answers FALSE for its real Bold faces and a database-only flag reading
// silently collapsed a "Bold Italic" pick to plain italic: the glyphs never changed. Picking
// "Bold Italic" must land BOTH axes on the run whatever weights the family declares.
void ui_bold_italic_pick_works_on_sub_bold_weight_family() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::BookmanOldStyle);
  const auto family = QStringLiteral("Bookman Old Style");
  if (!QFontDatabase::styles(family).contains(QStringLiteral("Bold Italic"))) {
    patchy::test::skip("no four-face Bookman Old Style family on this machine");
  }

  patchy::Document document(320, 180, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(320, 180, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  auto pixels = solid_pixels(118, 36, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(pixels, QRect(0, 0, 96, 30), QColor(20, 20, 20, 255));
  patchy::Layer text_layer(document.allocate_layer_id(), "Quit", std::move(pixels));
  text_layer.set_bounds(patchy::Rect{40, 40, 118, 36});
  text_layer.metadata()[patchy::kLayerMetadataText] = "Quit";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = family.toStdString();
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "24";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  text_layer.metadata()[patchy::kLayerMetadataTextItalic] = "true";
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] =
      "v1\n0\t4\t24\t0\t1\t#202020\tBookman%20Old%20Style";
  const auto layer_id = document.add_layer(std::move(text_layer)).id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Quit Bold Italic"));
  auto* canvas = require_canvas(window);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::document(window).set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit_point = canvas->widget_position_for_document_point(QPoint(60, 52));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit_point, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit_point, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  auto* style_combo = window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
  CHECK(editor != nullptr);
  CHECK(style_combo != nullptr);
  if (editor == nullptr || style_combo == nullptr) {
    return;
  }
  CHECK(style_combo->currentData().toString().compare(QStringLiteral("Italic"), Qt::CaseInsensitive) == 0);

  editor->selectAll();
  QApplication::processEvents();
  const auto bold_italic_index = style_combo->findData(QStringLiteral("Bold Italic"));
  CHECK(bold_italic_index > 0);
  if (bold_italic_index <= 0) {
    return;
  }
  style_combo->setCurrentIndex(bold_italic_index);
  QApplication::processEvents();
  process_events_for(250);

  bool saw_fragment = false;
  for (auto block = editor->document()->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto fragment = it.fragment();
      if (!fragment.isValid() || fragment.length() <= 0) {
        continue;
      }
      saw_fragment = true;
      CHECK(fragment.charFormat().font().bold());
      CHECK(fragment.charFormat().font().italic());
    }
  }
  CHECK(saw_fragment);

  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);
  const auto* committed = patchy::ui::MainWindowTestAccess::document(window).find_layer(layer_id);
  CHECK(committed != nullptr);
  if (committed != nullptr) {
    const auto runs = committed->metadata().find(patchy::kLayerMetadataTextRuns);
    CHECK(runs != committed->metadata().end());
    if (runs != committed->metadata().end()) {
      CHECK(runs->second.find("\t1\t1\t#202020\tBookman%20Old%20Style") != std::string::npos);
    }
  }
}

// Faux italic slants the run's OWN face. Qt cannot express that through QFont at all
// (setStyle(StyleOblique) resolves to the family's real Italic face), so the renderer shears the
// drawn line about its baseline. The proof is geometric: the same glyphs, rasterized with the
// runs v6 faux-italic column set, must lean -- ink near the top sits to the RIGHT of ink near the
// baseline -- while the advances, and so the layer's left edge, stay put.
void ui_faux_italic_shears_the_rendered_glyphs() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::Document document(360, 200, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(360, 200, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  // "HH" has nothing but vertical stems, so any lean is the shear and not a glyph shape.
  const auto add_layer = [&document](const char* name, bool faux_italic, int top) {
    patchy::Layer layer(document.allocate_layer_id(), name,
                        solid_pixels(240, 80, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
    layer.set_bounds(patchy::Rect{40, top, 240, 80});
    layer.metadata()[patchy::kLayerMetadataText] = "HH";
    layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
    layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
    layer.metadata()[patchy::kLayerMetadataTextSize] = "64";
    layer.metadata()[patchy::kLayerMetadataTextColor] = "#000000";
    // start len size bold italic color family leading tracking hscale vscale fauxbold style fauxitalic
    std::string runs = "v6\n0\t2\t64\t0\t0\t#000000\tArial\tauto\t0\t1\t1\t0\t\t";
    runs.push_back(faux_italic ? '1' : '0');
    layer.metadata()[patchy::kLayerMetadataTextRuns] = std::move(runs);
    return document.add_layer(std::move(layer)).id();
  };
  const auto upright_id = add_layer("Upright", false, 20);
  const auto slanted_id = add_layer("Slanted", true, 110);

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Faux Italic"));
  QApplication::processEvents();
  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  auto* canvas = require_canvas(window);

  // Leftmost inked column in the top and bottom fifths of the glyphs.
  struct Lean {
    int top_left{0};
    int bottom_left{0};
    int width{0};
    bool valid{false};
  };
  auto* layer_list = window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(layer_list != nullptr);
  if (layer_list == nullptr) {
    return;
  }
  // An unchanged edit -> apply is what re-renders a layer through Patchy's own text engine.
  const auto measure = [&](patchy::LayerId id, const QString& row_name, int click_y) {
    layer_list->setCurrentItem(require_layer_item(*layer_list, row_name));
    QApplication::processEvents();
    CHECK(live_document.active_layer_id() == id);
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    const auto hit = canvas->widget_position_for_document_point(QPoint(60, click_y));
    send_mouse(*canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    process_events_for(250);
    CHECK(canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) != nullptr);
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    process_events_for(200);
    Lean lean;
    const auto* layer = live_document.find_layer(id);
    if (layer == nullptr) {
      return lean;
    }
    const auto bounds = patchy::visible_alpha_local_bounds(layer->pixels());
    if (!bounds.has_value() || bounds->height < 10) {
      return lean;
    }
    const auto leftmost_in_rows = [&](int from, int to) {
      const auto band = alpha_pixel_bounds_in_rows(layer->pixels(), from, to);
      return band.has_value() ? band->left() : -1;
    };
    const auto band_height = std::max(1, bounds->height / 5);
    lean.top_left = leftmost_in_rows(bounds->y, bounds->y + band_height);
    lean.bottom_left = leftmost_in_rows(bounds->y + bounds->height - band_height, bounds->y + bounds->height);
    lean.width = bounds->width;
    lean.valid = lean.top_left >= 0 && lean.bottom_left >= 0;
    return lean;
  };

  const auto upright = measure(upright_id, QStringLiteral("Upright"), 40);
  const auto slanted = measure(slanted_id, QStringLiteral("Slanted"), 130);
  CHECK(upright.valid && slanted.valid);
  if (!upright.valid || !slanted.valid) {
    return;
  }
  std::printf("  faux italic: upright top=%d bottom=%d w=%d | slanted top=%d bottom=%d w=%d\n", upright.top_left,
              upright.bottom_left, upright.width, slanted.top_left, slanted.bottom_left, slanted.width);
  std::fflush(stdout);
  // Upright stems are plumb: the top and bottom of the ink start at the same column.
  CHECK(std::abs(upright.top_left - upright.bottom_left) <= 2);
  // Sheared stems lean right with height. At 64px, a cap is ~46px tall and tan(12 deg) puts the
  // top ~9px right of the foot; allow for the band being a fifth of the glyph.
  CHECK(slanted.top_left - slanted.bottom_left >= 4);
  // The slant costs width but must not change the advances, so it stays within the lean.
  CHECK(slanted.width > upright.width);
  CHECK(slanted.width - upright.width <= upright.width / 2);
}

// Faux bold against Photoshop 2026's own rasters (captures in local-test-fixtures/faux-bold-
// calibration, measured with the same coverage edges): "HHHHHHHHHH" in Smooth antialiasing at
// 72 ppi, plain and with FauxBold, in each face and size below. Photoshop widens every advance by
// ~0.027 em but its outline stroke stops at 1px, so a 62.5px line grows 16.25px and its ink 1px
// in height; the old 0.03 em stroke-and-advance grew it 18.75px wide and 1.9px tall
// (layer_effects.psd, card local-018). The deltas hold for any face, so this runs everywhere.
struct InkEdges {
  double left{0.0};
  double right{0.0};
  double top{0.0};
  double bottom{0.0};
  bool valid{false};
};

// Ink extent to a fraction of a pixel: the outermost inked column/row counts for its coverage.
InkEdges coverage_ink_edges(const patchy::PixelBuffer& pixels) {
  InkEdges edges;
  const auto channels = pixels.format().channels;
  if (pixels.empty() || channels < 4U) {
    return edges;
  }
  const auto bytes = pixels.data();
  const auto stride = pixels.stride_bytes();
  std::vector<int> column_max(static_cast<std::size_t>(pixels.width()), 0);
  std::vector<int> row_max(static_cast<std::size_t>(pixels.height()), 0);
  for (int y = 0; y < pixels.height(); ++y) {
    for (int x = 0; x < pixels.width(); ++x) {
      const int alpha = bytes[static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * channels + 3U];
      auto& column = column_max[static_cast<std::size_t>(x)];
      auto& row = row_max[static_cast<std::size_t>(y)];
      column = std::max(column, alpha);
      row = std::max(row, alpha);
    }
  }
  const auto first = [](const std::vector<int>& values) {
    for (std::size_t i = 0; i < values.size(); ++i) {
      if (values[i] > 0) {
        return static_cast<int>(i);
      }
    }
    return -1;
  };
  const auto last = [](const std::vector<int>& values) {
    for (std::size_t i = values.size(); i-- > 0;) {
      if (values[i] > 0) {
        return static_cast<int>(i);
      }
    }
    return -1;
  };
  const int x0 = first(column_max);
  const int x1 = last(column_max);
  const int y0 = first(row_max);
  const int y1 = last(row_max);
  if (x0 < 0 || y0 < 0) {
    return edges;
  }
  edges.left = x0 + 1.0 - column_max[static_cast<std::size_t>(x0)] / 255.0;
  edges.right = x1 + column_max[static_cast<std::size_t>(x1)] / 255.0;
  edges.top = y0 + 1.0 - row_max[static_cast<std::size_t>(y0)] / 255.0;
  edges.bottom = y1 + row_max[static_cast<std::size_t>(y1)] / 255.0;
  edges.valid = true;
  return edges;
}

void ui_faux_bold_widening_matches_photoshop_captures() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::ArialBlack);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::Georgia);
  struct Capture {
    const char* family;
    bool italic;
    double size;
    double photoshop_width_gain;   // faux minus plain ink width, px
    double photoshop_height_gain;  // faux minus plain ink height, px
  };
  const std::array<Capture, 12> captures{{
      {"Arial Black", false, 12.0, 3.25, 0.25},  {"Arial Black", false, 24.0, 6.50, 0.25},
      {"Arial Black", false, 62.5, 16.25, 1.00}, {"Arial Black", false, 120.0, 30.00, 1.00},
      {"Arial", false, 12.0, 3.50, 0.25},        {"Arial", false, 24.0, 6.50, 0.25},
      {"Arial", false, 62.5, 16.25, 1.00},       {"Arial", false, 120.0, 30.00, 1.00},
      {"Georgia", true, 12.0, 3.31, 0.25},       {"Georgia", true, 24.0, 6.63, 0.25},
      {"Georgia", true, 62.5, 16.06, 1.00},      {"Georgia", true, 120.0, 29.94, 1.00},
  }};
  const auto text = QStringLiteral("HHHHHHHHHH");
  const auto render = [&text](const Capture& capture, bool faux_bold) {
    patchy::ui::TextToolSettings settings;
    settings.text = text;
    settings.family = QString::fromUtf8(capture.family);
    settings.size = static_cast<int>(std::lround(capture.size));
    settings.italic = capture.italic;
    settings.photoshop_layout = true;
    // start len size bold italic color family leading tracking hscale vscale fauxbold
    const auto runs = QStringLiteral("v4\n0\t%1\t%2\t0\t%3\t#000000\t%4\tauto\t0\t1\t1\t%5")
                          .arg(text.size())
                          .arg(capture.size)
                          .arg(capture.italic ? 1 : 0)
                          .arg(settings.family)
                          .arg(faux_bold ? 1 : 0);
    const auto rendered =
        patchy::ui::render_text_pixels_with_local_rect(settings, QColor(Qt::black), 4096, QString(), runs);
    return coverage_ink_edges(rendered.pixels);
  };
  // Print every row before checking any, so a failure shows the whole table.
  std::vector<std::pair<double, double>> gains;
  bool all_inked = true;
  for (const auto& capture : captures) {
    const auto plain = render(capture, false);
    const auto bold = render(capture, true);
    all_inked = all_inked && plain.valid && bold.valid;
    const auto width_gain = (bold.right - bold.left) - (plain.right - plain.left);
    const auto height_gain = (bold.bottom - bold.top) - (plain.bottom - plain.top);
    std::printf("  %-11s %5.1fpx  width +%.2f (photoshop +%.2f)  height +%.2f (photoshop +%.2f)\n", capture.family,
                capture.size, width_gain, capture.photoshop_width_gain, height_gain, capture.photoshop_height_gain);
    gains.emplace_back(width_gain, height_gain);
  }
  std::fflush(stdout);
  CHECK(all_inked);
  for (std::size_t i = 0; i < captures.size(); ++i) {
    // Glyph origins land on whole pixels, so the ten-glyph line can round up to 1px either way.
    CHECK(std::abs(gains[i].first - captures[i].photoshop_width_gain) <= 1.0);
    // Below ~36px Photoshop's ink height moves in quarter pixels (+0.25 for a 0.3-0.7px stroke).
    // CoreText's antialiasing inks Arial's 62.5px stroke 0.6px shorter than these Windows
    // captures (+0.40 against +1.00).
#ifdef Q_OS_MACOS
    constexpr double kHeightTolerance = 0.65;
#else
    constexpr double kHeightTolerance = 0.6;
#endif
    CHECK(std::abs(gains[i].second - captures[i].photoshop_height_gain) <= kHeightTolerance);
  }
}

// Issue 466: faux italic (and faux bold) ticked in the Character dialog with part of a line
// selected styles only the selected characters. "HH HH" with the second word selected: only its
// stems lean, and the first word keeps its exact pixels; faux bold on the first word then thickens
// that word alone. The run columns carry each flag on the selected runs only.
void ui_faux_italic_on_a_selection_slants_only_the_selected_characters() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::Document document(480, 160, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(480, 160, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer text_layer(document.allocate_layer_id(), "Words",
                           solid_pixels(400, 100, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  text_layer.set_bounds(patchy::Rect{20, 30, 400, 100});
  text_layer.metadata()[patchy::kLayerMetadataText] = "HH HH";
  text_layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  text_layer.metadata()[patchy::kLayerMetadataTextFont] = "Arial";
  text_layer.metadata()[patchy::kLayerMetadataTextSize] = "64";
  text_layer.metadata()[patchy::kLayerMetadataTextColor] = "#000000";
  text_layer.metadata()[patchy::kLayerMetadataTextRuns] = "v1\n0\t5\t64\t0\t0\t#000000\tArial";
  const auto layer_id = document.add_layer(std::move(text_layer)).id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Faux Italic Selection"));
  QApplication::processEvents();
  auto& live_document = patchy::ui::MainWindowTestAccess::document(window);
  live_document.set_active_layer(layer_id);
  auto* canvas = require_canvas(window);

  // Opens the layer in the Type tool, optionally ticks `checkbox` in the Character dialog with
  // [from, to) selected, and commits through Move (which re-renders the layer).
  const auto edit = [&](int from, int to, const char* checkbox) {
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    const auto hit = canvas->widget_position_for_document_point(QPoint(45, 70));
    send_mouse(*canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    process_events_for(250);
    auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    if (editor != nullptr && checkbox != nullptr) {
      auto cursor = editor->textCursor();
      cursor.setPosition(from);
      cursor.setPosition(to, QTextCursor::KeepAnchor);
      editor->setTextCursor(cursor);
      QApplication::processEvents();
      auto* character_button = window.findChild<QPushButton*>(QStringLiteral("textCharacterButton"));
      CHECK(character_button != nullptr);
      bool ticked = false;
      QTimer::singleShot(0, guarded([&window, &ticked, checkbox] {
        auto* dialog = window.findChild<QDialog*>(QStringLiteral("textCharacterDialog"));
        CHECK(dialog != nullptr);
        if (dialog == nullptr) {
          return;
        }
        if (auto* box = dialog->findChild<QAbstractButton*>(QString::fromLatin1(checkbox)); box != nullptr) {
          CHECK(!box->isChecked());
          box->click();
          process_events_for(50);
          ticked = box->isChecked();
        }
        dialog->close();
      }));
      if (character_button != nullptr) {
        character_button->click();
      }
      QApplication::processEvents();
      CHECK(ticked);
    }
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    process_events_for(200);
  };

  // Alpha of the layer at a DOCUMENT point (0 outside the raster).
  const auto alpha_at = [&live_document, layer_id](int x, int y) -> int {
    const auto* layer = std::as_const(live_document).find_layer(layer_id);
    if (layer == nullptr) {
      return 0;
    }
    const auto& pixels = layer->pixels();
    const int local_x = x - layer->bounds().x;
    const int local_y = y - layer->bounds().y;
    if (local_x < 0 || local_y < 0 || local_x >= pixels.width() || local_y >= pixels.height() ||
        pixels.format().channels < 4U) {
      return 0;
    }
    const auto offset = static_cast<std::size_t>(local_y) * pixels.stride_bytes() +
                        static_cast<std::size_t>(local_x) * pixels.format().channels + 3U;
    const auto bytes = pixels.data();
    return offset < bytes.size() ? static_cast<int>(bytes[offset]) : 0;
  };
  constexpr int kInk = 12;
  const auto column_inked_in_rows = [&](int x, int y0, int y1) {
    for (int y = y0; y < y1; ++y) {
      if (alpha_at(x, y) >= kInk) {
        return true;
      }
    }
    return false;
  };
  const auto column_inked = [&](int x) { return column_inked_in_rows(x, 0, 160); };
  // Leftmost inked column of a document column range, within the rows given.
  const auto leftmost_ink = [&](int x0, int x1, int y0, int y1) {
    for (int x = x0; x < x1; ++x) {
      if (column_inked_in_rows(x, y0, y1)) {
        return x;
      }
    }
    return -1;
  };
  const auto snapshot = [&](int x0, int x1) {
    std::vector<int> alpha;
    for (int y = 0; y < 160; ++y) {
      for (int x = x0; x < x1; ++x) {
        alpha.push_back(alpha_at(x, y));
      }
    }
    return alpha;
  };
  // The first word's left edge, where its ink ends, and where the second word's ink starts.
  struct Words {
    int first_left{-1};
    int gap_start{-1};
    int second_left{-1};
    bool valid{false};
  };
  const auto find_words = [&] {
    Words words;
    words.first_left = leftmost_ink(0, 480, 0, 160);
    if (words.first_left < 0) {
      return words;
    }
    // The word space is the widest blank column run inside the ink (the H-to-H gap is narrower).
    int last_inked = words.first_left;
    for (int x = words.first_left; x < 480; ++x) {
      if (column_inked(x)) {
        last_inked = x;
      }
    }
    int blank_start = -1;
    for (int x = words.first_left; x <= last_inked; ++x) {
      if (!column_inked(x)) {
        if (blank_start < 0) {
          blank_start = x;
        }
      } else if (blank_start >= 0) {
        if (x - blank_start > words.second_left - words.gap_start) {
          words.gap_start = blank_start;
          words.second_left = x;
        }
        blank_start = -1;
      }
    }
    words.valid = words.gap_start > words.first_left + 40 && words.second_left > words.gap_start + 4 &&
                  last_inked > words.second_left + 40;
    return words;
  };

  // Upright baseline: the same Patchy re-render with nothing changed.
  edit(0, 0, nullptr);
  const auto upright = find_words();
  CHECK(upright.valid);
  if (!upright.valid) {
    return;
  }
  const int split = (upright.gap_start + upright.second_left) / 2;
  const auto upright_first_word = snapshot(0, split);
  int ink_top = 160;
  int ink_bottom = -1;
  for (int y = 0; y < 160; ++y) {
    for (int x = 0; x < 480; ++x) {
      if (alpha_at(x, y) >= kInk) {
        ink_top = std::min(ink_top, y);
        ink_bottom = std::max(ink_bottom, y);
        break;
      }
    }
  }
  CHECK(ink_bottom - ink_top > 20);
  const int band = std::max(1, (ink_bottom - ink_top + 1) / 5);
  // How far right the top fifth of a word's stems starts compared with its bottom fifth.
  const auto lean_of = [&](int x0, int x1) {
    return leftmost_ink(x0, x1, ink_top, ink_top + band) -
           leftmost_ink(x0, x1, ink_bottom + 1 - band, ink_bottom + 1);
  };
  CHECK(std::abs(lean_of(0, split)) <= 2);
  CHECK(std::abs(lean_of(split, 480)) <= 2);

  // start len size bold italic color family leading tracking hscale vscale fauxbold style fauxitalic
  const auto run_lines = [&live_document, layer_id] {
    std::vector<QStringList> runs;
    const auto* current = std::as_const(live_document).find_layer(layer_id);
    if (current == nullptr) {
      return runs;
    }
    const auto found = current->metadata().find(patchy::kLayerMetadataTextRuns);
    if (found == current->metadata().end()) {
      return runs;
    }
    const auto lines = QString::fromStdString(found->second).split(QLatin1Char('\n'));
    for (int index = 1; index < lines.size(); ++index) {
      const auto fields = lines[index].split(QLatin1Char('\t'));
      if (fields.size() >= 2) {
        runs.push_back(fields);
      }
    }
    return runs;
  };
  const auto flag = [](const QStringList& fields, int column) {
    return fields.size() > column && fields[column] == QStringLiteral("1");
  };

  // Faux italic on the second word only.
  edit(3, 5, "textCharacterFauxItalic");
  bool saw_italic_run = false;
  for (const auto& fields : run_lines()) {
    const int start = fields[0].toInt();
    const int end = start + fields[1].toInt();
    std::printf("  run %d..%d fauxitalic=%d\n", start, end, flag(fields, 13) ? 1 : 0);
    if (end <= 3) {
      CHECK(!flag(fields, 13));
    } else if (start >= 3) {
      CHECK(flag(fields, 13));
      saw_italic_run = true;
    } else {
      CHECK(false);  // a run straddling the selection edge
    }
  }
  CHECK(saw_italic_run);
  save_widget_artifact("text_faux_italic_selection", *canvas);
  const auto first_lean = lean_of(0, split);
  const auto second_lean = lean_of(split, 480);
  std::printf("  faux italic selection: first word lean=%d, second word lean=%d\n", first_lean, second_lean);
  std::fflush(stdout);
  CHECK(std::abs(first_lean) <= 2);
  CHECK(second_lean >= 4);
  // The unselected word is pixel for pixel what it was.
  CHECK(snapshot(0, split) == upright_first_word);

  // Faux bold on the first word only: it thickens, the italic second word keeps its lean.
  edit(0, 2, "textCharacterFauxBold");
  bool saw_bold_run = false;
  for (const auto& fields : run_lines()) {
    const int start = fields[0].toInt();
    const int end = start + fields[1].toInt();
    std::printf("  run %d..%d fauxbold=%d fauxitalic=%d\n", start, end, flag(fields, 11) ? 1 : 0,
                flag(fields, 13) ? 1 : 0);
    if (end <= 2) {
      CHECK(flag(fields, 11));
      CHECK(!flag(fields, 13));
      saw_bold_run = true;
    } else if (start >= 2) {
      CHECK(!flag(fields, 11));
      CHECK(flag(fields, 13) == (start >= 3));
    } else {
      CHECK(false);
    }
  }
  CHECK(saw_bold_run);
  save_widget_artifact("text_faux_bold_selection", *canvas);
  const auto bold = find_words();
  CHECK(bold.valid);
  if (!bold.valid) {
    return;
  }
  std::printf("  faux bold selection: first word width %d -> %d\n", upright.gap_start - upright.first_left,
              bold.gap_start - bold.first_left);
  std::fflush(stdout);
  CHECK(bold.gap_start - bold.first_left > upright.gap_start - upright.first_left);
  const int bold_split = (bold.gap_start + bold.second_left) / 2;
  CHECK(std::abs(lean_of(0, bold_split)) <= 2);
  CHECK(lean_of(bold_split, 480) >= 4);

  // Both flags stay on their own runs through a PSD save and reopen.
  const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(live_document));
  bool reread_text = false;
  for (const auto& reread_layer : reread.layers()) {
    const auto found = reread_layer.metadata().find(patchy::kLayerMetadataTextRuns);
    if (reread_layer.name() != "Words" || found == reread_layer.metadata().end()) {
      continue;
    }
    reread_text = true;
    const auto lines = QString::fromStdString(found->second).split(QLatin1Char('\n'));
    for (int index = 1; index < lines.size(); ++index) {
      const auto fields = lines[index].split(QLatin1Char('\t'));
      if (fields.size() < 2) {
        continue;
      }
      const int start = fields[0].toInt();
      const int end = start + fields[1].toInt();
      std::printf("  reopened run %d..%d fauxbold=%d fauxitalic=%d\n", start, end, flag(fields, 11) ? 1 : 0,
                  flag(fields, 13) ? 1 : 0);
      if (end <= 2) {
        CHECK(flag(fields, 11) && !flag(fields, 13));
      } else if (start >= 3) {
        CHECK(!flag(fields, 11) && flag(fields, 13));
      } else if (start >= 2 && end <= 3) {
        CHECK(!flag(fields, 11) && !flag(fields, 13));
      } else {
        CHECK(false);
      }
    }
  }
  CHECK(reread_text);
}

// Ctrl+B and Ctrl+I have to mean something for every family. Century Gothic ships Regular and
// Bold but NO italic, so Ctrl+I has no real face to select: Qt would quietly hand back Regular
// and the shortcut would look broken (the reported "clicking italics does nothing" in another
// guise). It applies Photoshop's FAUX italic instead, while Ctrl+B still selects the real Bold
// face, and a second Ctrl+I clears the synthetic slant again.
void ui_bold_italic_fall_back_to_faux_when_the_family_lacks_the_face() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::CenturyGothic);
  const auto family = QStringLiteral("Century Gothic");
  const auto styles = QFontDatabase::styles(family);
  if (!styles.contains(QStringLiteral("Bold")) || styles.contains(QStringLiteral("Italic"))) {
    patchy::test::skip("no Regular+Bold-only Century Gothic family on this machine");
  }

  patchy::Document document(360, 200, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(360, 200, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  patchy::Layer layer(document.allocate_layer_id(), "Gothic",
                      solid_pixels(240, 80, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
  layer.set_bounds(patchy::Rect{40, 40, 240, 80});
  layer.metadata()[patchy::kLayerMetadataText] = "Jumble";
  layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
  layer.metadata()[patchy::kLayerMetadataTextFont] = family.toStdString();
  layer.metadata()[patchy::kLayerMetadataTextSize] = "32";
  layer.metadata()[patchy::kLayerMetadataTextColor] = "#202020";
  layer.metadata()[patchy::kLayerMetadataTextRuns] = "v1\n0\t6\t32\t0\t0\t#202020\tCentury%20Gothic";
  const auto layer_id = document.add_layer(std::move(layer)).id();

  patchy::ui::MainWindow window;
  show_window(window);
  window.add_document_session(std::move(document), QStringLiteral("Faux Fallback"));
  auto* canvas = require_canvas(window);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::document(window).set_active_layer(layer_id);
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  const auto hit = canvas->widget_position_for_document_point(QPoint(60, 60));
  send_mouse(*canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  process_events_for(250);
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }

  // The picker offers only what the family really has.
  auto* style_combo = window.findChild<QComboBox*>(QStringLiteral("textStyleCombo"));
  CHECK(style_combo != nullptr);
  if (style_combo != nullptr) {
    CHECK(style_combo->findData(QStringLiteral("Bold")) > 0);
    CHECK(style_combo->findData(QStringLiteral("Italic")) < 0);
  }

  const auto first_format = [&editor] {
    for (auto block = editor->document()->begin(); block.isValid(); block = block.next()) {
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        if (it.fragment().isValid() && it.fragment().length() > 0) {
          return it.fragment().charFormat();
        }
      }
    }
    return QTextCharFormat{};
  };

  // Italic: no real face, so the flag stays off and faux italic goes on.
  QTest::keyClick(editor, Qt::Key_I, Qt::ControlModifier);
  QApplication::processEvents();
  process_events_for(200);
  CHECK(!first_format().font().italic());
  CHECK(first_format().property(patchy::ui::kTextFauxItalicFormatProperty).toBool());

  // Bold: the family HAS this one, so it selects the real face and leaves faux bold alone -- even
  // with faux italic already on, because the two axes are asked separately.
  QTest::keyClick(editor, Qt::Key_B, Qt::ControlModifier);
  QApplication::processEvents();
  process_events_for(200);
  CHECK(first_format().font().bold());
  CHECK(!first_format().property(patchy::ui::kTextFauxBoldFormatProperty).toBool());
  CHECK(style_combo == nullptr || style_combo->currentData().toString() == QStringLiteral("Bold"));

  // A second Ctrl+I clears the synthetic slant rather than leaving it stuck on (the old button
  // path read only font().italic() and could never turn faux back off).
  QTest::keyClick(editor, Qt::Key_I, Qt::ControlModifier);
  QApplication::processEvents();
  process_events_for(200);
  CHECK(!first_format().property(patchy::ui::kTextFauxItalicFormatProperty).toBool());
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);
}

}  // namespace

std::vector<patchy::test::TestCase> psd_text_import_tests() {
  return {
      {"ui_imported_psd_text_uses_photoshop_frame_after_commit",
       ui_imported_psd_text_uses_photoshop_frame_after_commit},
      {"ui_psd_point_text_edit_origin_stays_at_glyph_top_after_transform",
       ui_psd_point_text_edit_origin_stays_at_glyph_top_after_transform},
      {"ui_text_transform_rerender_rounds_anchor_like_photoshop",
       ui_text_transform_rerender_rounds_anchor_like_photoshop},
      {"ui_box_text_edit_keeps_fractional_anchor", ui_box_text_edit_keeps_fractional_anchor},
      {"ui_text_commit_records_photoshop_baseline_metrics_and_round_trips_psd",
       ui_text_commit_records_photoshop_baseline_metrics_and_round_trips_psd},
      {"ui_reopened_old_convention_point_text_migrates_to_baseline_anchor",
       ui_reopened_old_convention_point_text_migrates_to_baseline_anchor},
      {"ui_raster_less_psd_type_layer_lays_out_at_the_photoshop_anchor_if_available",
       ui_raster_less_psd_type_layer_lays_out_at_the_photoshop_anchor_if_available},
      {"ui_raster_less_imported_point_text_pins_baseline_and_justification",
       ui_raster_less_imported_point_text_pins_baseline_and_justification},
      {"ui_psd_point_text_edit_origin_survives_scale_transform_if_available",
       ui_psd_point_text_edit_origin_survives_scale_transform_if_available},
      {"ui_psd_point_text_transform_scales_crisply", ui_psd_point_text_transform_scales_crisply},
      {"ui_psd_point_text_installed_font_scales_and_edits_crisply",
       ui_psd_point_text_installed_font_scales_and_edits_crisply},
      {"ui_imported_psd_text_preview_preserves_paragraph_layout",
       ui_imported_psd_text_preview_preserves_paragraph_layout},
      {"ui_imported_psd_box_text_preview_uses_visual_bounds_after_edit",
       ui_imported_psd_box_text_preview_uses_visual_bounds_after_edit},
      {"ui_imported_psd_box_text_preview_preserves_descender_bleed_after_edit",
       ui_imported_psd_box_text_preview_preserves_descender_bleed_after_edit},
      {"ui_imported_psd_box_text_reedit_after_commit_preserves_descender_bleed",
       ui_imported_psd_box_text_reedit_after_commit_preserves_descender_bleed},
      {"ui_imported_psd_box_text_line_clip_renders_full_visible_line_after_edit",
       ui_imported_psd_box_text_line_clip_renders_full_visible_line_after_edit},
      {"ui_imported_psd_box_text_line_clip_hides_overflow_after_edit",
       ui_imported_psd_box_text_line_clip_hides_overflow_after_edit},
      {"ui_cdi_a4_title_text_import_edit_visual_bounds_if_available",
       ui_cdi_a4_title_text_import_edit_visual_bounds_if_available},
      {"ui_imported_psd_box_text_follows_markers_after_edit_if_available",
       ui_imported_psd_box_text_follows_markers_after_edit_if_available},
      {"ui_box_text_metric_scale_narrows_the_drawn_glyphs",
       ui_box_text_metric_scale_narrows_the_drawn_glyphs},
      {"ui_text_line_bands_keep_connected_punctuation_at_all_depths",
       ui_text_line_bands_keep_connected_punctuation_at_all_depths},
      {"ui_arduboy_psd_text_update_preserves_line_breaks_if_available",
       ui_arduboy_psd_text_update_preserves_line_breaks_if_available},
      {"ui_tips_psd_speed_mode_line_clip_if_available",
       ui_tips_psd_speed_mode_line_clip_if_available},
      {"ui_horror_virtualboy_caret_tracks_zoom_if_available",
       ui_horror_virtualboy_caret_tracks_zoom_if_available},
      {"ui_imported_psd_raster_point_text_renders_live_when_font_available_if_available",
       ui_imported_psd_raster_point_text_renders_live_when_font_available_if_available},
      {"ui_imported_psd_raster_preview_keeps_layer_fx_on_entry",
       ui_imported_psd_raster_preview_keeps_layer_fx_on_entry},
      {"ui_imported_psd_point_text_reedit_uses_auto_width",
       ui_imported_psd_point_text_reedit_uses_auto_width},
      {"ui_imported_psd_point_text_baseline_origin_converts_in_place",
       ui_imported_psd_point_text_baseline_origin_converts_in_place},
      {"ui_imported_psd_mirrored_point_text_uses_local_bounds",
       ui_imported_psd_mirrored_point_text_uses_local_bounds},
      {"ui_imported_psd_raster_preview_warns_before_missing_font_substitution",
       ui_imported_psd_raster_preview_warns_before_missing_font_substitution},
      {"ui_text_layer_font_without_glyph_coverage_counts_as_missing",
       ui_text_layer_font_without_glyph_coverage_counts_as_missing},
      {"ui_editing_past_the_missing_font_warning_substitutes_the_font",
       ui_editing_past_the_missing_font_warning_substitutes_the_font},
      {"ui_imported_gdi_family_edits_without_the_missing_font_prompt",
       ui_imported_gdi_family_edits_without_the_missing_font_prompt},
      {"ui_font_picker_applies_a_pick_the_control_already_shows",
       ui_font_picker_applies_a_pick_the_control_already_shows},
      {"ui_text_options_apply_to_the_whole_layer_without_a_selection",
       ui_text_options_apply_to_the_whole_layer_without_a_selection},
      {"ui_text_style_picker_selects_a_face_the_flags_cannot_name",
       ui_text_style_picker_selects_a_face_the_flags_cannot_name},
      {"ui_text_style_combo_lists_real_faces_in_photoshop_order",
       ui_text_style_combo_lists_real_faces_in_photoshop_order},
      {"ui_text_style_order_follows_photoshop_blocks", ui_text_style_order_follows_photoshop_blocks},
      {"ui_picking_bold_in_style_combo_stays_flag_expressible",
       ui_picking_bold_in_style_combo_stays_flag_expressible},
      {"ui_faux_italic_shears_the_rendered_glyphs", ui_faux_italic_shears_the_rendered_glyphs},
      {"ui_faux_bold_widening_matches_photoshop_captures", ui_faux_bold_widening_matches_photoshop_captures},
      {"ui_faux_italic_on_a_selection_slants_only_the_selected_characters",
       ui_faux_italic_on_a_selection_slants_only_the_selected_characters},
      {"ui_bold_italic_fall_back_to_faux_when_the_family_lacks_the_face",
       ui_bold_italic_fall_back_to_faux_when_the_family_lacks_the_face},
      {"ui_psd_dynamic_text_edit_keeps_line_sizes_and_says_so",
       ui_psd_dynamic_text_edit_keeps_line_sizes_and_says_so},
      {"ui_psd_dynamic_text_no_shape_mark_is_ordinary_text", ui_psd_dynamic_text_no_shape_mark_is_ordinary_text},
      {"ui_psd_dynamic_text_stays_dynamic_through_a_transform",
       ui_psd_dynamic_text_stays_dynamic_through_a_transform},
      // Last in the group: registers the Bookman family, and a new family registration moves the
      // missing-font fallback other tests' pinned rasters depend on (see docs/testing.md).
      {"ui_bold_italic_pick_works_on_sub_bold_weight_family",
       ui_bold_italic_pick_works_on_sub_bold_weight_family},
  };
}
