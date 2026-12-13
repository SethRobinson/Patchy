// The fast selection-mask paths against their reference twins (GitHub issue 801 follow-up;
// src/ui/selection_mask_ops.hpp, docs/selection-tools-regions.md "Large selections"). A
// selection commit, Quick Mask and the mask overlays may only get faster: every byte of the
// mask, every rectangle of the regions (and so every loop of the outline) and every pixel of
// the overlay must equal what the per-pixel walks produced. The unit tests compare the twins
// on random and edge-case masks; the canvas tests run the same edits on two windows, one on
// the fast paths and one on the reference paths, and compare after every step and through
// Undo and Redo.
#include "core/document_depth.hpp"
#include "core/floating_selection.hpp"
#include "core/layer.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/main_window.hpp"
#include "ui/selection_mask_ops.hpp"
#include "ui/selection_outline.hpp"
#include "ui/transform_resample_testing.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QAction>
#include <QApplication>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QRectF>
#include <QRegion>
#include <QTransform>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

using namespace patchy::test::ui;

namespace {

using patchy::ui::CanvasWidget;
using patchy::ui::MainWindowTestAccess;
using patchy::ui::SelectionMaskBase;
using SelectionMode = patchy::ui::SelectionMode;

struct Random {
  std::uint64_t state;
  std::uint64_t next() {
    state += 0x9E3779B97F4A7C15ULL;
    auto z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
  }
  int below(int limit) { return static_cast<int>(next() % static_cast<std::uint64_t>(std::max(1, limit))); }
};

// A gray8 image of runs: long stretches of 0 and 255 (what the word steps skip), short soft
// ramps, and single odd values, so runs start, end and change value at every byte offset.
QImage random_mask(Random& random, int width, int height, int style) {
  QImage mask(width, height, QImage::Format_Grayscale8);
  mask.fill(style == 3 ? 255 : 0);
  if (style == 0 || style == 3) {
    return mask;  // nothing selected, or everything
  }
  for (int y = 0; y < height; ++y) {
    auto* row = mask.scanLine(y);
    int x = 0;
    while (x < width) {
      const int length = 1 + random.below(style == 1 ? 40 : 6);
      const auto kind = random.below(6);
      const std::uint8_t value = kind == 0   ? 0
                                 : kind == 1 ? 255
                                 : kind == 2 ? 1
                                 : kind == 3 ? 127
                                 : kind == 4 ? 128
                                             : static_cast<std::uint8_t>(random.below(256));
      for (int index = 0; index < length && x < width; ++index, ++x) {
        row[x] = style == 4 ? (value >= 128 ? 255 : 0) : value;  // style 4: hard values only
      }
    }
  }
  return mask;
}

bool same_rects(const QRegion& a, const QRegion& b) {
  return a.rectCount() == b.rectCount() && std::equal(a.begin(), a.end(), b.begin(), b.end());
}

bool same_bytes(const QImage& a, const QImage& b) {
  if (a.isNull() || b.isNull()) {
    return a.isNull() == b.isNull();
  }
  if (a.size() != b.size() || a.format() != b.format()) {
    return false;
  }
  const auto row_bytes = static_cast<std::size_t>(a.width()) * static_cast<std::size_t>(a.depth() / 8);
  for (int y = 0; y < a.height(); ++y) {
    if (std::memcmp(a.constScanLine(y), b.constScanLine(y), row_bytes) != 0) {
      return false;
    }
  }
  return true;
}

void ui_selection_mask_spans_match_reference() {
  Random random{0x801A11CE5ULL};
  int compared = 0;
  for (int round = 0; round < 500; ++round) {
    // Every width around the eight-byte step, then anything up to a few steps wide.
    const int width = round < 34 ? round + 1 : 1 + random.below(90);
    const int height = 1 + random.below(9);
    const auto mask = random_mask(random, width, height, round % 5);
    const QRect bounds(random.below(50) - 10, random.below(50) - 10, width, height);
    for (const std::uint8_t minimum : {std::uint8_t{1}, std::uint8_t{128}, std::uint8_t{2}, std::uint8_t{64},
                                       std::uint8_t{200}, std::uint8_t{255}, std::uint8_t{0}}) {
      const auto fast = patchy::ui::region_from_alpha_mask(mask, bounds, minimum);
      const auto reference = patchy::ui::region_from_alpha_mask_reference(mask, bounds, minimum);
      CHECK(same_rects(fast, reference));
      CHECK(fast == reference);
      ++compared;
    }
    CHECK(patchy::ui::mask_has_partial_alpha(mask) == patchy::ui::mask_has_partial_alpha_reference(mask));
  }
  CHECK(compared == 3500);

  // One partly selected pixel at every position of a wide row is found, and only then.
  for (int position = 0; position < 37; ++position) {
    for (const std::uint8_t value : {std::uint8_t{1}, std::uint8_t{128}, std::uint8_t{254}, std::uint8_t{0},
                                     std::uint8_t{255}}) {
      QImage row(37, 1, QImage::Format_Grayscale8);
      row.fill(position % 2 == 0 ? 0 : 255);
      row.scanLine(0)[position] = value;
      const bool partial = value != 0 && value != 255;
      CHECK(patchy::ui::mask_has_partial_alpha(row) == partial);
      CHECK(patchy::ui::mask_has_partial_alpha_reference(row) == partial);
    }
  }

  // What is not a mask of the bounds gives no region, from both.
  QImage gray(9, 3, QImage::Format_Grayscale8);
  gray.fill(255);
  QImage color(9, 3, QImage::Format_ARGB32);
  color.fill(Qt::white);
  for (const auto& [mask, bounds] : {std::pair{QImage(), QRect(0, 0, 9, 3)}, std::pair{gray, QRect(0, 0, 8, 3)},
                                     std::pair{gray, QRect()}, std::pair{color, QRect(0, 0, 9, 3)}}) {
    CHECK(patchy::ui::region_from_alpha_mask(mask, bounds).isEmpty());
    CHECK(patchy::ui::region_from_alpha_mask_reference(mask, bounds).isEmpty());
  }
  CHECK(!patchy::ui::mask_has_partial_alpha(QImage()));
  CHECK(!patchy::ui::mask_has_partial_alpha(color));
  // A full mask is one span per row, in row order.
  const auto full = patchy::ui::region_from_alpha_mask(gray, QRect(4, 5, 9, 3));
  CHECK(full.rectCount() == 3);
  CHECK(*full.begin() == QRect(4, 5, 9, 1));
}

void ui_selection_mask_combine_matches_reference() {
  Random random{0xC0B1AE5ULL};
  int compared = 0;
  for (int round = 0; round < 600; ++round) {
    const int canvas_width = 20 + random.below(70);
    const int canvas_height = 12 + random.below(40);
    const QRect canvas(0, 0, canvas_width, canvas_height);
    const auto random_rect = [&]() {
      const int width = 1 + random.below(canvas_width);
      const int height = 1 + random.below(canvas_height);
      // Some rects hang over a canvas edge; the callers clip the combined bounds to the canvas.
      return QRect(random.below(canvas_width + 8) - 4, random.below(canvas_height + 8) - 4, width, height)
          .intersected(canvas.adjusted(-3, -3, 3, 3));
    };

    const bool hard_base = round % 3 == 0;
    QRegion base_region;
    QImage base_alpha;
    QRect base_bounds;
    if (hard_base) {
      const int rects = 1 + random.below(5);
      for (int index = 0; index < rects; ++index) {
        base_region += random_rect().intersected(canvas);
      }
      if (round % 12 == 0) {
        base_region -= random_rect();  // a hole or a notch
      }
      if (base_region.isEmpty()) {
        base_region = QRegion(QRect(1, 1, 3, 2));
      }
    } else {
      base_bounds = random_rect().intersected(canvas);
      if (base_bounds.isEmpty()) {
        base_bounds = QRect(0, 0, 5, 4);
      }
      base_alpha = random_mask(random, base_bounds.width(), base_bounds.height(), 1 + round % 4);
    }
    auto candidate_bounds = random_rect();
    if (candidate_bounds.isEmpty()) {
      candidate_bounds = QRect(2, 2, 4, 3);
    }
    QImage candidate = random_mask(random, candidate_bounds.width(), candidate_bounds.height(), 1 + (round / 3) % 4);
    if (round % 25 == 7) {
      // A candidate image smaller than its bounds: the rest of the bounds reads as 0.
      candidate = candidate.copy(0, 0, std::max(1, candidate.width() - 2), std::max(1, candidate.height() - 1));
    }
    auto bounds = candidate_bounds.united(hard_base ? base_region.boundingRect() : base_bounds).intersected(canvas);
    if (bounds.isEmpty()) {
      continue;
    }
    const SelectionMaskBase base{base_region, base_alpha, base_bounds};
    for (const auto operation :
         {SelectionMode::Add, SelectionMode::Subtract, SelectionMode::Intersect, SelectionMode::Replace}) {
      const auto fast = patchy::ui::combine_selection_alpha(base, candidate, candidate_bounds, bounds, operation);
      const auto reference =
          patchy::ui::combine_selection_alpha_reference(base, candidate, candidate_bounds, bounds, operation);
      CHECK(!fast.isNull());
      CHECK(same_bytes(fast, reference));
      // And so the regions and the partial-alpha answer derived from them.
      CHECK(same_rects(patchy::ui::region_from_alpha_mask(fast, bounds),
                       patchy::ui::region_from_alpha_mask_reference(reference, bounds)));
      CHECK(same_rects(patchy::ui::region_from_alpha_mask(fast, bounds, 128U),
                       patchy::ui::region_from_alpha_mask_reference(reference, bounds, 128U)));
      ++compared;
    }
  }
  CHECK(compared > 2000);

  // The arithmetic itself, on a soft base: Add keeps the larger value, Subtract scales the
  // base by what the candidate left, Intersect keeps the smaller, and pixels the candidate
  // does not reach keep the base (Add, Subtract) or clear (Intersect).
  QImage base_alpha(6, 1, QImage::Format_Grayscale8);
  const std::uint8_t base_values[6] = {0, 64, 128, 200, 255, 90};
  std::memcpy(base_alpha.scanLine(0), base_values, 6);
  QImage candidate(3, 1, QImage::Format_Grayscale8);
  const std::uint8_t candidate_values[3] = {255, 128, 0};
  std::memcpy(candidate.scanLine(0), candidate_values, 3);
  const QRegion no_region;
  const SelectionMaskBase base{no_region, base_alpha, QRect(10, 4, 6, 1)};
  const QRect bounds(10, 4, 6, 1);
  const auto row = [&](SelectionMode operation) {
    const auto image = patchy::ui::combine_selection_alpha(base, candidate, QRect(12, 4, 3, 1), bounds, operation);
    return std::vector<int>(image.constScanLine(0), image.constScanLine(0) + 6);
  };
  CHECK((row(SelectionMode::Add) == std::vector<int>{0, 64, 255, 200, 255, 90}));
  CHECK((row(SelectionMode::Subtract) == std::vector<int>{0, 64, 0, 200 * 127 / 255, 255, 90}));
  CHECK((row(SelectionMode::Intersect) == std::vector<int>{0, 0, 128, 128, 0, 0}));
  CHECK((row(SelectionMode::Replace) == std::vector<int>{0, 0, 255, 128, 0, 0}));
  // A hard base with no region has nothing to combine with, from both.
  const QImage no_alpha;
  const SelectionMaskBase empty_base{no_region, no_alpha, QRect()};
  CHECK(patchy::ui::combine_selection_alpha(empty_base, candidate, QRect(0, 0, 3, 1), QRect(0, 0, 3, 1),
                                            SelectionMode::Add)
            .isNull());
  CHECK(patchy::ui::combine_selection_alpha_reference(empty_base, candidate, QRect(0, 0, 3, 1), QRect(0, 0, 3, 1),
                                                      SelectionMode::Add)
            .isNull());
}

// Two windows on the same document, one on the fast paths and one on the reference paths.
struct TwinWindows {
  patchy::ui::MainWindow fast_window;
  patchy::ui::MainWindow reference_window;
  CanvasWidget* fast{nullptr};
  CanvasWidget* reference{nullptr};

  TwinWindows(int width, int height, patchy::BitDepth depth = patchy::BitDepth::UInt8) {
    for (auto* window : {&fast_window, &reference_window}) {
      patchy::Document document(width, height, patchy::PixelFormat::rgba8());
      auto pixels = solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(Qt::white));
      fill_pixel_rect(pixels, QRect(width / 4, height / 4, width / 3, height / 3), QColor(40, 90, 200));
      document.add_pixel_layer("Art", std::move(pixels));
      if (depth != patchy::BitDepth::UInt8) {
        patchy::convert_document_depth(document, depth);
      }
      show_window(*window);
      window->add_document_session(std::move(document), QStringLiteral("Twin"));
      QApplication::processEvents();
    }
    fast = require_canvas(fast_window);
    reference = require_canvas(reference_window);
    reference->set_selection_fast_paths_for_testing(false);
  }

  void both(const std::function<void(patchy::ui::MainWindow&, CanvasWidget&)>& step) {
    step(fast_window, *fast);
    step(reference_window, *reference);
    QApplication::processEvents();
  }

  // The whole selection state the two paths could differ in.
  void check_same(const char* what) {
    const bool same_region = same_rects(fast->selected_document_region(), reference->selected_document_region());
    const auto fast_gray = fast->selection_as_grayscale();
    const auto reference_gray = reference->selection_as_grayscale();
    const bool same_mask = fast_gray.width() == reference_gray.width() && fast_gray.height() == reference_gray.height() &&
                           std::equal(std::as_const(fast_gray).data().begin(), std::as_const(fast_gray).data().end(),
                                      std::as_const(reference_gray).data().begin(),
                                      std::as_const(reference_gray).data().end());
    const bool same_flags = fast->has_selection() == reference->has_selection() &&
                            fast->selection_has_partial_alpha() == reference->selection_has_partial_alpha() &&
                            fast->selected_document_rect() == reference->selected_document_rect() &&
                            fast->quick_mask_active() == reference->quick_mask_active();
    // The marching ants trace the region whose rectangles were just compared; trace both
    // anyway, so a difference would show as loops.
    const auto fast_loops = patchy::ui::trace_selection_outlines(fast->selected_document_region());
    const auto reference_loops = patchy::ui::trace_selection_outlines(reference->selected_document_region());
    bool same_loops = fast_loops.size() == reference_loops.size();
    for (std::size_t index = 0; same_loops && index < fast_loops.size(); ++index) {
      same_loops = fast_loops[index].points == reference_loops[index].points &&
                   fast_loops[index].bounds == reference_loops[index].bounds;
    }
    if (!(same_region && same_mask && same_flags && same_loops)) {
      std::printf("  selection differs after %s: region %d mask %d flags %d loops %d\n", what, same_region, same_mask,
                  same_flags, same_loops);
    }
    CHECK(same_region);
    CHECK(same_mask);
    CHECK(same_flags);
    CHECK(same_loops);
  }
};

void stroke(CanvasWidget& canvas, const std::vector<QPoint>& points, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  const auto at = [&canvas](QPoint document_point) { return canvas.widget_position_for_document_point(document_point); };
  send_mouse(canvas, QEvent::MouseButtonPress, at(points.front()), Qt::LeftButton, Qt::LeftButton, modifiers);
  for (std::size_t index = 1; index < points.size(); ++index) {
    send_mouse(canvas, QEvent::MouseMove, at(points[index]), Qt::NoButton, Qt::LeftButton, modifiers);
  }
  send_mouse(canvas, QEvent::MouseButtonRelease, at(points.back()), Qt::LeftButton, Qt::NoButton, modifiers);
}

QImage blob_mask(QSize size, bool antialias, int seed) {
  QImage mask(size, QImage::Format_Grayscale8);
  mask.fill(0);
  QPainter painter(&mask);
  painter.setRenderHint(QPainter::Antialiasing, antialias);
  painter.setPen(Qt::NoPen);
  painter.setBrush(Qt::white);
  painter.drawEllipse(QRectF(size.width() * 0.1, size.height() * 0.15, size.width() * 0.5, size.height() * 0.6));
  painter.drawEllipse(QRectF(size.width() * 0.62 + seed, size.height() * 0.1, size.width() * 0.3, size.height() * 0.3));
  painter.setBrush(Qt::black);
  painter.drawEllipse(QRectF(size.width() * 0.25, size.height() * 0.35, size.width() * 0.15, size.height() * 0.2));
  painter.end();
  return mask;
}

// The same edits on both windows: every tool path that commits a selection, on soft and on
// hard bases, at the canvas border, down to nothing, and back through Undo and Redo.
void ui_selection_fast_paths_match_reference_on_canvas() {
  for (const bool soft : {true, false}) {
    TwinWindows twins(360, 260);
    int steps = 0;
    const auto run = [&](const char* what, const std::function<void(patchy::ui::MainWindow&, CanvasWidget&)>& step) {
      twins.both(step);
      twins.check_same(what);
      ++steps;
    };
    const auto pick = [](const char* action) {
      return [action](patchy::ui::MainWindow& window, CanvasWidget&) { require_action(window, action)->trigger(); };
    };

    run("base mask", [&](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      canvas.apply_selection_mask(QRect(20, 15, 300, 220), blob_mask(QSize(300, 220), soft, 0), SelectionMode::Replace,
                                  QStringLiteral("Base"));
    });
    CHECK(twins.fast->has_selection());
    CHECK(twins.fast->selection_has_partial_alpha() == soft);

    // Selection Brush: add across the edge, a soft add, an Alt subtract, a dab at the corner.
    twins.both(pick("toolSelectionBrushAction"));
    twins.both([](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      canvas.set_selection_brush_size(31);
      canvas.set_selection_brush_hardness(100);
    });
    run("brush add", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { stroke(canvas, {{150, 60}, {260, 90}, {300, 200}}); });
    twins.both([](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_selection_brush_hardness(20); });
    run("soft brush add", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { stroke(canvas, {{40, 200}, {120, 240}}); });
    run("brush subtract", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{90, 80}, {150, 150}}, Qt::AltModifier);
    });
    run("brush corner dab", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { stroke(canvas, {{0, 0}, {0, 0}}); });
    run("brush far corner", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { stroke(canvas, {{359, 259}, {340, 250}}); });

    // Marquee: Shift adds, Alt subtracts, Shift+Alt intersects; feathered and plain.
    twins.both(pick("toolMarqueeAction"));
    twins.both([&](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_selection_feather_radius(soft ? 6 : 0); });
    run("marquee add", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{250, 140}, {350, 230}}, Qt::ShiftModifier);
    });
    twins.both([](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_selection_feather_radius(0); });
    run("marquee subtract", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{60, 40}, {140, 110}}, Qt::AltModifier);
    });
    run("marquee intersect", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{10, 10}, {330, 250}}, Qt::ShiftModifier | Qt::AltModifier);
    });

    // Lasso and Elliptical Marquee, anti-aliased or not.
    twins.both(pick("toolLassoAction"));
    twins.both([&](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_selection_antialias(soft); });
    run("lasso add", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{180, 20}, {240, 30}, {250, 80}, {200, 100}, {170, 60}}, Qt::ShiftModifier);
    });
    run("lasso subtract", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{100, 120}, {180, 130}, {160, 190}, {110, 180}}, Qt::AltModifier);
    });
    twins.both(pick("toolEllipticalMarqueeAction"));
    run("ellipse add past the edge", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{300, 150}, {359, 259}}, Qt::ShiftModifier);
    });

    // Quick Mask: on, a painted stroke, off; and on and off with nothing painted.
    run("quick mask on", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_quick_mask_active(true); });
    CHECK(same_bytes(twins.fast->mask_display_overlay_for_testing(), twins.reference->mask_display_overlay_for_testing()));
    CHECK(!twins.fast->mask_display_overlay_for_testing().isNull());
    twins.both(pick("toolBrushAction"));
    twins.both([](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      canvas.set_brush_size(40);
      canvas.set_brush_softness(50);
      canvas.set_primary_color(Qt::white);
    });
    run("quick mask paint", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { stroke(canvas, {{30, 30}, {120, 50}}); });
    CHECK(same_bytes(twins.fast->mask_display_overlay_for_testing(), twins.reference->mask_display_overlay_for_testing()));
    run("quick mask off", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_quick_mask_active(false); });
    run("quick mask on again", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_quick_mask_active(true); });
    run("quick mask off again", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_quick_mask_active(false); });

    // Commands that rebuild the whole mask.
    run("inverse", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.invert_selection(); });
    run("feather", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.feather_selection(3.0); });

    // Down to nothing: subtract a mask that covers everything.
    run("subtract everything", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      QImage all(360, 260, QImage::Format_Grayscale8);
      all.fill(255);
      canvas.apply_selection_mask(QRect(0, 0, 360, 260), all, SelectionMode::Subtract, QStringLiteral("Clear"));
    });
    CHECK(!twins.fast->has_selection());
    run("add after nothing", [&](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      canvas.apply_selection_mask(QRect(100, 80, 120, 90), blob_mask(QSize(120, 90), soft, 3), SelectionMode::Add,
                                  QStringLiteral("Again"));
    });
    run("intersect with nothing in common", [&](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      QImage corner(20, 20, QImage::Format_Grayscale8);
      corner.fill(soft ? 180 : 255);
      canvas.apply_selection_mask(QRect(0, 0, 20, 20), corner, SelectionMode::Intersect, QStringLiteral("Corner"));
    });
    CHECK(steps > 20);

    // Undo all the way back and Redo all the way forward, comparing at every stop.
    int undone = 0;
    while (require_action_by_text(twins.fast_window, QStringLiteral("Undo"))->isEnabled() && undone < 80) {
      twins.both([](patchy::ui::MainWindow& window, CanvasWidget&) {
        require_action_by_text(window, QStringLiteral("Undo"))->trigger();
      });
      twins.check_same("undo");
      ++undone;
    }
    CHECK(undone >= 15);
    int redone = 0;
    while (require_action_by_text(twins.fast_window, QStringLiteral("Redo"))->isEnabled() && redone < 80) {
      twins.both([](patchy::ui::MainWindow& window, CanvasWidget&) {
        require_action_by_text(window, QStringLiteral("Redo"))->trigger();
      });
      twins.check_same("redo");
      ++redone;
    }
    CHECK(redone == undone);
  }
}

// The overlays a mask can show, built whole and patched, on a canvas big enough for the
// worker bands: Quick Mask, a layer mask as overlay and as grayscale, and a 16-bit document
// (whose masks are read through the coverage conversion).
void ui_mask_overlay_fast_path_matches_reference() {
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16}) {
    TwinWindows twins(1500, 900, depth);
    const auto same_overlay = [&](const char* what) {
      const auto fast = twins.fast->mask_display_overlay_for_testing();
      const auto reference = twins.reference->mask_display_overlay_for_testing();
      const bool same = !fast.isNull() && same_bytes(fast, reference);
      if (!same) {
        std::printf("  overlay differs: %s\n", what);
      }
      CHECK(same);
    };
    twins.both([](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      canvas.apply_selection_mask(QRect(100, 60, 1200, 760), blob_mask(QSize(1200, 760), true, 9), SelectionMode::Replace,
                                  QStringLiteral("Base"));
      canvas.set_quick_mask_active(true);
    });
    same_overlay("quick mask");
    // The overlay is Quick Mask's red at half strength where nothing is selected, clear
    // where everything is.
    const auto overlay = twins.fast->mask_display_overlay_for_testing();
    CHECK(overlay.size() == QSize(1500, 900));
    // (QImage::pixel returns this format's stored, premultiplied value: red 255 at alpha 128.)
    CHECK(overlay.pixel(5, 5) == qRgba(128, 0, 0, 128));
    CHECK(qAlpha(overlay.pixel(100 + 200, 60 + 300)) == 0);
    twins.both([](patchy::ui::MainWindow& window, CanvasWidget& canvas) {
      require_action(window, "toolBrushAction")->trigger();
      canvas.set_brush_size(120);
      canvas.set_brush_softness(60);
      canvas.set_primary_color(Qt::white);
      stroke(canvas, {{200, 100}, {900, 700}, {1400, 300}});
    });
    same_overlay("quick mask after a stroke");
    twins.both([](patchy::ui::MainWindow&, CanvasWidget& canvas) { canvas.set_quick_mask_active(false); });
    twins.check_same("quick mask off");

    // A layer mask from the selection, shown as overlay and as grayscale.
    twins.both([](patchy::ui::MainWindow& window, CanvasWidget& canvas) {
      require_action(window, "layerAddMaskAction")->trigger();
      QApplication::processEvents();
      canvas.set_mask_display_mode(CanvasWidget::MaskDisplayMode::Overlay);
    });
    CHECK(twins.fast->layer_edit_target() == CanvasWidget::LayerEditTarget::Mask);
    same_overlay("layer mask overlay");
    twins.both([](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      canvas.set_mask_display_mode(CanvasWidget::MaskDisplayMode::Grayscale);
    });
    same_overlay("layer mask grayscale");
    twins.both([](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      canvas.set_primary_color(Qt::black);
      stroke(canvas, {{300, 300}, {700, 500}});
    });
    same_overlay("layer mask grayscale after a stroke");
  }
}

// local-082: a large soft Selection Brush tip (Hardness 25%) and a Move drag of what it
// selected were slow. The faster paths must leave the data as it was: the same strokes on
// both windows (the reference window stamps the capsule pixel by pixel) select the same
// mask, soft and hard, adding and subtracting, and the Move tool's drag of that selection
// commits the layer the one-thread lift and composite make, with the mask shifted by the
// drag and one Undo step back to the bytes before.
void ui_selection_brush_soft_strokes_and_move_match_reference() {
  const auto same_pixels = [](const patchy::PixelBuffer& a, const patchy::PixelBuffer& b) {
    return a.width() == b.width() && a.height() == b.height() && a.format() == b.format() &&
           std::equal(a.data().begin(), a.data().end(), b.data().begin(), b.data().end());
  };
  for (const int hardness : {25, 100}) {
    constexpr int kWidth = 900;
    constexpr int kHeight = 700;
    TwinWindows twins(kWidth, kHeight);
    int steps = 0;
    const auto run = [&](const char* what, const std::function<void(patchy::ui::MainWindow&, CanvasWidget&)>& step) {
      twins.both(step);
      twins.check_same(what);
      ++steps;
    };
    const auto pick = [](const char* action) {
      return [action](patchy::ui::MainWindow& window, CanvasWidget&) { require_action(window, action)->trigger(); };
    };
    const auto tip = [&twins, hardness](int size) {
      twins.both([size, hardness](patchy::ui::MainWindow&, CanvasWidget& canvas) {
        canvas.set_selection_mode(SelectionMode::Add);
        canvas.set_selection_brush_size(size);
        canvas.set_selection_brush_hardness(hardness);
      });
    };
    twins.both(pick("toolSelectionBrushAction"));
    // Slow steps, fast ones, a turn back over painted ground and a last step of one pixel.
    tip(300);
    run("large add", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{300, 280}, {303, 282}, {306, 281}, {420, 300}, {560, 330}, {548, 420}, {330, 400}, {331, 400}});
    });
    CHECK(twins.fast->has_selection());
    CHECK(twins.fast->selection_has_partial_alpha() == (hardness < 100));
    tip(120);
    run("subtract inside", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{430, 340}, {432, 343}, {520, 350}}, Qt::AltModifier);
    });
    tip(180);
    run("add over the cut", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{400, 300}, {470, 380}, {471, 381}});
    });
    run("dab", [](patchy::ui::MainWindow&, CanvasWidget& canvas) { stroke(canvas, {{640, 240}, {640, 240}}); });

    // The Move tool drags the selected pixels.
    const auto layer_of = [](patchy::ui::MainWindow& window) -> const patchy::Layer& {
      const auto& document = std::as_const(MainWindowTestAccess::document(window));
      return *document.find_layer(*document.active_layer_id());
    };
    const auto before_pixels = layer_of(twins.fast_window).pixels();
    const auto before_bounds = layer_of(twins.fast_window).bounds();
    const auto before_mask = twins.fast->selection_as_grayscale();
    const auto before_rect = twins.fast->selected_document_rect().value_or(QRect());
    CHECK(!before_rect.isEmpty());
    twins.both(pick("toolMoveAction"));
    const auto copies_before = patchy::ui::transform_whole_pixel_move_copies_for_testing();
    run("move the selected pixels", [](patchy::ui::MainWindow&, CanvasWidget& canvas) {
      stroke(canvas, {{420, 300}, {412, 306}, {380, 330}, {362, 352}});
    });
    // The drag is a move by whole pixels: each window's commit copied the floating pixels and
    // the selection instead of sampling them.
    CHECK(patchy::ui::transform_whole_pixel_move_copies_for_testing() >= copies_before + 4U);
    const auto after_rect = twins.fast->selected_document_rect().value_or(QRect());
    const QPoint delta = after_rect.topLeft() - before_rect.topLeft();
    CHECK(delta.x() < -20 && delta.y() > 20);
    CHECK(after_rect.size() == before_rect.size());
    // The mask moved with the pixels, value for value.
    const auto after_mask = twins.fast->selection_as_grayscale();
    bool shifted = true;
    for (int y = before_rect.top(); shifted && y <= before_rect.bottom(); ++y) {
      for (int x = before_rect.left(); x <= before_rect.right(); ++x) {
        shifted = shifted && *std::as_const(after_mask).pixel(x + delta.x(), y + delta.y()) ==
                                 *std::as_const(before_mask).pixel(x, y);
      }
    }
    CHECK(shifted);
    // Both windows hold the same layer, and it is the reference lift landed at the offset.
    const auto& moved = layer_of(twins.fast_window);
    CHECK(same_pixels(moved.pixels(), layer_of(twins.reference_window).pixels()));
    CHECK((moved.bounds() == before_bounds));
    const auto lifted = patchy::lift_selected_pixels_reference(before_pixels, before_bounds, before_mask,
                                                               patchy::Rect{0, 0, kWidth, kHeight}, std::nullopt);
    auto landed = lifted.floating_bounds;
    landed.x += delta.x();
    landed.y += delta.y();
    const auto expected = patchy::composite_floating_pixels_reference(lifted.remainder, before_bounds,
                                                                      lifted.floating, landed, before_bounds, false);
    CHECK(same_pixels(moved.pixels(), expected));
    CHECK(!same_pixels(moved.pixels(), before_pixels));

    run("undo of the move", [](patchy::ui::MainWindow& window, CanvasWidget&) { MainWindowTestAccess::undo(window); });
    CHECK(same_pixels(layer_of(twins.fast_window).pixels(), before_pixels));
    CHECK(twins.fast->selected_document_rect().value_or(QRect()) == before_rect);
    CHECK(steps == 6);
  }
}

// local-082: a move by whole pixels copies the source instead of sampling every pixel
// (resample_transformed_rgba8 and resample_transformed_gray8; the Move tool's drag of a large
// selection paid two such resamples at the release). The copy must be what the samplers
// return: every interpolation, moves by whole pixels in the plain and in the session's own
// matrix form, a half-pixel move and a scale that must keep sampling, and an image with
// color under zero alpha, full alpha and partial alpha.
void ui_transform_resample_whole_pixel_move_matches_sampling() {
  using Interpolation = CanvasWidget::TransformInterpolation;
  struct RestoreCopy {
    ~RestoreCopy() { patchy::ui::set_transform_whole_pixel_move_copy_for_testing(true); }
  } restore;
  std::uint64_t state = 0x82ULL;
  const auto next = [&state]() {
    state += 0x9E3779B97F4A7C15ULL;
    auto z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
  };
  constexpr int kWidth = 421;
  constexpr int kHeight = 263;  // over the resamplers' parallel threshold
  QImage image(kWidth, kHeight, QImage::Format_RGBA8888);
  patchy::PixelBuffer plane(kWidth, kHeight, patchy::PixelFormat::gray8());
  for (int y = 0; y < kHeight; ++y) {
    auto* row = image.scanLine(y);
    auto gray = plane.row(y);
    for (int x = 0; x < kWidth; ++x) {
      const auto random = next();
      row[x * 4] = static_cast<uchar>(random);
      row[x * 4 + 1] = static_cast<uchar>(random >> 8U);
      row[x * 4 + 2] = static_cast<uchar>(random >> 16U);
      const auto band = ((x / 13) + (y / 11)) % 3;
      row[x * 4 + 3] = band == 0 ? uchar{0} : band == 1 ? uchar{255} : static_cast<uchar>(random >> 24U);
      gray[static_cast<std::size_t>(x)] =
          band == 0 ? std::uint8_t{0} : band == 1 ? std::uint8_t{255} : static_cast<std::uint8_t>(random >> 32U);
    }
  }
  // The matrix a Free Transform session builds for a box that only moved.
  const auto session_move = [&](double left, double top) {
    const QRectF rect(left, top, kWidth, kHeight);
    QTransform transform;
    transform.translate(rect.center().x(), rect.center().y());
    transform.rotate(0.0);
    transform.scale(rect.width() / kWidth, rect.height() / kHeight);
    transform.translate(-kWidth / 2.0, -kHeight / 2.0);
    return transform;
  };
  struct Case {
    QTransform transform;
    bool whole;
  };
  const Case cases[] = {{QTransform(), true},
                        {QTransform::fromTranslate(37.0, -12.0), true},
                        {QTransform::fromTranslate(-4000.0, 2500.0), true},
                        {session_move(118.0, 45.0), true},
                        {session_move(-73.0, 9.0), true},
                        {QTransform::fromTranslate(5.5, 0.0), false},
                        {QTransform::fromScale(1.0, 1.25), false}};
  int copied_cases = 0;
  for (const auto interpolation : {Interpolation::Automatic, Interpolation::NearestNeighbor, Interpolation::Bilinear,
                                   Interpolation::Bicubic, Interpolation::BicubicSmoother,
                                   Interpolation::BicubicSharper}) {
    const bool copies = interpolation != Interpolation::BicubicSmoother && interpolation != Interpolation::BicubicSharper;
    for (const auto& item : cases) {
      patchy::ui::set_transform_whole_pixel_move_copy_for_testing(true);
      const auto copies_before = patchy::ui::transform_whole_pixel_move_copies_for_testing();
      const auto fast = patchy::ui::resample_transformed_rgba8(image, item.transform, interpolation);
      const auto fast_plane = patchy::ui::resample_transformed_gray8(plane, 0U, item.transform, interpolation);
      const auto copied = patchy::ui::transform_whole_pixel_move_copies_for_testing() - copies_before;
      CHECK(copied == (copies && item.whole ? 2U : 0U));
      copied_cases += copied == 2U ? 1 : 0;
      patchy::ui::set_transform_whole_pixel_move_copy_for_testing(false);
      const auto sampled = patchy::ui::resample_transformed_rgba8(image, item.transform, interpolation);
      const auto sampled_plane = patchy::ui::resample_transformed_gray8(plane, 0U, item.transform, interpolation);
      CHECK(patchy::ui::transform_whole_pixel_move_copies_for_testing() == copies_before + copied);
      CHECK((fast.bounds == sampled.bounds));
      CHECK(fast.image.format() == sampled.image.format());
      CHECK(same_bytes(fast.image, sampled.image));
      CHECK((fast_plane.bounds == sampled_plane.bounds));
      const auto fast_bytes = std::as_const(fast_plane.pixels).data();
      const auto sampled_bytes = std::as_const(sampled_plane.pixels).data();
      CHECK(std::equal(fast_bytes.begin(), fast_bytes.end(), sampled_bytes.begin(), sampled_bytes.end()));
    }
  }
  CHECK(copied_cases == 4 * 5);
}

}  // namespace

std::vector<patchy::test::TestCase> selection_mask_ops_ui_tests() {
  return {
      {"ui_selection_mask_spans_match_reference", ui_selection_mask_spans_match_reference},
      {"ui_selection_mask_combine_matches_reference", ui_selection_mask_combine_matches_reference},
      {"ui_selection_fast_paths_match_reference_on_canvas", ui_selection_fast_paths_match_reference_on_canvas},
      {"ui_selection_brush_soft_strokes_and_move_match_reference",
       ui_selection_brush_soft_strokes_and_move_match_reference},
      {"ui_transform_resample_whole_pixel_move_matches_sampling",
       ui_transform_resample_whole_pixel_move_matches_sampling},
      {"ui_mask_overlay_fast_path_matches_reference", ui_mask_overlay_fast_path_matches_reference},
  };
}
