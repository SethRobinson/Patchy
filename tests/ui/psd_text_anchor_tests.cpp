// Where a transformed point text layer's anchor goes in a saved PSD. Photoshop starts its own
// layout from the TySh translation: the first baseline at the first line's justification point. A
// layer saved with another point there looks right until its text is edited in Photoshop, then
// jumps (docs/text-render-calibration-patchy-authored.md).

#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/layer_render_utils.hpp"
#include "psd/psd_document_io.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QTextEdit>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;

constexpr double kTextSize = 40.0;

struct AnchorCase {
  const char* label;
  const char* text;
  const char* align_button;  // the options bar button's object name, or null for left-aligned text
  double size;
  double scale_x;
  double scale_y;
  double rotation;
  bool edit_after;  // edit the transformed text once more before saving
};

double metadata_number(const patchy::Layer& layer, const char* key, double fallback) {
  const auto found = layer.metadata().find(key);
  return found == layer.metadata().end() ? fallback : std::strtod(found->second.c_str(), nullptr);
}

std::optional<QTransform> stored_transform(const patchy::Layer& layer) {
  const auto found = layer.metadata().find(patchy::kLayerMetadataTextTransform);
  if (found == layer.metadata().end()) {
    return std::nullopt;
  }
  const auto parsed = patchy::parse_layer_affine_transform(found->second);
  if (!parsed.has_value()) {
    return std::nullopt;
  }
  const auto& t = *parsed;
  return QTransform(t[0], t[1], t[2], t[3], t[4], t[5]);
}

std::optional<QRectF> ink_rect(const patchy::Layer& layer) {
  const auto ink = patchy::visible_alpha_local_bounds(layer.pixels());
  if (!ink.has_value()) {
    return std::nullopt;
  }
  return QRectF(layer.bounds().x + ink->x, layer.bounds().y + ink->y, ink->width, ink->height);
}

void finish_text_session(patchy::ui::MainWindow& window) {
  require_action_by_text(window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  process_events_for(150);
}

void free_transform(patchy::ui::MainWindow& window, patchy::ui::CanvasWidget& canvas, const AnchorCase& wanted) {
  require_action(window, "editFreeTransformAction")->trigger();
  QApplication::processEvents();
  CHECK(canvas.free_transform_active());
  auto* scale_x = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleXSpin"));
  auto* scale_y = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformScaleYSpin"));
  auto* rotation = window.findChild<QDoubleSpinBox*>(QStringLiteral("freeTransformRotationSpin"));
  auto* link = window.findChild<QPushButton*>(QStringLiteral("freeTransformLinkScaleButton"));
  auto* apply = window.findChild<QPushButton*>(QStringLiteral("freeTransformApplyButton"));
  CHECK(scale_x != nullptr && scale_y != nullptr && rotation != nullptr && apply != nullptr);
  if (scale_x == nullptr || scale_y == nullptr || rotation == nullptr || apply == nullptr) {
    return;
  }
  if (link != nullptr && link->isChecked()) {
    link->setChecked(false);
  }
  scale_x->setValue(wanted.scale_x);
  scale_y->setValue(wanted.scale_y);
  rotation->setValue(wanted.rotation);
  QApplication::processEvents();
  apply->click();
  QApplication::processEvents();
  process_events_for(100);
  CHECK(!canvas.free_transform_active());
}

// Types the text, transforms it with Free Transform, saves, reopens and saves again.
void check_saved_anchor(patchy::ui::MainWindow& window, const AnchorCase& wanted) {
  patchy::Document document(900, 700, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Background", solid_pixels(900, 700, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  // 72 ppi, so a point is a pixel.
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  window.add_document_session(std::move(document), QString::fromUtf8(wanted.label));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(1.0);
  canvas->set_primary_color(QColor(0, 0, 0));
  QApplication::processEvents();
  require_action_by_text(window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  auto* size_spin = window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
  CHECK(size_spin != nullptr);
  if (size_spin == nullptr) {
    return;
  }
  size_spin->setValue(wanted.size);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::add_text_at(window, QPoint(330, 300));
  QApplication::processEvents();
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  editor->setPlainText(QString::fromUtf8(wanted.text));
  if (wanted.align_button != nullptr) {
    auto* align = window.findChild<QPushButton*>(QString::fromLatin1(wanted.align_button));
    CHECK(align != nullptr);
    if (align != nullptr) {
      align->click();
    }
  }
  QApplication::processEvents();
  finish_text_session(window);

  auto& live = patchy::ui::MainWindowTestAccess::document(window);
  const auto id = live.active_layer_id();
  CHECK(id.has_value());
  if (!id.has_value()) {
    return;
  }
  free_transform(window, *canvas, wanted);
  if (wanted.edit_after) {
    const auto ink = ink_rect(*std::as_const(live).find_layer(*id));
    CHECK(ink.has_value());
    if (!ink.has_value()) {
      return;
    }
    require_action_by_text(window, QStringLiteral("Type"))->trigger();
    const auto hit = canvas->widget_position_for_document_point(ink->center().toPoint());
    send_mouse(*canvas, QEvent::MouseButtonPress, hit, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*canvas, QEvent::MouseButtonRelease, hit, Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    process_events_for(150);
    editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return;
    }
    editor->selectAll();
    editor->insertPlainText(QStringLiteral("LEH"));
    QApplication::processEvents();
    finish_text_session(window);
  }

  const auto* layer = std::as_const(live).find_layer(*id);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  const auto transform = stored_transform(*layer);
  const auto ink = ink_rect(*layer);
  CHECK(transform.has_value() && ink.has_value());
  if (!transform.has_value() || !ink.has_value()) {
    return;
  }
  const double baseline = metadata_number(*layer, patchy::kLayerMetadataTextFirstBaseline, -1.0);
  CHECK(baseline > 1.0);
  const auto expected =
      transform->map(QPointF(metadata_number(*layer, patchy::kLayerMetadataTextAnchorX, 0.0), baseline));

  const auto bytes = patchy::psd::DocumentIo::write_layered_rgb8(live);
  const auto saved = tysh_transforms_in_psd(bytes);
  CHECK(saved.size() == 1U);
  if (saved.size() != 1U) {
    return;
  }
  std::printf("  %s: saved anchor (%.2f, %.2f), first baseline at (%.2f, %.2f), ink x %.0f to %.0f, y %.0f to %.0f\n",
              wanted.label, saved[0][4], saved[0][5], expected.x(), expected.y(), ink->left(), ink->right(), ink->top(),
              ink->bottom());
  std::fflush(stdout);
  CHECK(std::abs(saved[0][4] - expected.x()) < 0.01);
  CHECK(std::abs(saved[0][5] - expected.y()) < 0.01);
  if (wanted.rotation == 0.0 && wanted.text[0] != '.') {
    // The same from the pixels alone: these capitals stand on the baseline (a flipped layer's
    // hang from it), and the anchor is at the line's left edge, middle or right edge.
    const double row = wanted.scale_y > 0.0 ? ink->bottom() : ink->top();
    CHECK(std::abs(saved[0][5] - row) <= 1.5);
    const std::string align = wanted.align_button == nullptr ? "" : wanted.align_button;
    const double column = align == "textAlignCenterButton"  ? ink->center().x()
                          : align == "textAlignRightButton" ? ink->right()
                                                            : ink->left();
    CHECK(std::abs(saved[0][4] - column) <= 0.15 * kTextSize * std::abs(wanted.scale_x) / 100.0);
  }

  // The reopened layer is on its baseline already: another save leaves the anchor there.
  auto reopened = patchy::psd::DocumentIo::read(bytes);
  patchy::ui::MainWindowTestAccess::record_text_layout_metrics_for_reopened_text(window, reopened);
  const auto saved_again = tysh_transforms_in_psd(patchy::psd::DocumentIo::write_layered_rgb8(reopened));
  CHECK(saved_again.size() == 1U);
  if (saved_again.size() == 1U) {
    for (std::size_t index = 0; index < saved[0].size(); ++index) {
      CHECK(std::abs(saved_again[0][index] - saved[0][index]) < 1e-6);
    }
  }
}

void ui_scaled_point_text_saves_its_anchor_on_the_baseline() {
  patchy::ui::MainWindow window;
  show_window(window);
  check_saved_anchor(window, {"uniform", "HEL", nullptr, kTextSize, 150.0, 150.0, 0.0, false});
  check_saved_anchor(window, {"wider than tall", "HEL", nullptr, kTextSize, 200.0, 150.0, 0.0, false});
  check_saved_anchor(window, {"smaller", "HEL", nullptr, kTextSize, 60.0, 60.0, 0.0, false});
  check_saved_anchor(window, {"centered", "HEL", "textAlignCenterButton", kTextSize, 150.0, 150.0, 0.0, false});
  check_saved_anchor(window, {"right aligned", "HEL", "textAlignRightButton", kTextSize, 150.0, 120.0, 0.0, false});
  check_saved_anchor(window, {"scaled then edited", "HEL", nullptr, kTextSize, 150.0, 130.0, 0.0, true});
  // Ink within a pixel or two of the baseline: a reopened layer must not count as unanchored.
  check_saved_anchor(window, {"small dots", "...", nullptr, 8.0, 150.0, 150.0, 0.0, false});
}

void ui_turned_or_flipped_point_text_saves_its_anchor_on_the_baseline() {
  patchy::ui::MainWindow window;
  show_window(window);
  check_saved_anchor(window, {"turned", "HEL", nullptr, kTextSize, 100.0, 100.0, 30.0, false});
  check_saved_anchor(window, {"scaled and turned", "HEL", nullptr, kTextSize, 180.0, 150.0, -20.0, false});
  check_saved_anchor(window, {"centered and turned", "HEL", "textAlignCenterButton", kTextSize, 150.0, 150.0, 15.0,
                              false});
  check_saved_anchor(window, {"turned a quarter", "HEL", nullptr, kTextSize, 100.0, 100.0, 90.0, false});
  check_saved_anchor(window, {"turned then edited", "HEL", nullptr, kTextSize, 100.0, 100.0, 30.0, true});
  check_saved_anchor(window, {"flipped", "HEL", nullptr, kTextSize, 100.0, -100.0, 0.0, false});
}

}  // namespace

std::vector<patchy::test::TestCase> psd_text_anchor_tests() {
  return {
      {"ui_scaled_point_text_saves_its_anchor_on_the_baseline",
       ui_scaled_point_text_saves_its_anchor_on_the_baseline},
      {"ui_turned_or_flipped_point_text_saves_its_anchor_on_the_baseline",
       ui_turned_or_flipped_point_text_saves_its_anchor_on_the_baseline},
  };
}
