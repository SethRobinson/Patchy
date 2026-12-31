// The on-canvas text edit session: the layer transform it carries through entry and commit
// (GitHub issue 373), the caret against the drawn line (384), the text box outline (385, 371),
// the options-bar size round trip (371), a held Enter and the wheel over the box (413), Esc
// on the untouched placeholder (415), the Size scrub with its move coalescing (700), the
// box following a zoom-out mid-edit (707), the session staying off the rulers and the
// scroll bars (795), and Undo, Redo and a scroll bar drag inside a session (806). The
// reporter's sample is a local fixture
// (local-test-fixtures/psd/text-rotate-issue373.psd); the committed-fixture tests build the
// same shapes from photoshop-text-box-auto-leading.psd so they run everywhere.
#include "core/layer_metadata.hpp"
#include "psd/psd_document_io.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/main_window.hpp"
#include "ui/main_window_shared.hpp"
#include "local_psd_fixtures.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"
#include <QAction>
#include <QApplication>
#include <QCursor>
#include <QDoubleSpinBox>
#include <QFont>
#include <QFontComboBox>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPolygonF>
#include <QPushButton>
#include <QRegion>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSpinBox>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QTest>
#include <QWidget>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QToolButton>
#include <QTransform>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace patchy::test::ui;

namespace {

std::optional<patchy::LayerId> find_layer_id(const patchy::Document& document,
                                             const std::function<bool(const patchy::Layer&)>& match) {
  std::optional<patchy::LayerId> found;
  std::function<void(const std::vector<patchy::Layer>&)> walk = [&](const std::vector<patchy::Layer>& layers) {
    for (const auto& layer : layers) {
      if (!found && match(layer)) {
        found = layer.id();
      }
      walk(layer.children());
    }
  };
  walk(document.layers());
  return found;
}

std::optional<patchy::LayerId> find_layer_named(const patchy::Document& document, const std::string& name) {
  return find_layer_id(document, [&](const patchy::Layer& layer) { return layer.name() == name; });
}

// The transform the layer renders through: Patchy's own once it has one, else the import's.
std::optional<patchy::LayerAffineTransform> effective_text_transform(const patchy::Layer& layer) {
  for (const auto* key : {patchy::kLayerMetadataTextTransform, patchy::kLayerMetadataPsdTextTransform}) {
    if (const auto found = layer.metadata().find(key); found != layer.metadata().end()) {
      if (auto parsed = patchy::parse_layer_affine_transform(found->second); parsed.has_value()) {
        return parsed;
      }
    }
  }
  return std::nullopt;
}

std::optional<QRect> document_ink_rect(const patchy::Layer& layer) {
  const auto bounds = alpha_pixel_bounds_in_rows(layer.pixels(), 0, layer.pixels().height());
  if (!bounds.has_value()) {
    return std::nullopt;
  }
  return bounds->translated(layer.bounds().x, layer.bounds().y);
}

QTextEdit* live_editor(patchy::ui::CanvasWidget& canvas) {
  return canvas.findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
}

QTextEdit* open_session(patchy::ui::MainWindow& window, patchy::ui::CanvasWidget& canvas, patchy::LayerId id) {
  accept_missing_psd_text_font_warning_if_present();
  patchy::ui::MainWindowTestAccess::edit_text_layer(window, id);
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(canvas, 1000);
  auto* editor = live_editor(canvas);
  if (editor != nullptr) {
    auto cursor = editor->textCursor();
    cursor.movePosition(QTextCursor::End);
    editor->setTextCursor(cursor);
    QApplication::processEvents();
    (void)wait_for_text_editor_settled(canvas, 1000);
  }
  return editor;
}

// After a zoom or pan: the canvas shows the document again, and an open session has laid out
// for the new view with no live preview queued (handle_canvas_view_changed relayouts at once).
void settle_view(patchy::ui::CanvasWidget& canvas) {
  process_events_for(5);
  (void)process_events_until(
      [&canvas] {
        const auto* editor = live_editor(canvas);
        return canvas.render_settled() &&
               (editor == nullptr || !editor->property("patchy.textPreviewPending").toBool());
      },
      1000);
}

void commit_session(patchy::ui::CanvasWidget& canvas) {
  if (auto* editor = live_editor(canvas); editor != nullptr) {
    send_key(*editor, Qt::Key_Return, Qt::ControlModifier);
    QApplication::processEvents();
    (void)wait_for_text_editor_closed(canvas, 1000);
  }
}

void print_transform(const char* label, const patchy::Layer& layer) {
  const auto transform = effective_text_transform(layer);
  const auto ink = document_ink_rect(layer);
  std::printf("  [%s] bounds (%d,%d %dx%d)", label, layer.bounds().x, layer.bounds().y, layer.bounds().width,
              layer.bounds().height);
  if (transform.has_value()) {
    std::printf(" transform [%.5f %.5f %.5f %.5f %.3f %.3f]", (*transform)[0], (*transform)[1], (*transform)[2],
                (*transform)[3], (*transform)[4], (*transform)[5]);
  }
  if (ink.has_value()) {
    std::printf(" ink (%d,%d %dx%d)", ink->x(), ink->y(), ink->width(), ink->height());
  }
  std::printf("\n");
}

bool same_transform(const patchy::LayerAffineTransform& a, const patchy::LayerAffineTransform& b,
                    double translation_tolerance) {
  for (int index = 0; index < 4; ++index) {
    if (std::abs(a[index] - b[index]) > 0.0001) {
      return false;
    }
  }
  return std::abs(a[4] - b[4]) <= translation_tolerance && std::abs(a[5] - b[5]) <= translation_tolerance;
}

bool same_rect_within(const QRect& a, const QRect& b, int tolerance) {
  return std::abs(a.left() - b.left()) <= tolerance && std::abs(a.top() - b.top()) <= tolerance &&
         std::abs(a.right() - b.right()) <= tolerance && std::abs(a.bottom() - b.bottom()) <= tolerance;
}

struct SessionWindow {
  patchy::ui::MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};
};

// The caret as drawn, in canvas widget coordinates: the transformed overlay publishes its
// polygon, the flat editor its viewport rect.
QPolygonF caret_canvas_polygon(patchy::ui::CanvasWidget& canvas, QTextEdit& editor) {
  QPolygonF polygon;
  if (editor.property("patchy.transformedPreviewOverlayActive").toBool()) {
    if (auto* overlay = canvas.findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay")); overlay != nullptr) {
      for (const auto& point : overlay->property("patchy.transformedTextCaretPolygon").toList()) {
        polygon << point.toPointF();
      }
    }
    return polygon;
  }
  const auto caret = editor.property("patchy.previewCaretRect").toRect();
  if (caret.isEmpty()) {
    return polygon;
  }
  const auto top_left = editor.viewport()->mapTo(&canvas, caret.topLeft());
  return QPolygonF(QRectF(QPointF(top_left), QSizeF(caret.size())));
}

// The live preview's ink, in canvas widget coordinates.
std::optional<QRect> preview_ink_canvas_rect(SessionWindow& session, QTextEdit& editor) {
  auto& document = patchy::ui::MainWindowTestAccess::document(session.window);
  auto* preview = preview_layer_for_editor(document, editor);
  if (preview == nullptr) {
    return std::nullopt;
  }
  const auto ink = document_ink_rect(*preview);
  if (!ink.has_value()) {
    return std::nullopt;
  }
  const auto top_left = session.canvas->widget_position_for_document_point(ink->topLeft());
  const auto bottom_right = session.canvas->widget_position_for_document_point(ink->bottomRight() + QPoint(1, 1));
  return QRect(top_left, bottom_right - QPoint(1, 1));
}

void print_caret_against_ink(SessionWindow& session, QTextEdit& editor, const char* label) {
  const auto caret = caret_canvas_polygon(*session.canvas, editor).boundingRect();
  const auto ink = preview_ink_canvas_rect(session, editor);
  std::printf("  [%s caret] caret (%.1f,%.1f %.1fx%.1f)", label, caret.x(), caret.y(), caret.width(), caret.height());
  if (ink.has_value()) {
    std::printf(" preview ink (%d,%d %dx%d)", ink->x(), ink->y(), ink->width(), ink->height());
  }
  QFont font(editor.property("patchy.documentTextFamily").toString());
  font.setPixelSize(std::max(1, editor.property("patchy.documentTextSize").toInt()));
  const QFontMetricsF metrics(font);
  std::printf(" font '%s' %dpx ascent %.1f descent %.1f cap %.1f", QFontInfo(font).family().toStdString().c_str(),
              font.pixelSize(), metrics.ascent(), metrics.descent(), metrics.capHeight());
  if (ink.has_value()) {
    // Capitals only: the ink bottom is the baseline (plus round-letter overshoot).
    std::printf(" | caret top %.1f above ink top, bottom %.1f below ink bottom", ink->top() - caret.top(),
                caret.bottom() - (ink->bottom() + 1));
  }
  std::printf("\n");
}

void open_document(SessionWindow& session, patchy::Document document, const QString& title) {
  show_window(session.window);
  session.window.add_document_session(std::move(document), title);
  session.canvas = require_canvas(session.window);
  session.canvas->set_zoom(1.0);
  QApplication::processEvents();
}

// Enter and commit three times (twice without a change, then after typing), checking that the text
// keeps the transform and placement it had: a rotated box once came back unrotated, and the
// next edit restored the rotation at the bounding box corner instead of the box origin.
void check_edit_keeps_transform(SessionWindow& session, patchy::LayerId id, const char* label,
                                bool compare_with_source_ink, bool point_text) {
  auto& document = patchy::ui::MainWindowTestAccess::document(session.window);
  const auto* source = std::as_const(document).find_layer(id);
  CHECK(source != nullptr);
  if (source == nullptr) {
    return;
  }
  print_transform(label, *source);
  const auto original_transform = effective_text_transform(*source);
  const auto original_ink = document_ink_rect(*source);
  CHECK(original_transform.has_value());
  CHECK(original_ink.has_value());
  if (!original_transform.has_value() || !original_ink.has_value()) {
    return;
  }

  auto* editor = open_session(session.window, *session.canvas, id);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  // The session shows the text the way it sits: rotated text edits rotated.
  CHECK(editor->property("patchy.transformedPreviewOverlayActive").toBool());
  commit_session(*session.canvas);
  const auto* first = std::as_const(document).find_layer(id);
  CHECK(first != nullptr);
  if (first == nullptr) {
    return;
  }
  print_transform("after first commit", *first);
  const auto first_transform = effective_text_transform(*first);
  const auto first_ink = document_ink_rect(*first);
  // A box keeps its origin. Point text keeps its rotation and ink, but its first commit moves
  // the stored origin from Photoshop's baseline anchor to Patchy's line top.
  CHECK(first_transform.has_value() &&
        same_transform(*first_transform, *original_transform, point_text ? 1.0e9 : 0.51));
  CHECK(first_ink.has_value());
  if (!first_transform.has_value() || !first_ink.has_value()) {
    return;
  }
  if (compare_with_source_ink) {
    // Patchy's own render of Photoshop's text: the same place within a few pixels. A
    // substituted face (the sample's Adobe Hebrew) runs to another length, so point text
    // compares the corner its line starts from (bottom left: the sample climbs to the right).
    if (point_text) {
      CHECK(std::abs(first_ink->left() - original_ink->left()) <= 6 &&
            std::abs(first_ink->bottom() - original_ink->bottom()) <= 6);
    } else {
      CHECK(same_rect_within(*first_ink, *original_ink, 6));
    }
  }

  editor = open_session(session.window, *session.canvas, id);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->property("patchy.transformedPreviewOverlayActive").toBool());
  commit_session(*session.canvas);
  const auto* second = std::as_const(document).find_layer(id);
  CHECK(second != nullptr);
  if (second == nullptr) {
    return;
  }
  print_transform("after second commit", *second);
  const auto second_transform = effective_text_transform(*second);
  const auto second_ink = document_ink_rect(*second);
  CHECK(second_transform.has_value() && same_transform(*second_transform, *first_transform, 0.0001));
  CHECK(second_ink.has_value() && same_rect_within(*second_ink, *first_ink, 0));

  // A real edit: type at the end of the text and commit. The text grows along its own line;
  // the transform does not move.
  editor = open_session(session.window, *session.canvas, id);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  QKeyEvent press(QEvent::KeyPress, Qt::Key_S, Qt::NoModifier, QStringLiteral("s"));
  QApplication::sendEvent(editor, &press);
  QKeyEvent release(QEvent::KeyRelease, Qt::Key_S, Qt::NoModifier, QStringLiteral("s"));
  QApplication::sendEvent(editor, &release);
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*session.canvas, 1000);
  commit_session(*session.canvas);
  const auto* typed = std::as_const(document).find_layer(id);
  CHECK(typed != nullptr);
  if (typed == nullptr) {
    return;
  }
  print_transform("after typing", *typed);
  const auto typed_transform = effective_text_transform(*typed);
  CHECK(typed_transform.has_value() && same_transform(*typed_transform, *first_transform, 0.0001));
  const auto text = typed->metadata().find(patchy::kLayerMetadataText);
  CHECK(text != typed->metadata().end() && !text->second.empty() && text->second.back() == 's');
}

void ui_rotated_psd_box_text_edit_keeps_transform() {
  // photoshop-text-box-auto-leading.psd's paragraph box, turned the way the issue 373 sample
  // is (about -14 degrees) in both the import's transform and Patchy's, as a rotated
  // Photoshop paragraph imports.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  auto document =
      patchy::psd::DocumentIo::read_file(patchy::test::committed_psd_fixture_path("photoshop-text-box-auto-leading.psd"));
  const auto id = find_layer_id(document, [](const patchy::Layer& layer) {
    return patchy::layer_is_text(layer) && layer.metadata().contains(patchy::kLayerMetadataPsdTextBoxBounds);
  });
  CHECK(id.has_value());
  if (!id.has_value()) {
    return;
  }
  auto* layer = document.find_layer(*id);
  QTransform rotated;
  rotated.translate(layer->bounds().x + 20.25, layer->bounds().y + 60.5);
  rotated.rotate(-14.26);
  const auto affine = patchy::serialize_layer_affine_transform(
      patchy::LayerAffineTransform{rotated.m11(), rotated.m12(), rotated.m21(), rotated.m22(), rotated.dx(), rotated.dy()});
  layer->metadata()[patchy::kLayerMetadataTextTransform] = affine;
  layer->metadata()[patchy::kLayerMetadataPsdTextTransform] = affine;

  SessionWindow session;
  open_document(session, std::move(document), QStringLiteral("Rotated PSD Box"));
  check_edit_keeps_transform(session, *id, "rotated box", false, false);
}

// The #684 follow-up on a Photoshop paragraph box: its unturned frame edits on the PSD-frame
// path, which holds only a scale, so a turn from a corner rotate zone moves the session to the
// transformed path (GitHub issue 373: the frame path stored the bounding box corner as the
// turned origin). The text survives, the commit stores the turn, later edits keep it, and the
// turn undoes with the session's commit.
void ui_psd_frame_box_text_turns_off_the_frame_path() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  auto document =
      patchy::psd::DocumentIo::read_file(patchy::test::committed_psd_fixture_path("photoshop-text-box-auto-leading.psd"));
  const auto id = find_layer_id(document, [](const patchy::Layer& layer) {
    return patchy::layer_is_text(layer) && layer.metadata().contains(patchy::kLayerMetadataPsdTextBoxBounds);
  });
  CHECK(id.has_value());
  if (!id.has_value()) {
    return;
  }
  SessionWindow session;
  open_document(session, std::move(document), QStringLiteral("Frame Box Turn"));
  auto& doc = patchy::ui::MainWindowTestAccess::document(session.window);
  const auto original = effective_text_transform(*std::as_const(doc).find_layer(*id));
  auto* editor = open_session(session.window, *session.canvas, *id);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(editor->property("patchy.usesPsdTextFrame").toBool());
  CHECK(editor->property("patchy.textBoxRotateZones").toBool());
  const auto text = editor->toPlainText();
  const auto frame = editor->geometry();
  const QPoint bottom_right(frame.right() + 1, frame.bottom() + 1);
  const auto press = bottom_right + QPoint(14, 14);
  auto* zone = session.canvas->childAt(press);
  CHECK(zone != nullptr && zone->objectName() == QStringLiteral("textBoxRotateZoneBottomRight"));
  const QPointF center(frame.left() + frame.width() / 2.0, frame.top() + frame.height() / 2.0);
  const auto turned_point = [&](double degrees) {
    const auto radians = degrees * 3.14159265358979323846 / 180.0;
    const auto offset = QPointF(press) - center;
    return (center + QPointF(offset.x() * std::cos(radians) - offset.y() * std::sin(radians),
                             offset.x() * std::sin(radians) + offset.y() * std::cos(radians)))
        .toPoint();
  };
  send_mouse(*session.canvas, QEvent::MouseButtonPress, press, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*session.canvas, QEvent::MouseMove, turned_point(-10.0), Qt::NoButton, Qt::LeftButton);
  send_mouse(*session.canvas, QEvent::MouseMove, turned_point(-20.0), Qt::NoButton, Qt::LeftButton);
  send_mouse(*session.canvas, QEvent::MouseButtonRelease, turned_point(-20.0), Qt::LeftButton, Qt::NoButton);
  process_events_for(250);
  CHECK(live_editor(*session.canvas) == editor);
  CHECK(!editor->property("patchy.usesPsdTextFrame").toBool());
  CHECK(editor->property("patchy.transformedPreviewOverlayActive").toBool());
  CHECK(editor->toPlainText() == text);
  save_widget_artifact("tcs_frame_box_turned_session", *session.canvas);
  commit_session(*session.canvas);
  const auto* layer = std::as_const(doc).find_layer(*id);
  CHECK(layer != nullptr);
  if (layer == nullptr) {
    return;
  }
  print_transform("turned frame box", *layer);
  const auto turned = effective_text_transform(*layer);
  CHECK(turned.has_value() && std::abs(std::atan2((*turned)[1], (*turned)[0]) * 180.0 / 3.14159265358979323846 + 20.0) < 2.0);
  // It re-edits and commits turned, three times (the issue 373 check).
  check_edit_keeps_transform(session, *id, "turned frame box", false, false);
  // The typed edit and the turn are one step each: two undos give the file's box back.
  patchy::ui::MainWindowTestAccess::undo(session.window);
  patchy::ui::MainWindowTestAccess::undo(session.window);
  process_events_for(100);
  layer = std::as_const(doc).find_layer(*id);
  CHECK(layer != nullptr);
  if (layer == nullptr || !original.has_value()) {
    return;
  }
  const auto restored = effective_text_transform(*layer);
  CHECK(restored.has_value() && same_transform(*restored, *original, 0.0001));
}

void ui_text_rotate_sample_edits_keep_transform_if_available() {
  // The issue 373 sample: a rotated paragraph box (Arial) and rotated point text.
  const auto path = patchy::test::local_psd_fixture_path("text-rotate-issue373.psd");
  patchy::test::skip_unless_exists(path);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  auto document = patchy::psd::DocumentIo::read_file(path);
  const auto box = find_layer_named(document, "Arial - Rotated Text Area");
  const auto point = find_layer_named(document, "Adobe Hebew - Rotated -15");
  CHECK(box.has_value());
  CHECK(point.has_value());
  if (!box.has_value() || !point.has_value()) {
    return;
  }
  SessionWindow session;
  open_document(session, std::move(document), QStringLiteral("Text Rotate"));
  check_edit_keeps_transform(session, *box, "sample rotated box", true, false);
  check_edit_keeps_transform(session, *point, "sample rotated point", true, true);
}

void ui_text_size_points_round_trip_at_common_resolutions() {
  // Sizes are whole document pixels shown as points. Every resolution must show a whole-point
  // size it can hold as that whole number, and whatever it shows must name the same pixels
  // (GitHub issue 371: 50 pt came back as 50.26 pt at 3779 pixels per meter, 95.99 ppi).
  patchy::Document document(64, 64, patchy::PixelFormat::rgba8());
  for (const double ppi : {72.0, 96.0, 3779.0 * 0.0254, 150.0, 300.0, 600.0}) {
    document.print_settings().horizontal_ppi = ppi;
    for (const double points : {6.0, 8.0, 9.0, 10.0, 11.0, 12.0, 12.5, 14.0, 18.0, 24.0, 36.0, 48.0, 50.0, 72.0, 144.0}) {
      const int pixels = patchy::ui::text_points_to_pixels(points, document);
      const double shown = patchy::ui::text_pixels_to_points(pixels, document);
      CHECK(patchy::ui::text_points_to_pixels(shown, document) == pixels);
      // The size typed stays what the field shows.
      CHECK(patchy::ui::text_points_for_display(points, pixels, document) == points);
      if (points == std::round(points)) {
        if (std::abs(shown - points) > 1e-9) {
          std::printf("  %.2f ppi: %.2f pt -> %d px shows %.4f pt\n", ppi, points, pixels, shown);
        }
        CHECK(std::abs(shown - points) < 1e-9);
      }
    }
    // Every pixel size shows with at most two decimals and comes back to itself.
    for (int pixels = 1; pixels <= 400; ++pixels) {
      const double shown = patchy::ui::text_pixels_to_points(pixels, document);
      CHECK(patchy::ui::text_points_to_pixels(shown, document) == pixels);
      CHECK(std::abs(shown * 100.0 - std::round(shown * 100.0)) < 1e-6);
    }
  }
}

void ui_text_size_field_keeps_typed_points() {
  // The reporter's case end to end: a 3779 pixels-per-meter document, 50 typed into the size
  // field during a session, the caret moved (which re-reads the bar from the editor), then the
  // commit and the bar mirroring the layer.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::Document document(400, 240, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 3779.0 * 0.0254;
  document.print_settings().vertical_ppi = 3779.0 * 0.0254;
  SessionWindow session;
  open_document(session, std::move(document), QStringLiteral("Size Round Trip"));
  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::add_text_at(session.window, QPoint(40, 60));
  QApplication::processEvents();
  process_events_for(200);
  auto* editor = live_editor(*session.canvas);
  auto* size = session.window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
  CHECK(editor != nullptr);
  CHECK(size != nullptr);
  if (editor == nullptr || size == nullptr) {
    return;
  }
  size->setValue(50.0);
  QApplication::processEvents();
  process_events_for(200);
  auto cursor = editor->textCursor();
  cursor.movePosition(QTextCursor::End);
  editor->setTextCursor(cursor);
  cursor.movePosition(QTextCursor::Start);
  editor->setTextCursor(cursor);
  QApplication::processEvents();
  std::printf("  size field after the caret moved: %s\n", size->text().toStdString().c_str());
  CHECK(std::abs(size->value() - 50.0) < 1e-9);
  CHECK(size->text() == QStringLiteral("50 pt"));
  commit_session(*session.canvas);
  auto& document_now = patchy::ui::MainWindowTestAccess::document(session.window);
  const auto text_layer = find_layer_id(document_now, [](const patchy::Layer& layer) { return patchy::layer_is_text(layer); });
  CHECK(text_layer.has_value());
  if (text_layer.has_value()) {
    const auto* layer = std::as_const(document_now).find_layer(*text_layer);
    const auto stored = layer->metadata().find(patchy::kLayerMetadataTextSize);
    CHECK(stored != layer->metadata().end() && stored->second == "67");
  }
  require_action_by_text(session.window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  process_events_for(100);
  std::printf("  size field mirroring the layer: %s\n", size->text().toStdString().c_str());
  CHECK(size->text() == QStringLiteral("50 pt"));
}

void ui_text_box_outline_shows_on_unrotated_text() {
  // An unrotated session drew no box at all, only the corner handles (GitHub issue 385), and a
  // single blue line vanished over matching ink (issue 371). The outline is a light line under
  // accent dashes along the editor's edge: both tones must be on screen, also where the box
  // runs over other text.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::Document document(500, 260, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  SessionWindow session;
  open_document(session, std::move(document), QStringLiteral("Box Outline"));
  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::add_text_at(session.window, QPoint(60, 60));
  QApplication::processEvents();
  process_events_for(300);
  auto* editor = live_editor(*session.canvas);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  CHECK(!editor->property("patchy.transformedPreviewOverlayActive").toBool());
  const auto grab = session.canvas->grab().toImage().convertToFormat(QImage::Format_ARGB32);
  const auto edge = editor->geometry();
  int light = 0;
  int dark = 0;
  const auto count = [&](int x, int y) {
    if (!grab.rect().contains(x, y)) {
      return;
    }
    const QColor color = grab.pixelColor(x, y);
    if (color.red() > 225 && color.green() > 225 && color.blue() > 225) {
      ++light;
    } else if (color.blue() > 150 && color.red() < 90 && color.blue() - color.red() > 90) {
      ++dark;
    }
  };
  for (int x = edge.left() + 6; x < edge.right() - 6; ++x) {
    count(x, edge.top());
    count(x, edge.bottom());
  }
  for (int y = edge.top() + 6; y < edge.bottom() - 6; ++y) {
    count(edge.left(), y);
    count(edge.right(), y);
  }
  std::printf("  outline pixels on the editor edge: %d light, %d accent dashes\n", light, dark);
  CHECK(light > 20);
  CHECK(dark > 20);
  commit_session(*session.canvas);
}

void ui_text_caret_spans_the_drawn_line() {
  // The caret runs from the line's ascent to its descent around the baseline the glyphs are
  // drawn on. It used to be centred in QTextLine::height(), which counts the font's line gap,
  // so it sat half that gap low (GitHub issue 384: Myriad Pro, a 0.2 em gap). Nanum Gothic
  // uses its typographic metrics with a 0.25 em line gap (75 px at 300 px), and ships in the
  // source tree (third_party/fonts-web), so every platform has it.
  const auto font_id = QFontDatabase::addApplicationFont(QString::fromStdString(
      (patchy::test::source_root_path() / "third_party" / "fonts-web" / "nanum_gothic" / "NanumGothic-Regular.ttf")
          .string()));
  const auto families = QFontDatabase::applicationFontFamilies(font_id);
  CHECK(!families.isEmpty());
  if (families.isEmpty()) {
    return;
  }
  const auto family = families.front();
  QFont font(family);
  font.setPixelSize(300);
  std::printf("  %s at 300 px: line gap %.1f\n", family.toStdString().c_str(), QFontMetricsF(font).leading());
#if !defined(Q_OS_MACOS)
  // CoreText reports no line gap for this font, so on macOS the caret checks below run
  // without one (they still hold there); elsewhere the gap is what this test is about.
  CHECK(QFontMetricsF(font).leading() >= 20.0);
#endif
  const QFontMetricsF metrics(font);
  patchy::Document document(1200, 420, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  SessionWindow session;
  open_document(session, std::move(document), QStringLiteral("Caret Line"));
  session.window.resize(1400, 900);
  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  auto* family_combo = session.window.findChild<QFontComboBox*>(QStringLiteral("textFontCombo"));
  auto* size = session.window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
  CHECK(family_combo != nullptr && size != nullptr);
  if (family_combo == nullptr || size == nullptr) {
    return;
  }
  family_combo->setCurrentFont(QFont(family));
  size->setValue(300.0);
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::add_text_at(session.window, QPoint(40, 40));
  QApplication::processEvents();
  auto* editor = live_editor(*session.canvas);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  editor->textCursor().insertText(QStringLiteral("HHH"));
  session.window.activateWindow();
  editor->setFocus(Qt::OtherFocusReason);
  QApplication::processEvents();
  process_events_for(400);
  print_caret_against_ink(session, *editor, "caret line");
  const auto flash_time = QApplication::cursorFlashTime();
  QApplication::setCursorFlashTime(0);  // A steady caret for the capture.
  editor->viewport()->update();
  QApplication::processEvents();
  save_widget_artifact("tcs_caret_line", *session.canvas);
  QApplication::setCursorFlashTime(flash_time);
  const auto caret = caret_canvas_polygon(*session.canvas, *editor).boundingRect();
  const auto ink = preview_ink_canvas_rect(session, *editor);
  CHECK(!caret.isEmpty());
  CHECK(ink.has_value());
  if (caret.isEmpty() || !ink.has_value()) {
    return;
  }
  // "H" sits flat on the baseline, so the ink's exclusive bottom is the baseline.
  const double baseline = ink->bottom() + 1.0;
  std::printf("  line gap %.1f: caret top %.1f (baseline - ascent %.1f), bottom %.1f (baseline + descent %.1f)\n",
              metrics.leading(), caret.top(), baseline - metrics.ascent(), caret.bottom(),
              baseline + metrics.descent());
  CHECK(std::abs(caret.top() - (baseline - metrics.ascent())) <= 2.0);
  CHECK(std::abs(caret.bottom() - (baseline + metrics.descent())) <= 2.0);
  commit_session(*session.canvas);
}

// A new session at (60, 60) of a 2000 x 2000 document, so the view can scroll both ways.
QTextEdit* open_new_text_session(SessionWindow& session, const QString& title) {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::Document document(2000, 2000, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  open_document(session, std::move(document), title);
  session.window.resize(1200, 800);
  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::add_text_at(session.window, QPoint(60, 60));
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*session.canvas, 1000);
  return live_editor(*session.canvas);
}

// Spaces typed at the end of a right-aligned box line hang past the frame, where the editor cannot
// draw: the caret after them waits at the frame's edge instead of vanishing.
void ui_text_caret_stays_visible_after_spaces_at_a_right_edge() {
  register_test_fonts(TestFontRole::UiDefault);
  SessionWindow session;
  open_document(session,
                patchy::psd::DocumentIo::read_file(
                    patchy::test::committed_psd_fixture_path("photoshop-text-end-spaces-box-center.psd")),
                QStringLiteral("Right edge caret"));
  auto& document = patchy::ui::MainWindowTestAccess::document(session.window);
  for (const auto& layer : std::as_const(document).layers()) {
    if (layer.metadata().contains(patchy::kLayerMetadataText)) {
      document.set_active_layer(layer.id());
    }
  }
  const auto flash_time = QApplication::cursorFlashTime();
  QApplication::setCursorFlashTime(0);  // a steady caret
  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  accept_missing_psd_text_font_warning_if_present();
  const auto click = session.canvas->widget_position_for_document_point(QPoint(250, 50));
  send_mouse(*session.canvas, QEvent::MouseButtonPress, click, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*session.canvas, QEvent::MouseButtonRelease, click, Qt::LeftButton, Qt::NoButton);
  QApplication::processEvents();
  auto* editor = session.canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  QRect caret;
  QRect viewport;
  bool drawn = false;
  if (editor != nullptr) {
    editor->selectAll();
    session.window.findChild<QPushButton*>(QStringLiteral("textAlignRightButton"))->click();
    auto cursor = editor->textCursor();
    cursor.movePosition(QTextCursor::End);
    editor->setTextCursor(cursor);
    cursor.insertText(QStringLiteral("      "));
    // Where the fixture's font is missing, its closed question leaves no active window on the
    // offscreen platform, and an editor without the focus draws no caret.
    session.window.activateWindow();
    editor->setFocus();
    QApplication::processEvents();
    (void)wait_for_text_editor_settled(*session.canvas, 2000);
    caret = editor->property("patchy.previewCaretRect").toRect();
    viewport = editor->viewport()->rect();
    const auto shot = editor->viewport()->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    const auto text = editor->palette().color(QPalette::Text).rgb();
    const auto y = std::clamp(caret.center().y(), 0, std::max(0, shot.height() - 1));
    for (int x = std::max(0, shot.width() - 6); x < shot.width(); ++x) {
      drawn = drawn || shot.pixel(x, y) == text;
    }
    // The caret, not a background of its colour.
    drawn = drawn && shot.pixel(shot.width() / 2, y) != text;
  }
  require_action_by_text(session.window, QStringLiteral("Move"))->trigger();
  QApplication::processEvents();
  QApplication::setCursorFlashTime(flash_time);
  std::printf("  caret x %d in a viewport %d wide, drawn at the edge: %s\n", caret.x(), viewport.width(),
              drawn ? "yes" : "no");
  CHECK(editor != nullptr);
  CHECK(caret.left() >= viewport.width());  // the case under test
  CHECK(drawn);
}

// GitHub #778 follow-up 2: ending a text session on an existing layer (a commit, a commit that
// changed nothing, a cancel) rebuilds only that layer's row in the Layers panel. Rebuilding the
// whole panel took most of a second for the 375 rows of an imported Illustrator page, on every
// Escape or click into the next line, and redrew every row. The other rows keep their widgets,
// and the edited row shows the new name.
void ui_text_session_end_rebuilds_only_the_edited_row() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  SessionWindow session;
  patchy::Document document(2000, 2000, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  for (int index = 0; index < 30; ++index) {
    patchy::Layer layer(document.allocate_layer_id(), "Layer " + std::to_string(index),
                        solid_pixels(40, 40, patchy::PixelFormat::rgba8(), QColor(20 * (index % 10), 90, 160)));
    layer.set_bounds(patchy::Rect{40 * (index % 10), 900 + 40 * (index / 10), 40, 40});
    document.add_layer(std::move(layer));
  }
  open_document(session, std::move(document), QStringLiteral("Row Refresh"));
  session.window.resize(1200, 800);
  patchy::ui::MainWindowTestAccess::set_escape_commits_text(session.window, false);
  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  patchy::ui::MainWindowTestAccess::add_text_at(session.window, QPoint(300, 300));
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*session.canvas, 1000);
  auto* editor = live_editor(*session.canvas);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  editor->textCursor().insertText(QStringLiteral("Credit line"));  // replaces the placeholder
  QApplication::processEvents();
  commit_session(*session.canvas);
  auto& live = patchy::ui::MainWindowTestAccess::document(session.window);
  const auto text_id = find_layer_id(std::as_const(live), [](const patchy::Layer& layer) {
    return patchy::layer_is_text(layer);
  });
  auto* layer_list = session.window.findChild<QListWidget*>(QStringLiteral("layerList"));
  CHECK(text_id.has_value() && layer_list != nullptr);
  if (!text_id.has_value() || layer_list == nullptr) {
    return;
  }
  const auto row_widgets = [layer_list] {
    std::vector<std::pair<patchy::LayerId, QWidget*>> rows;
    for (int row = 0; row < layer_list->count(); ++row) {
      auto* item = layer_list->item(row);
      rows.emplace_back(static_cast<patchy::LayerId>(item->data(Qt::UserRole).toULongLong()),
                        layer_list->itemWidget(item));
    }
    return rows;
  };
  const auto row_name = [layer_list](patchy::LayerId id) {
    for (int row = 0; row < layer_list->count(); ++row) {
      auto* item = layer_list->item(row);
      if (static_cast<patchy::LayerId>(item->data(Qt::UserRole).toULongLong()) != id) {
        continue;
      }
      auto* widget = layer_list->itemWidget(item);
      auto* label = widget != nullptr ? widget->findChild<QLabel*>(QStringLiteral("layerRowName")) : nullptr;
      return std::make_pair(item->text(), label != nullptr ? label->text() : QString());
    }
    return std::make_pair(QString(), QString());
  };
  const auto check_session_end = [&](const char* label, const std::function<void(QTextEdit&)>& finish) {
    const auto before = row_widgets();
    const auto rebuilds = patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(session.window);
    const auto replaced = patchy::ui::MainWindowTestAccess::layer_row_replace_count(session.window);
    auto* reedit = open_session(session.window, *session.canvas, *text_id);
    CHECK(reedit != nullptr);
    if (reedit == nullptr) {
      return;
    }
    finish(*reedit);
    process_events_for(100);
    CHECK(live_editor(*session.canvas) == nullptr);
    const auto after = row_widgets();
    const auto rebuilt = patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(session.window) - rebuilds;
    const auto in_place = patchy::ui::MainWindowTestAccess::layer_row_replace_count(session.window) - replaced;
    int kept = 0;
    bool edited_row_replaced = false;
    CHECK(after.size() == before.size());
    for (std::size_t row = 0; row < std::min(after.size(), before.size()); ++row) {
      CHECK(after[row].first == before[row].first);
      if (after[row].first == *text_id) {
        edited_row_replaced = after[row].second != before[row].second;
      } else if (after[row].second == before[row].second) {
        ++kept;
      }
    }
    const auto* layer = std::as_const(live).find_layer(*text_id);
    const auto [item_text, label_text] = row_name(*text_id);
    std::printf("  %-8s rebuilds %llu, rows replaced in place %llu, other rows kept %d of %zu, row name '%s'\n",
                label, static_cast<unsigned long long>(rebuilt), static_cast<unsigned long long>(in_place), kept,
                after.size() - 1, qPrintable(label_text));
    CHECK(rebuilt == 0U);
    CHECK(in_place >= 1U);
    CHECK(edited_row_replaced);
    CHECK(kept == static_cast<int>(after.size()) - 1);
    CHECK(layer != nullptr && item_text == QString::fromStdString(layer->name()));
    CHECK(layer != nullptr && label_text == QString::fromStdString(layer->name()));
  };
  check_session_end("commit", [](QTextEdit& reedit) {
    reedit.textCursor().insertText(QStringLiteral(" two"));
    QApplication::processEvents();
    send_key(reedit, Qt::Key_Return, Qt::ControlModifier);
  });
  check_session_end("no-op", [](QTextEdit& reedit) { send_key(reedit, Qt::Key_Return, Qt::ControlModifier); });
  check_session_end("cancel", [](QTextEdit& reedit) {
    reedit.textCursor().insertText(QStringLiteral(" three"));
    QApplication::processEvents();
    send_key(reedit, Qt::Key_Escape);
  });
  // A layer added behind the panel's back (no rebuild yet) is caught: the row is not trusted,
  // and the session's end rebuilds the panel.
  {
    patchy::Layer unlisted(live.allocate_layer_id(), "Unlisted",
                           solid_pixels(10, 10, patchy::PixelFormat::rgba8(), QColor(Qt::red)));
    unlisted.set_bounds(patchy::Rect{1500, 1500, 10, 10});
    live.add_layer(std::move(unlisted));
  }
  const auto rebuilds = patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(session.window);
  if (auto* reedit = open_session(session.window, *session.canvas, *text_id); reedit != nullptr) {
    send_key(*reedit, Qt::Key_Escape);
    process_events_for(100);
  }
  const auto unlisted_rebuilds = patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(session.window) - rebuilds;
  std::printf("  after an unlisted layer: rebuilds %llu\n", static_cast<unsigned long long>(unlisted_rebuilds));
  CHECK(unlisted_rebuilds >= 1U);
  CHECK(row_widgets().size() == std::as_const(live).layers().size());
}

void ui_text_held_enter_relayouts_each_repeat() {
  // GitHub issue 413: holding Enter repeats faster than the 33 ms preview debounce, so every
  // repeat pushed the preview back and the glyphs stayed where they were while the caret and
  // the box moved on. Each repeat now draws at once: Enter at the start of the line moves the
  // drawn text down a line per repeat, and the caret keeps its place against the ink.
  SessionWindow session;
  auto* editor = open_new_text_session(session, QStringLiteral("Held Enter"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  editor->textCursor().insertText(QStringLiteral("./text"));  // replaces the selected placeholder
  auto cursor = editor->textCursor();
  cursor.movePosition(QTextCursor::Start);
  editor->setTextCursor(cursor);
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*session.canvas, 1000);
  auto previous_ink = preview_ink_canvas_rect(session, *editor);
  const auto first_caret = caret_canvas_polygon(*session.canvas, *editor).boundingRect();
  CHECK(previous_ink.has_value());
  CHECK(!first_caret.isEmpty());
  if (!previous_ink.has_value() || first_caret.isEmpty()) {
    commit_session(*session.canvas);
    return;
  }
  const double ink_below_caret = previous_ink->top() - first_caret.top();
  for (int repeat = 1; repeat <= 6; ++repeat) {
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"), true);
    QApplication::sendEvent(editor, &press);
    QApplication::processEvents();  // no wait: the repeat must already be drawn
    const auto blocks = editor->document()->blockCount();
    const bool pending = editor->property("patchy.textPreviewPending").toBool();
    const auto ink = preview_ink_canvas_rect(session, *editor);
    const auto caret = caret_canvas_polygon(*session.canvas, *editor).boundingRect();
    std::printf("  repeat %d: %d lines, preview pending %d, ink top %d, caret top %.1f\n", repeat, blocks,
                pending ? 1 : 0, ink.has_value() ? ink->top() : -1, caret.top());
    CHECK(blocks == repeat + 1);
    CHECK(!pending);
    CHECK(ink.has_value());
    if (!ink.has_value()) {
      break;
    }
    CHECK(ink->top() > previous_ink->top());
    CHECK(std::abs((ink->top() - caret.top()) - ink_below_caret) <= 2.0);
    previous_ink = ink;
  }
  commit_session(*session.canvas);
}

void ui_text_wheel_over_the_editor_moves_the_canvas() {
  // GitHub issue 413: with the pointer inside the text box the wheel did nothing (only Alt+wheel
  // zoomed). It now does exactly what it does over the rest of the canvas: each step is sent
  // once over empty canvas and once over the box, and both must move the view the same way
  // (plain wheel up and down, Ctrl+wheel sideways, Alt+wheel and wheel-zoom mode zoom), with
  // the box following.
  SessionWindow session;
  auto* editor = open_new_text_session(session, QStringLiteral("Wheel Over Text"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  auto* canvas = session.canvas;
  canvas->set_zoom(0.5);
  QApplication::processEvents();
  settle_view(*canvas);
  const auto origin = [&] { return canvas->widget_position_for_document_point(QPoint(0, 0)); };
  const auto inside = [&] { return editor->viewport()->rect().center(); };
  const QPoint outside(canvas->width() - 40, canvas->height() - 40);
  CHECK(!editor->geometry().contains(outside));
  canvas->set_wheel_zooms(false);  // pans move the view the same distance wherever the pointer is

  for (const auto modifiers : {Qt::KeyboardModifiers(Qt::NoModifier), Qt::KeyboardModifiers(Qt::ControlModifier)}) {
    const auto label = modifiers == Qt::NoModifier ? "plain" : "Ctrl";
    auto before = origin();
    send_wheel(*canvas, outside, -120, modifiers);
    QApplication::processEvents();
    const auto on_canvas = origin() - before;
    before = origin();
    const auto box_before = editor->geometry().topLeft();
    send_wheel(*editor->viewport(), inside(), -120, modifiers);
    QApplication::processEvents();
    const auto on_box = origin() - before;
    const auto box_moved = editor->geometry().topLeft() - box_before;
    std::printf("  %s wheel: over canvas (%d,%d), over the box (%d,%d), box moved (%d,%d)\n", label, on_canvas.x(),
                on_canvas.y(), on_box.x(), on_box.y(), box_moved.x(), box_moved.y());
    CHECK(!on_canvas.isNull());
    CHECK(on_box == on_canvas);
    CHECK(std::abs(box_moved.x() - on_box.x()) <= 1 && std::abs(box_moved.y() - on_box.y()) <= 1);
    CHECK(editor->verticalScrollBar()->value() == 0);
  }

  // Zooms anchor at the pointer, so only the factor compares.
  for (const bool wheel_zooms : {false, true}) {
    canvas->set_wheel_zooms(wheel_zooms);
    const auto modifiers = wheel_zooms ? Qt::KeyboardModifiers(Qt::NoModifier) : Qt::KeyboardModifiers(Qt::AltModifier);
    auto zoom_before = canvas->zoom();
    send_wheel(*canvas, outside, 120, modifiers);
    QApplication::processEvents();
    const auto canvas_factor = canvas->zoom() / zoom_before;
    zoom_before = canvas->zoom();
    send_wheel(*editor, inside(), 120, modifiers);
    QApplication::processEvents();
    process_events_for(100);
    const auto box_factor = canvas->zoom() / zoom_before;
    std::printf("  %s: zoom x%.3f over canvas, x%.3f over the box\n", wheel_zooms ? "wheel-zoom mode" : "Alt+wheel",
                canvas_factor, box_factor);
    CHECK(canvas_factor > 1.0);
    CHECK(std::abs(box_factor - canvas_factor) < 0.001);
    CHECK(live_editor(*canvas) == editor);
  }
  commit_session(*canvas);
}

void ui_text_escape_drops_the_untouched_placeholder() {
  // GitHub issue 415: Esc on a new session still showing the "Type" placeholder leaves no
  // layer and no undo step, also with "Use Esc to commit text" on; Esc after typing keeps its
  // usual meaning (cancel, or commit with the preference on).
  for (const bool escape_commits : {false, true}) {
    SessionWindow session;
    auto* editor = open_new_text_session(session, QStringLiteral("Escape Placeholder"));
    patchy::ui::MainWindowTestAccess::set_escape_commits_text(session.window, escape_commits);
    auto& document = patchy::ui::MainWindowTestAccess::document(session.window);
    auto* undo_action = require_action_by_text(session.window, QStringLiteral("Undo"));
    const auto layer_count = [&] { return std::as_const(document).layers().size(); };
    // open_new_text_session's document starts with no layers (the open session adds its
    // provisional layer and the preview).
    const std::size_t layers_before = 0;
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return;
    }
    CHECK(editor->toPlainText() == QStringLiteral("Type"));
    send_key(*editor, Qt::Key_Escape);
    process_events_for(150);
    std::printf("  Esc commits %d, placeholder: session open %d, layers %zu (before %zu), undo %d\n",
                escape_commits ? 1 : 0, live_editor(*session.canvas) != nullptr ? 1 : 0, layer_count(),
                layers_before, undo_action->isEnabled() ? 1 : 0);
    CHECK(live_editor(*session.canvas) == nullptr);
    CHECK(layer_count() == layers_before);
    CHECK(!undo_action->isEnabled());

    require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
    patchy::ui::MainWindowTestAccess::add_text_at(session.window, QPoint(60, 200));
    QApplication::processEvents();
    process_events_for(200);
    editor = live_editor(*session.canvas);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return;
    }
    editor->textCursor().insertText(QStringLiteral("Typed"));
    QApplication::processEvents();
    send_key(*editor, Qt::Key_Escape);
    process_events_for(250);
    std::printf("  Esc commits %d, typed text: layers %zu, undo %d\n", escape_commits ? 1 : 0, layer_count(),
                undo_action->isEnabled() ? 1 : 0);
    CHECK(live_editor(*session.canvas) == nullptr);
    CHECK(layer_count() == layers_before + (escape_commits ? 1U : 0U));
    CHECK(undo_action->isEnabled() == escape_commits);
  }
}

// A mouse move that waits in the event queue, as window-system moves do behind a slow
// step. The event is built when its turn comes: a QMouseEvent shares its point with the
// pointing device until the next one is built, so on Qt 6.8 a batch of events built up
// front and posted reports the wrong global positions (each the next one's, and the last
// the one the first delivery rebuilt). A scrub reads the global position.
void queue_mouse_move(QWidget& widget, QPoint position, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  QMetaObject::invokeMethod(
      &widget,
      [target = &widget, position, modifiers] {
        QMouseEvent move(QEvent::MouseMove, QPointF(position), target->mapToGlobal(QPointF(position)), Qt::NoButton,
                         Qt::LeftButton, modifiers);
        QApplication::sendEvent(target, &move);
      },
      Qt::QueuedConnection);
}

// Scrub handles apply only the newest move of an event-loop pass (GitHub #700,
// dialog_utils.hpp): a queued burst costs two value changes instead of one per move and
// ends on the last position; a release or a key right after a burst first applies the
// recorded move; Shift pressed mid-burst continues from the value under the pointer.
// Moves sent one by one (the other scrub tests) are each applied unless the test switch
// says otherwise.
void ui_scrub_moves_coalesce_to_the_latest_position() {
  QWidget panel;
  auto* row = new QHBoxLayout(&panel);
  auto* label = new QLabel(QStringLiteral("Amount"), &panel);
  auto* amount = new QSpinBox(&panel);
  amount->setRange(0, 100000);
  row->addWidget(label);
  row->addWidget(amount);
  row->addStretch(1);
  patchy::ui::install_scrub_labels_in(&panel);
  panel.resize(420, 60);
  panel.show();
  QApplication::processEvents();
  struct RestoreCoalescing {
    ~RestoreCoalescing() {
      patchy::ui::set_scrub_move_coalescing_for_testing(patchy::ui::ScrubMoveCoalescing::Default);
    }
  } restore;
  int changes = 0;
  int finished = 0;
  int value_at_finish = -1;
  QObject::connect(amount, &QSpinBox::valueChanged, &panel, [&changes](int) { ++changes; });
  QObject::connect(amount, &QAbstractSpinBox::editingFinished, &panel, [&] {
    ++finished;
    value_at_finish = amount->value();
  });
  const int drag_start = QApplication::startDragDistance();
  const QPoint origin = label->rect().center();
  const auto at = [&](int dx) { return origin + QPoint(drag_start + dx, 0); };
  // Sent with no event-loop turn after it (the suite's send_mouse takes one, which ends the pass).
  const auto send_move = [&](int dx, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    const QPointF position(at(dx));
    QMouseEvent move(QEvent::MouseMove, position, label->mapToGlobal(position), Qt::NoButton, Qt::LeftButton,
                     modifiers);
    QApplication::sendEvent(label, &move);
  };
  const auto release = [&](int dx, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    send_mouse(*label, QEvent::MouseButtonRelease, at(dx), Qt::LeftButton, Qt::NoButton, modifiers);
  };
  // Press, then the move that crosses the drag distance (always applied): 500 + drag_start.
  const auto begin = [&](patchy::ui::ScrubMoveCoalescing mode) {
    patchy::ui::set_scrub_move_coalescing_for_testing(mode);
    amount->setValue(500);
    QApplication::processEvents();
    QApplication::processEvents();  // a pass a previous scrub left open has ended
    send_mouse(*label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
    send_move(0);
    CHECK(amount->value() == 500 + drag_start);
    changes = 0;
    finished = 0;
    value_at_finish = -1;
  };
  const int base = 500 + drag_start;

  // A queued burst of 20 moves, plain and coalesced.
  const auto burst = [&](patchy::ui::ScrubMoveCoalescing mode) {
    begin(mode);
    const auto coalesced_before = patchy::ui::scrub_moves_coalesced_for_testing();
    for (int step = 1; step <= 20; ++step) {
      queue_mouse_move(*label, at(step * 7));
    }
    QApplication::processEvents();
    QApplication::processEvents();
    const int during = changes;
    CHECK(amount->value() == base + 140);
    release(140);
    CHECK(finished == 1);
    CHECK(value_at_finish == base + 140);
    return std::pair{during, patchy::ui::scrub_moves_coalesced_for_testing() - coalesced_before};
  };
  const auto [plain_changes, plain_coalesced] = burst(patchy::ui::ScrubMoveCoalescing::Default);
  CHECK(plain_changes == 20);
  CHECK(plain_coalesced == 0);
  const auto [coalesced_changes, coalesced] = burst(patchy::ui::ScrubMoveCoalescing::AllMoves);
  std::printf("  20 queued scrub moves: %d value changes plain, %d coalesced (%d moves recorded)\n", plain_changes,
              coalesced_changes, coalesced);
  // The first move applies at once; the other 19 arrive as one, the newest.
  CHECK(coalesced_changes == 2);
  CHECK(coalesced == 19);

  // A release right after a burst: the recorded move is applied before editingFinished.
  begin(patchy::ui::ScrubMoveCoalescing::AllMoves);
  for (int step = 1; step <= 6; ++step) {
    send_move(step * 5);
  }
  CHECK(changes == 1);
  CHECK(amount->value() == base + 5);
  release(30);
  CHECK(amount->value() == base + 30);
  CHECK(finished == 1);
  CHECK(value_at_finish == base + 30);
  CHECK(!patchy::ui::spin_box_scrub_active(amount));
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(changes == 2);
  CHECK(amount->value() == base + 30);
  CHECK(finished == 1);

  // A key acts where the pointer is: it applies the recorded move first.
  begin(patchy::ui::ScrubMoveCoalescing::AllMoves);
  for (int step = 1; step <= 4; ++step) {
    send_move(step * 6);
  }
  CHECK(amount->value() == base + 6);
  QKeyEvent key(QEvent::KeyPress, Qt::Key_Control, Qt::ControlModifier);
  QApplication::sendEvent(&panel, &key);
  CHECK(amount->value() == base + 24);
  release(24);
  CHECK(finished == 1);

  // Shift pressed in the middle of a burst: the plain moves end where the last one was,
  // and the Shift moves count ten steps a pixel from the first of them.
  begin(patchy::ui::ScrubMoveCoalescing::AllMoves);
  send_move(4);
  send_move(10);
  CHECK(amount->value() == base + 4);
  send_move(10, Qt::ShiftModifier);
  CHECK(amount->value() == base + 10);
  send_move(13, Qt::ShiftModifier);
  send_move(16, Qt::ShiftModifier);
  CHECK(amount->value() == base + 10);
  release(16, Qt::ShiftModifier);
  CHECK(amount->value() == base + 10 + 60);
  CHECK(finished == 1);
  CHECK(value_at_finish == base + 70);

  // Off applies every move, whatever its source.
  begin(patchy::ui::ScrubMoveCoalescing::Off);
  for (int step = 1; step <= 5; ++step) {
    send_move(step * 3);
  }
  CHECK(changes == 5);
  release(15);
}

// The text Size label scrubbed during a live edit (GitHub #700): a burst of queued moves
// sets the size twice instead of once per move, the session takes the size under the last
// move and its preview follows, steps that land on the same pixel size are not applied
// again, the scrub ends with one editingFinished, and the commit is one undo step.
void ui_text_size_scrub_during_edit_follows_the_latest_move() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::Document document(900, 600, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  SessionWindow session;
  open_document(session, std::move(document), QStringLiteral("Size Scrub"));
  session.window.resize(1400, 900);
  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  QApplication::processEvents();
  auto* undo = require_action_by_text(session.window, QStringLiteral("Undo"));
  CHECK(!undo->isEnabled());
  // A text box dragged out with the Type tool.
  const auto at = [&](int x, int y) { return session.canvas->widget_position_for_document_point(QPoint(x, y)); };
  send_mouse(*session.canvas, QEvent::MouseButtonPress, at(60, 60), Qt::LeftButton, Qt::LeftButton);
  send_mouse(*session.canvas, QEvent::MouseMove, at(400, 300), Qt::NoButton, Qt::LeftButton);
  send_mouse(*session.canvas, QEvent::MouseMove, at(840, 540), Qt::NoButton, Qt::LeftButton);
  send_mouse(*session.canvas, QEvent::MouseButtonRelease, at(840, 540), Qt::LeftButton, Qt::NoButton);
  process_events_for(300);
  auto* editor = live_editor(*session.canvas);
  auto* size = session.window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
  CHECK(editor != nullptr);
  CHECK(size != nullptr);
  if (editor == nullptr || size == nullptr) {
    return;
  }
  QLabel* label = nullptr;
  for (auto* candidate : session.window.findChildren<QLabel*>()) {
    if (candidate->isVisible() && candidate->property("optionLabel").toBool() &&
        candidate->text() == QStringLiteral("Size")) {
      label = candidate;
    }
  }
  CHECK(label != nullptr);
  if (label == nullptr) {
    return;
  }
  editor->textCursor().insertText(QStringLiteral("Type"));
  process_events_for(100);
  editor->selectAll();
  size->setValue(40.0);
  process_events_for(200);
  editor->selectAll();
  CHECK(editor->property("patchy.documentTextSize").toInt() == 40);
  const auto ink_before = preview_ink_canvas_rect(session, *editor);
  CHECK(ink_before.has_value());

  struct RestoreCoalescing {
    ~RestoreCoalescing() {
      patchy::ui::set_scrub_move_coalescing_for_testing(patchy::ui::ScrubMoveCoalescing::Default);
    }
  } restore;
  int values = 0;
  int finished = 0;
  QObject::connect(size, &QDoubleSpinBox::valueChanged, editor, [&values](double) { ++values; });
  QObject::connect(size, &QAbstractSpinBox::editingFinished, editor, [&finished] { ++finished; });
  const int drag_start = QApplication::startDragDistance();
  const QPoint origin = label->rect().center();
  const auto generation = [&] { return editor->property("patchy.caretLayoutGeneration").toInt(); };

  // Forty queued moves of four pixels (a point each): two sizes applied, the last one kept.
  patchy::ui::set_scrub_move_coalescing_for_testing(patchy::ui::ScrubMoveCoalescing::AllMoves);
  send_mouse(*label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start, 0), Qt::NoButton, Qt::LeftButton);
  CHECK(patchy::ui::spin_box_scrub_active(size));
  values = 0;
  const auto coalesced_before = patchy::ui::scrub_moves_coalesced_for_testing();
  const auto generation_before = generation();
  for (int step = 1; step <= 40; ++step) {
    queue_mouse_move(*label, origin + QPoint(drag_start + step * 4, 0));
  }
  QApplication::processEvents();
  QApplication::processEvents();
  const double expected_points = 40.0 + 0.25 * (drag_start + 160);
  std::printf("  40 queued moves: %d sizes applied, %d recorded, size %.2f pt (expected %.2f), text %d px\n", values,
              patchy::ui::scrub_moves_coalesced_for_testing() - coalesced_before, size->value(), expected_points,
              editor->property("patchy.documentTextSize").toInt());
  CHECK(values == 2);
  CHECK(patchy::ui::scrub_moves_coalesced_for_testing() - coalesced_before == 39);
  // Each applied size marks the session changed the same number of times.
  const int marks_per_size = (generation() - generation_before) / 2;
  CHECK(marks_per_size >= 1);
  CHECK(generation() - generation_before == 2 * marks_per_size);
  CHECK(std::abs(size->value() - expected_points) < 1e-6);
  const auto& document_now = std::as_const(patchy::ui::MainWindowTestAccess::document(session.window));
  const int expected_pixels = patchy::ui::text_points_to_pixels(expected_points, document_now);
  CHECK(editor->property("patchy.documentTextSize").toInt() == expected_pixels);
  CHECK(finished == 0);
  send_mouse(*label, QEvent::MouseButtonRelease, origin + QPoint(drag_start + 160, 0), Qt::LeftButton,
             Qt::NoButton);
  CHECK(finished == 1);
  CHECK(!patchy::ui::spin_box_scrub_active(size));
  CHECK(std::abs(size->value() - expected_points) < 1e-6);
  // The preview follows without a commit: the drawn word is about twice as tall.
  process_events_for(200);
  CHECK(live_editor(*session.canvas) == editor);
  const auto ink_after = preview_ink_canvas_rect(session, *editor);
  CHECK(ink_after.has_value());
  if (ink_before.has_value() && ink_after.has_value()) {
    std::printf("  preview ink height %d px at 40 pt, %d px after the scrub\n", ink_before->height(),
                ink_after->height());
    CHECK(ink_after->height() > ink_before->height() * 3 / 2);
  }

  // Eight one-pixel moves, each applied (a quarter point a move): the text has whole
  // pixels, so only the steps that reach a new pixel size touch the session.
  patchy::ui::set_scrub_move_coalescing_for_testing(patchy::ui::ScrubMoveCoalescing::Off);
  editor->selectAll();
  size->setValue(60.0);
  process_events_for(100);
  editor->selectAll();
  send_mouse(*label, QEvent::MouseButtonPress, origin, Qt::LeftButton, Qt::LeftButton);
  send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start, 0), Qt::NoButton, Qt::LeftButton);
  values = 0;
  const auto pixels_at_start = editor->property("patchy.documentTextSize").toInt();
  const auto generation_at_start = generation();
  int pixel_sizes = 0;
  int last_pixels = pixels_at_start;
  for (int step = 1; step <= 8; ++step) {
    send_mouse(*label, QEvent::MouseMove, origin + QPoint(drag_start + step, 0), Qt::NoButton, Qt::LeftButton);
    const int pixels = patchy::ui::text_points_to_pixels(size->value(), document_now);
    CHECK(editor->property("patchy.documentTextSize").toInt() == pixels);
    if (pixels != last_pixels) {
      ++pixel_sizes;
      last_pixels = pixels;
    }
  }
  std::printf("  8 quarter-point steps: %d values, %d new pixel sizes, %d session updates\n", values, pixel_sizes,
              generation() - generation_at_start);
  CHECK(values == 8);
  CHECK(pixel_sizes >= 1 && pixel_sizes < 8);
  CHECK(generation() - generation_at_start == pixel_sizes * marks_per_size);
  send_mouse(*label, QEvent::MouseButtonRelease, origin + QPoint(drag_start + 8, 0), Qt::LeftButton, Qt::NoButton);
  CHECK(finished == 2);
  const double final_points = size->value();
  const int final_pixels = patchy::ui::text_points_to_pixels(final_points, document_now);
  CHECK(std::abs(final_points - (60.0 + 0.25 * (drag_start + 8))) < 1e-6);
  // The selection carries the size the field shows.
  QTextCursor probe(editor->document());
  probe.setPosition(2);
  CHECK(probe.charFormat().property(QTextFormat::FontPixelSize).toInt() ==
        std::max(8, static_cast<int>(std::round(final_pixels * session.canvas->zoom()))));

  // The whole session, scrubs included, commits as one undo step.
  commit_session(*session.canvas);
  CHECK(live_editor(*session.canvas) == nullptr);
  auto& committed = patchy::ui::MainWindowTestAccess::document(session.window);
  const auto text_layer =
      find_layer_id(committed, [](const patchy::Layer& layer) { return patchy::layer_is_text(layer); });
  CHECK(text_layer.has_value());
  if (text_layer.has_value()) {
    const auto* layer = std::as_const(committed).find_layer(*text_layer);
    const auto stored = layer->metadata().find(patchy::kLayerMetadataTextSize);
    CHECK(stored != layer->metadata().end() && stored->second == std::to_string(final_pixels));
  }
  CHECK(undo->isEnabled());
  undo->trigger();
  QApplication::processEvents();
  process_events_for(100);
  CHECK(!find_layer_id(std::as_const(patchy::ui::MainWindowTestAccess::document(session.window)),
                       [](const patchy::Layer& layer) { return patchy::layer_is_text(layer); })
             .has_value());
  CHECK(!undo->isEnabled());
}

// Point text edited while the view zooms out (GitHub issue 707): the editor kept an 80 x 32
// screen-pixel floor (and the application sheet's 22 px QTextEdit minimum) and wrote the width
// floor back into the session's document width, so the box held its old screen size, covered
// the neighbouring text and came back wider at 100%. The box must
// scale with the zoom both ways, and the canvas under and around it must draw the document as
// it is without a session (the edited text included).
// The Type session's children of the canvas as the canvas shows them: each visible one's mask
// (its whole rect when it has none), in canvas coordinates.
std::vector<std::pair<QString, QRegion>> text_session_child_regions(patchy::ui::CanvasWidget& canvas) {
  std::vector<std::pair<QString, QRegion>> regions;
  for (auto* child : canvas.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
    const auto name = child->objectName();
    if (!child->isVisible() || !(name == QStringLiteral("inlineTextEditor") ||
                                 name == QStringLiteral("transformedTextEditOverlay") ||
                                 name.startsWith(QStringLiteral("textBox")))) {
      continue;
    }
    const auto shape = child->mask().isEmpty() ? QRegion(child->rect()) : child->mask();
    regions.emplace_back(name, shape.intersected(child->rect()).translated(child->pos()));
  }
  return regions;
}

void ui_text_session_stays_off_the_rulers_and_scroll_bars() {
  // GitHub issue 795: a session whose box ran past the view drew its box outline, selection and
  // handles over the left ruler and the vertical scroll bar. Every session child of the canvas
  // (flat editor, handles, bands; the transformed overlay in a rotated view) is now clipped to
  // the view: nothing of it is shown or hit over the rulers or the bars, the rulers' pixels are
  // the same as with no session, and the part inside the view still shows.
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::Document document(640, 240, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  document.add_pixel_layer("Background", solid_pixels(640, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  SessionWindow session;
  open_document(session, std::move(document), QStringLiteral("Rulers And Bars"));
  session.window.resize(1000, 700);
  QApplication::processEvents();
  auto* canvas = session.canvas;
  auto* rulers = session.window.findChild<QAction*>(QStringLiteral("viewToggleRulersAction"));
  CHECK(rulers != nullptr);
  if (rulers == nullptr) {
    return;
  }
  const bool rulers_were_on = rulers->isChecked();
  if (!rulers_were_on) {
    rulers->trigger();
    QApplication::processEvents();
  }
  CHECK(canvas->rulers_visible());

  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  canvas->set_primary_color(QColor(20, 20, 20));
  QApplication::processEvents();
  if (auto* size = session.window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin")); size != nullptr) {
    size->setValue(20.0);
    QApplication::processEvents();
  }
  patchy::ui::MainWindowTestAccess::add_text_at(session.window, QPoint(30, 120));
  QApplication::processEvents();
  (void)process_events_until([&] { return live_editor(*canvas) != nullptr; });
  if (auto* editor = live_editor(*canvas); editor != nullptr) {
    editor->setPlainText(QStringLiteral("Trademarks are the property of their respective owners and holders"));
    QApplication::processEvents();
    (void)wait_for_text_editor_settled(*canvas, 1000);
  }
  commit_session(*canvas);
  const auto text_id = find_layer_id(std::as_const(patchy::ui::MainWindowTestAccess::document(session.window)),
                                     [](const patchy::Layer& layer) {
                                       return layer.metadata().find(patchy::kLayerMetadataText) !=
                                              layer.metadata().end();
                                     });
  CHECK(text_id.has_value());
  if (!text_id.has_value()) {
    return;
  }

  QScrollBar* horizontal_bar = nullptr;
  QScrollBar* vertical_bar = nullptr;
  for (auto* bar : canvas->findChildren<QScrollBar*>(QString(), Qt::FindDirectChildrenOnly)) {
    (bar->orientation() == Qt::Horizontal ? horizontal_bar : vertical_bar) = bar;
  }
  CHECK(horizontal_bar != nullptr && vertical_bar != nullptr);
  if (horizontal_bar == nullptr || vertical_bar == nullptr) {
    return;
  }

  bool all_held = true;
  const auto expect = [&](bool held, const char* what) {
    if (!held) {
      all_held = false;
      std::printf("    did not hold: %s\n", what);
    }
  };
  for (const bool rotated_view : {false, true}) {
    const char* label = rotated_view ? "rotated view" : "flat";
    canvas->set_view_rotation(rotated_view ? 4.0 : 0.0);
    canvas->set_zoom(3.0);
    QApplication::processEvents();
    settle_view(*canvas);
    // The text's middle to the view's middle, so its box runs past both sides.
    const auto view = canvas->view_content_rect().toAlignedRect();
    const auto bounds = std::as_const(patchy::ui::MainWindowTestAccess::document(session.window))
                            .find_layer(*text_id)
                            ->bounds();
    const auto text_middle = [&] {
      return canvas->widget_position_for_document_point(
          QPoint(bounds.x + bounds.width / 2, bounds.y + bounds.height / 2));
    };
    for (int pass = 0; pass < 3; ++pass) {
      const auto offset = text_middle() - view.center();
      if (std::abs(offset.x()) <= 2 && std::abs(offset.y()) <= 2) {
        break;
      }
      horizontal_bar->setValue(horizontal_bar->value() + offset.x());
      vertical_bar->setValue(vertical_bar->value() + offset.y());
      QApplication::processEvents();
      settle_view(*canvas);
      if ((text_middle() - view.center()).manhattanLength() > offset.manhattanLength()) {
        horizontal_bar->setValue(horizontal_bar->value() - 2 * offset.x());
        vertical_bar->setValue(vertical_bar->value() - 2 * offset.y());
        QApplication::processEvents();
        settle_view(*canvas);
      }
    }
    const auto reference = canvas->grab().toImage().convertToFormat(QImage::Format_ARGB32);

    auto* editor = open_session(session.window, *canvas, *text_id);
    expect(editor != nullptr, "session open");
    if (editor == nullptr) {
      continue;
    }
    editor->selectAll();
    QApplication::processEvents();
    settle_view(*canvas);
    save_widget_artifact(rotated_view ? "tcs_issue795_rotated_view" : "tcs_issue795_flat", *canvas);
    const auto grab = canvas->grab().toImage().convertToFormat(QImage::Format_ARGB32);

    const bool overlay = editor->property("patchy.transformedPreviewOverlayActive").toBool();
    const auto regions = text_session_child_regions(*canvas);
    QRegion shown;
    for (const auto& [name, region] : regions) {
      shown += region;
    }
    const auto box = shown.boundingRect();
    std::printf("  %s: overlay %d, view (%d,%d %dx%d), session children %zu over (%d,%d %dx%d)\n", label,
                overlay ? 1 : 0, view.x(), view.y(), view.width(), view.height(), regions.size(), box.x(), box.y(),
                box.width(), box.height());
    expect(overlay == rotated_view, "the rotated view edits through the overlay, the flat one in place");
    expect(vertical_bar->isVisible() && horizontal_bar->isVisible(), "scroll bars shown");
    // The box itself runs past both sides of the view, so there is something to clip.
    const auto box_geometry = overlay ? canvas->findChild<QWidget*>(QStringLiteral("transformedTextEditOverlay"))
                                            ->geometry()
                                      : editor->geometry();
    expect(box_geometry.left() < view.left() && box_geometry.right() > view.right(), "box wider than the view");

    const QRegion outside_view = QRegion(canvas->rect()).subtracted(QRegion(view));
    for (const auto& [name, region] : regions) {
      const auto over = region.intersected(outside_view).boundingRect();
      if (!over.isEmpty()) {
        std::printf("    %s shows over the rulers or bars at (%d,%d %dx%d)\n", name.toStdString().c_str(), over.x(),
                    over.y(), over.width(), over.height());
      }
      expect(over.isEmpty(), "no session child over the rulers or the scroll bars");
    }
    // The part in the view is still all shown.
    const auto box_in_view = box_geometry.intersected(view);
    if (!overlay) {
      const auto editor_region = std::find_if(regions.begin(), regions.end(), [](const auto& entry) {
        return entry.first == QStringLiteral("inlineTextEditor");
      });
      expect(editor_region != regions.end() && editor_region->second == QRegion(box_in_view),
             "the editor shows everywhere inside the view");
    } else {
      expect(!shown.intersected(box_in_view).isEmpty(), "the overlay shows inside the view");
    }

    // Presses on the rulers and the bar beside the box reach them, not the session.
    const int row = std::clamp(box_in_view.center().y(), view.top() + 2, view.bottom() - 2);
    auto* on_ruler = canvas->childAt(QPoint(view.left() - 4, row));
    auto* on_bar = canvas->childAt(QPoint(vertical_bar->geometry().center().x(), row));
    std::printf("    hit on the left ruler: %s; on the scroll bar: %s\n",
                on_ruler == nullptr ? "canvas" : on_ruler->objectName().toStdString().c_str(),
                on_bar == nullptr ? "canvas" : on_bar->objectName().toStdString().c_str());
    expect(on_ruler == nullptr, "a press on the ruler reaches the canvas");
    expect(on_bar == vertical_bar, "a press on the scroll bar reaches the bar");

    // The left ruler and the vertical bar look as they did with no session.
    int changed = 0;
    const auto compare = [&](const QRect& area) {
      for (int y = area.top(); y <= area.bottom(); ++y) {
        for (int x = area.left(); x <= area.right(); ++x) {
          if (reference.rect().contains(x, y) && grab.rect().contains(x, y) &&
              reference.pixel(x, y) != grab.pixel(x, y)) {
            ++changed;
          }
        }
      }
    };
    const int top = std::max(view.top(), box_geometry.top());
    const int bottom = std::min(view.bottom(), box_geometry.bottom());
    compare(QRect(QPoint(0, top), QPoint(view.left() - 1, bottom)));
    compare(QRect(QPoint(vertical_bar->geometry().left(), top), QPoint(vertical_bar->geometry().right(), bottom)));
    std::printf("    ruler and bar pixels changed by the session: %d\n", changed);
    expect(changed == 0, "ruler and bar pixels unchanged");
    commit_session(*canvas);
  }
  canvas->set_view_rotation(0.0);
  if (!rulers_were_on) {
    rulers->trigger();
  }
  QApplication::processEvents();
  CHECK(all_held);
}

void ui_text_edit_frame_follows_zoom_out() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::Document document(640, 240, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  document.add_pixel_layer("Background", solid_pixels(640, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  SessionWindow session;
  open_document(session, std::move(document), QStringLiteral("Zoom Out Mid-Edit"));
  session.window.resize(1200, 800);
  QApplication::processEvents();
  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  session.canvas->set_primary_color(QColor(20, 20, 20));
  QApplication::processEvents();
  auto* size = session.window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin"));
  CHECK(size != nullptr);
  if (size == nullptr) {
    return;
  }
  size->setValue(24.0);
  QApplication::processEvents();
  // A font sample sheet like the reporter's: three columns, three rows.
  struct Sample {
    QPoint at;
    QString text;
  };
  const std::vector<Sample> samples = {
      {{40, 40}, QStringLiteral("Andale")},  {{230, 40}, QStringLiteral("Calibri")},
      {{420, 40}, QStringLiteral("Caladea")}, {{40, 95}, QStringLiteral("Arial")},
      {{230, 95}, QStringLiteral("Cambria")}, {{420, 95}, QStringLiteral("Carlito")},
      {{40, 150}, QStringLiteral("Black")},  {{230, 150}, QStringLiteral("Candara")},
      {{420, 150}, QStringLiteral("Liberation")},
  };
  for (const auto& sample : samples) {
    patchy::ui::MainWindowTestAccess::add_text_at(session.window, sample.at);
    QApplication::processEvents();
    (void)process_events_until([&] { return live_editor(*session.canvas) != nullptr; });
    auto* editor = live_editor(*session.canvas);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return;
    }
    editor->setPlainText(sample.text);
    QApplication::processEvents();
    (void)wait_for_text_editor_settled(*session.canvas, 1000);
    commit_session(*session.canvas);
  }
  const auto calibri = find_layer_id(std::as_const(patchy::ui::MainWindowTestAccess::document(session.window)),
                                     [](const patchy::Layer& layer) {
                                       const auto text = layer.metadata().find(patchy::kLayerMetadataText);
                                       return text != layer.metadata().end() && text->second == "Calibri";
                                     });
  CHECK(calibri.has_value());
  if (!calibri.has_value()) {
    return;
  }

  // The new session's box is about 400 document px wide here, so 1/8 is where the old 80 px
  // floor took over and widened it.
  const std::vector<double> zooms = {0.5, 1.0 / 3.0, 0.25, 0.125};
  const auto view_at = [&](double zoom) {
    session.canvas->set_zoom(zoom);
    QApplication::processEvents();
    settle_view(*session.canvas);
  };
  // The document without a session at each zoom, and where its origin sits.
  std::vector<QImage> references;
  std::vector<QPoint> origins;
  for (const auto zoom : zooms) {
    view_at(zoom);
    references.push_back(session.canvas->grab().toImage().convertToFormat(QImage::Format_ARGB32));
    origins.push_back(session.canvas->widget_position_for_document_point(QPoint(0, 0)));
    if (zoom == zooms[1]) {
      save_widget_artifact("tcs_issue707_zoomed_out_no_session", *session.canvas);
    }
  }
  view_at(1.0);

  const auto flash_time = QApplication::cursorFlashTime();
  QApplication::setCursorFlashTime(0);
  auto* editor = open_session(session.window, *session.canvas, *calibri);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    QApplication::setCursorFlashTime(flash_time);
    return;
  }
  const auto frame_at_100 = editor->geometry();
  std::printf("  frame at 100%%: %dx%d\n", frame_at_100.width(), frame_at_100.height());
  save_widget_artifact("tcs_issue707_session_100", *session.canvas);

  // Every check is recorded and reported at the end, so the captures cover all zooms.
  bool all_held = true;
  const auto expect = [&](bool held, const char* what) {
    if (!held) {
      all_held = false;
      std::printf("    did not hold: %s\n", what);
    }
  };
  for (std::size_t index = 0; index < zooms.size(); ++index) {
    const auto zoom = zooms[index];
    view_at(zoom);
    expect(live_editor(*session.canvas) == editor, "same session");
    const auto frame = editor->geometry();
    const auto grab = session.canvas->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    if (index == 1) {
      save_widget_artifact("tcs_issue707_zoomed_out_session", *session.canvas);
    }
    const auto origin = session.canvas->widget_position_for_document_point(QPoint(0, 0));
    std::printf("  zoom %.3f: frame %d,%d %dx%d (100%% scaled: %.1fx%.1f)\n", zoom, frame.x(), frame.y(),
                frame.width(), frame.height(), frame_at_100.width() * zoom, frame_at_100.height() * zoom);
    // The box scales with the document: within a few pixels of its 100% size times the zoom.
    expect(frame.width() <= static_cast<int>(std::ceil(frame_at_100.width() * zoom)) + 3, "width scales down");
    // The box never gets shorter than 8 px, so it keeps a hit area at tiny zooms.
    expect(frame.height() <= std::max(8, static_cast<int>(std::ceil(frame_at_100.height() * zoom)) + 3),
           "height scales down");
    expect(frame.width() >= static_cast<int>(std::floor(frame_at_100.width() * zoom)) - 3, "width not too small");
    expect(origin == origins[index], "same view origin as the reference");
    if (origin != origins[index] || grab.size() != references[index].size()) {
      continue;
    }
    // Outside the box and its handles the canvas is the document as drawn without a session,
    // and inside it no ink of the edited text is missing.
    const auto around = frame.adjusted(-8, -8, 8, 8);
    const auto inner = frame.adjusted(2, 2, -2, -2);
    // The resize handles are opaque squares on the frame: they cover ink by design.
    std::vector<QRect> handles;
    for (auto* handle : session.canvas->findChildren<QWidget*>()) {
      if (handle->isVisible() && handle->objectName().startsWith(QStringLiteral("textBoxResizeHandle"))) {
        handles.push_back(handle->geometry());
      }
    }
    const auto on_handle = [&](int x, int y) {
      return std::any_of(handles.begin(), handles.end(), [&](const QRect& rect) { return rect.contains(x, y); });
    };
    int changed_outside = 0;
    int missing_ink_inside = 0;
    int ink_inside = 0;
    for (int y = 0; y < grab.height(); ++y) {
      for (int x = 0; x < grab.width(); ++x) {
        const QColor seen = grab.pixelColor(x, y);
        const QColor expected = references[index].pixelColor(x, y);
        if (!around.contains(x, y)) {
          if (std::abs(seen.red() - expected.red()) > 8 || std::abs(seen.green() - expected.green()) > 8 ||
              std::abs(seen.blue() - expected.blue()) > 8) {
            ++changed_outside;
          }
        } else if (inner.contains(x, y) && !on_handle(x, y) && expected.lightness() < 128) {
          ++ink_inside;
          if (seen.lightness() > 200) {
            ++missing_ink_inside;
          }
        }
      }
    }
    std::printf("    pixels changed outside the box: %d; ink inside %d, missing %d\n", changed_outside, ink_inside,
                missing_ink_inside);
    expect(changed_outside == 0, "canvas unchanged outside the box");
    if (zoom >= 0.25) {
      expect(ink_inside > 10, "the edited text has ink in the box");
    }
    expect(missing_ink_inside == 0, "no ink missing in the box");
  }

  // Back at 100% the box is the size it started at: zooming out must not have widened it.
  view_at(1.0);
  const auto frame_back = editor->geometry();
  std::printf("  frame back at 100%%: %dx%d\n", frame_back.width(), frame_back.height());
  expect(std::abs(frame_back.width() - frame_at_100.width()) <= 1, "width back at 100%");
  expect(std::abs(frame_back.height() - frame_at_100.height()) <= 1, "height back at 100%");
  CHECK(all_held);
  QApplication::setCursorFlashTime(flash_time);
  commit_session(*session.canvas);
}

// A key the way the keyboard sends it: through the shortcut check first, then to the widget.
void session_key(patchy::ui::CanvasWidget& canvas, QWidget& target, Qt::Key key,
                 Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  QTest::keyClick(&target, key, modifiers);
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(canvas, 1000);
}

// GitHub issue 806: Ctrl+Z inside a text edit moved the caret and left the typed space. Each
// keystroke ran Patchy's own format syncs on the editor's document, and every one of them added
// a step to the editor's undo list, so Undo took those back first. Undo and Redo now step
// through the typing itself: by key, from Edit > Undo and Redo, after a caret move and after a
// zoom, and never reach the document's history behind the open session.
void ui_text_session_undo_redo_steps_through_typing() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  patchy::Document document(640, 240, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  document.add_pixel_layer("Background", solid_pixels(640, 240, patchy::PixelFormat::rgba8(), QColor(Qt::white)));
  SessionWindow session;
  open_document(session, std::move(document), QStringLiteral("Undo In A Text Edit"));
  session.window.resize(1000, 700);
  QApplication::processEvents();
  auto* canvas = session.canvas;
  require_action_by_text(session.window, QStringLiteral("Type"))->trigger();
  canvas->set_primary_color(QColor(20, 20, 20));
  QApplication::processEvents();
  if (auto* size = session.window.findChild<QDoubleSpinBox*>(QStringLiteral("textSizeSpin")); size != nullptr) {
    size->setValue(28.0);
    QApplication::processEvents();
  }
  auto* undo_action = require_action_by_text(session.window, QStringLiteral("Undo"));
  auto* redo_action = require_action_by_text(session.window, QStringLiteral("Redo"));

  bool all_held = true;
  const auto expect = [&](bool held, const char* what) {
    if (!held) {
      all_held = false;
      std::printf("    did not hold: %s\n", what);
    }
  };
  const auto show = [](const char* label, QTextEdit& editor) {
    std::printf("  %-34s '%s' caret %d, undo steps %d, redo steps %d\n", label, qPrintable(editor.toPlainText()),
                editor.textCursor().position(), editor.document()->availableUndoSteps(),
                editor.document()->availableRedoSteps());
  };

  // A new session: nothing to undo until something is typed, then Undo brings the placeholder back.
  patchy::ui::MainWindowTestAccess::add_text_at(session.window, QPoint(60, 100));
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*canvas, 1000);
  auto* editor = live_editor(*canvas);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  show("new session", *editor);
  expect(!editor->document()->isUndoAvailable(), "a new session has nothing to undo");
  session_key(*canvas, *editor, Qt::Key_H);
  show("typed h", *editor);
  expect(editor->toPlainText() == QStringLiteral("h"), "the first key replaces the placeholder");
  session_key(*canvas, *editor, Qt::Key_Z, Qt::ControlModifier);
  show("Ctrl+Z", *editor);
  expect(editor->toPlainText() == QStringLiteral("Type"), "Undo brings the placeholder back");
  expect(live_editor(*canvas) == editor, "the session is still open");
  editor->setPlainText(QStringLiteral("This is a Test"));
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*canvas, 1000);
  commit_session(*canvas);
  auto& live = patchy::ui::MainWindowTestAccess::document(session.window);
  const auto text_id = find_layer_id(std::as_const(live), [](const patchy::Layer& layer) {
    return patchy::layer_is_text(layer);
  });
  CHECK(text_id.has_value());
  if (!text_id.has_value()) {
    return;
  }
  const auto history_depth = patchy::ui::MainWindowTestAccess::active_session_undo_depth(session.window);

  // His steps: click into the line, type a space, Ctrl+Z, type it again, Ctrl+Z.
  editor = open_session(session.window, *canvas, *text_id);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  const auto original = QStringLiteral("This is a Test");
  const auto spaced = QStringLiteral("This i s a Test");
  auto cursor = editor->textCursor();
  cursor.setPosition(6);
  editor->setTextCursor(cursor);
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*canvas, 1000);
  show("session on the line", *editor);
  expect(!editor->document()->isUndoAvailable(), "an opened line has nothing to undo");
  for (int round = 1; round <= 2; ++round) {
    session_key(*canvas, *editor, Qt::Key_Space);
    show("typed a space", *editor);
    expect(editor->toPlainText() == spaced, "the space is typed");
    session_key(*canvas, *editor, Qt::Key_Z, Qt::ControlModifier);
    show("Ctrl+Z", *editor);
    expect(editor->toPlainText() == original, "one Ctrl+Z removes the space");
    expect(editor->textCursor().position() == 6, "the caret is back where the space was typed");
    if (round == 1) {
      session_key(*canvas, *editor, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
      show("Ctrl+Shift+Z", *editor);
      expect(editor->toPlainText() == spaced, "Ctrl+Shift+Z puts the space back");
      session_key(*canvas, *editor, Qt::Key_Z, Qt::ControlModifier);
      expect(editor->toPlainText() == original, "and Ctrl+Z removes it again");
    }
  }
  if (QKeySequence::keyBindings(QKeySequence::Redo).contains(QKeySequence(Qt::CTRL | Qt::Key_Y))) {
    session_key(*canvas, *editor, Qt::Key_Space);
    session_key(*canvas, *editor, Qt::Key_Z, Qt::ControlModifier);
    session_key(*canvas, *editor, Qt::Key_Y, Qt::ControlModifier);
    show("Ctrl+Y", *editor);
    expect(editor->toPlainText() == spaced, "Ctrl+Y puts the space back");
    session_key(*canvas, *editor, Qt::Key_Z, Qt::ControlModifier);
    expect(editor->toPlainText() == original, "Ctrl+Z after Ctrl+Y");
  }

  // Caret moves and a selection between the typing and the Undo add no steps of their own.
  session_key(*canvas, *editor, Qt::Key_X);
  session_key(*canvas, *editor, Qt::Key_Left);
  session_key(*canvas, *editor, Qt::Key_Left, Qt::ShiftModifier);
  session_key(*canvas, *editor, Qt::Key_Home);
  show("typed x, moved the caret", *editor);
  session_key(*canvas, *editor, Qt::Key_Z, Qt::ControlModifier);
  show("Ctrl+Z", *editor);
  expect(editor->toPlainText() == original, "one Ctrl+Z removes the x after caret moves");

  // Edit > Undo and Edit > Redo do the same thing while the session is open.
  cursor = editor->textCursor();
  cursor.setPosition(6);
  editor->setTextCursor(cursor);
  session_key(*canvas, *editor, Qt::Key_Q);
  expect(editor->toPlainText() == QStringLiteral("This iqs a Test"), "typed q");
  expect(undo_action->isEnabled(), "Edit > Undo is on while the session has a step");
  undo_action->trigger();
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*canvas, 1000);
  show("Edit > Undo", *editor);
  expect(live_editor(*canvas) == editor, "Edit > Undo keeps the session open");
  expect(editor->toPlainText() == original, "Edit > Undo removes the q");
  expect(redo_action->isEnabled(), "Edit > Redo is on after an Undo in the session");
  redo_action->trigger();
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*canvas, 1000);
  show("Edit > Redo", *editor);
  expect(editor->toPlainText() == QStringLiteral("This iqs a Test"), "Edit > Redo puts the q back");
  undo_action->trigger();
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*canvas, 1000);
  expect(editor->toPlainText() == original, "Edit > Undo again");

  // A zoom between the typing and the Undo: the step still goes, and the text keeps the size
  // the new zoom gives it.
  const auto first_pixel_size = [&] {
    const auto block = editor->document()->begin();
    return block.begin().atEnd() ? 0 : block.begin().fragment().charFormat().font().pixelSize();
  };
  const auto size_at_100 = first_pixel_size();
  session_key(*canvas, *editor, Qt::Key_W);
  canvas->set_zoom(2.0);
  QApplication::processEvents();
  settle_view(*canvas);
  const auto size_at_200 = first_pixel_size();
  session_key(*canvas, *editor, Qt::Key_Z, Qt::ControlModifier);
  show("typed w, zoomed to 200%, Ctrl+Z", *editor);
  std::printf("    letter size in the editor: %d px at 100%%, %d px at 200%%, %d px after the Undo\n", size_at_100,
              size_at_200, first_pixel_size());
  expect(editor->toPlainText() == original, "Ctrl+Z after a zoom removes the w");
  expect(size_at_200 == 2 * size_at_100, "the zoom doubled the editor's letter size");
  expect(first_pixel_size() == size_at_200, "the Undo left the letters at the zoomed size");
  session_key(*canvas, *editor, Qt::Key_Z, Qt::ControlModifier);
  session_key(*canvas, *editor, Qt::Key_Z, Qt::ControlModifier);
  show("two more Ctrl+Z", *editor);
  expect(editor->toPlainText() == original, "Undo with nothing left in the session changes nothing");
  expect(first_pixel_size() == size_at_200, "and keeps the letter size");
  expect(live_editor(*canvas) == editor, "and keeps the session open");
  expect(patchy::ui::MainWindowTestAccess::active_session_undo_depth(session.window) == history_depth,
         "the document's history is untouched behind the session");
  canvas->set_zoom(1.0);
  QApplication::processEvents();
  settle_view(*canvas);
  commit_session(*canvas);
  const auto* layer = std::as_const(live).find_layer(*text_id);
  expect(layer != nullptr && layer->metadata().at(patchy::kLayerMetadataText) == original.toStdString(),
         "the committed text is the original line");
  expect(patchy::ui::MainWindowTestAccess::active_session_undo_depth(session.window) == history_depth,
         "a session undone back to its start commits no step");
  CHECK(all_held);
}

// GitHub issue 806: a press on a canvas scroll bar ended the text edit. The bar takes no focus,
// so the press handed the keyboard to the canvas behind it, and the session read that as a
// click off. A press, drag and release on either bar now scrolls the view with the session
// open and gives the keyboard back to the text; the status bar zoom field does the same once
// its value is entered.
void ui_text_session_survives_scroll_bar_and_zoom_field() {
  SessionWindow session;
  auto* editor = open_new_text_session(session, QStringLiteral("Scroll Bar During A Text Edit"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  auto* canvas = session.canvas;
  editor->textCursor().insertText(QStringLiteral("Scroll"));  // replaces the placeholder
  QApplication::processEvents();
  (void)wait_for_text_editor_settled(*canvas, 1000);
  const auto restore_pointer = qScopeGuard([pointer = QCursor::pos()] { QCursor::setPos(pointer); });

  bool all_held = true;
  const auto expect = [&](bool held, const char* what) {
    if (!held) {
      all_held = false;
      std::printf("    did not hold: %s\n", what);
    }
  };
  // What the window system does before a press: the keyboard goes to the first widget from
  // the pressed one up that takes click focus (ui_test_support.cpp, click_widget_like_a_user).
  const auto focus_walk = [](QWidget& pressed) {
    QWidget* target = &pressed;
    while (target != nullptr && (target->focusPolicy() & Qt::ClickFocus) != Qt::ClickFocus) {
      target = target->parentWidget();
    }
    if (target != nullptr) {
      target->setFocus(Qt::MouseFocusReason);
      QApplication::processEvents();
    }
  };
  QString expected_text = QStringLiteral("Scroll");
  const auto type_into_focus = [&](Qt::Key key, QChar letter, const char* what) {
    auto* focus = QApplication::focusWidget();
    expect(focus == editor, what);
    if (focus != nullptr) {
      QTest::keyClick(focus, key);
      QApplication::processEvents();
    }
    expected_text += letter;
    expect(live_editor(*canvas) == editor && editor->toPlainText() == expected_text,
           "the key typed after it went into the text");
  };

  for (const auto* name : {"canvasHorizontalScrollBar", "canvasVerticalScrollBar"}) {
    auto* bar = canvas->findChild<QScrollBar*>(QString::fromLatin1(name));
    CHECK(bar != nullptr && bar->isVisible());
    if (bar == nullptr || !bar->isVisible()) {
      continue;
    }
    const bool horizontal = bar->orientation() == Qt::Horizontal;
    QStyleOptionSlider option;
    option.initFrom(bar);
    option.orientation = bar->orientation();
    option.minimum = bar->minimum();
    option.maximum = bar->maximum();
    option.sliderPosition = bar->sliderPosition();
    option.sliderValue = bar->value();
    option.singleStep = bar->singleStep();
    option.pageStep = bar->pageStep();
    if (horizontal) {
      option.state |= QStyle::State_Horizontal;
    }
    const auto handle = bar->style()->subControlRect(QStyle::CC_ScrollBar, &option, QStyle::SC_ScrollBarSlider, bar);
    const auto press = handle.center();
    const auto value_before = bar->value();
    const auto box_before = editor->geometry().topLeft();
    QCursor::setPos(bar->mapToGlobal(press));
    focus_walk(*bar);
    send_mouse(*bar, QEvent::MouseButtonPress, press, Qt::LeftButton, Qt::LeftButton);
    const bool open_after_press = live_editor(*canvas) == editor;
    for (int step = 1; step <= 6; ++step) {
      const auto at = press + (horizontal ? QPoint(5 * step, 0) : QPoint(0, 5 * step));
      QCursor::setPos(bar->mapToGlobal(at));
      send_mouse(*bar, QEvent::MouseMove, at, Qt::NoButton, Qt::LeftButton);
    }
    const auto release = press + (horizontal ? QPoint(30, 0) : QPoint(0, 30));
    send_mouse(*bar, QEvent::MouseButtonRelease, release, Qt::LeftButton, Qt::NoButton);
    process_events_for(50);
    const bool open_after_drag = live_editor(*canvas) == editor;
    const auto box_moved = open_after_drag ? editor->geometry().topLeft() - box_before : QPoint();
    std::printf("  %s: value %d to %d, session open after the press %d, after the drag %d, box moved (%d,%d)\n", name,
                value_before, bar->value(), open_after_press ? 1 : 0, open_after_drag ? 1 : 0, box_moved.x(),
                box_moved.y());
    expect(bar->value() > value_before, "the drag scrolled the view");
    expect(open_after_press, "the press on the bar left the session open");
    expect(open_after_drag, "the drag on the bar left the session open");
    if (!open_after_drag) {
      CHECK(all_held);
      return;
    }
    expect(horizontal ? box_moved.x() < 0 : box_moved.y() < 0, "the box followed the view");
    type_into_focus(horizontal ? Qt::Key_A : Qt::Key_B, horizontal ? QLatin1Char('a') : QLatin1Char('b'),
                    "the keyboard is back in the text after the scroll bar drag");
  }
  (void)wait_for_text_editor_settled(*canvas, 1000);
  save_widget_artifact("tcs_issue806_session_open_after_scroll_bar_drags", *canvas);

  // The status bar zoom field: a click into it, a typed value and Enter zoom the view, the
  // session stays open, and the keyboard returns to the text.
  if (auto* zoom_edit = session.window.findChild<QLineEdit*>(QStringLiteral("statusZoomEdit")); zoom_edit != nullptr) {
    const auto at = QPoint(8, zoom_edit->height() / 2);
    QCursor::setPos(zoom_edit->mapToGlobal(at));
    focus_walk(*zoom_edit);
    send_mouse(*zoom_edit, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    send_mouse(*zoom_edit, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
    process_events_for(30);
    const bool open_in_field = live_editor(*canvas) == editor;
    expect(open_in_field, "a click into the zoom field left the session open");
    if (open_in_field) {
      expect(QApplication::focusWidget() == zoom_edit, "the zoom field has the keyboard for typing a value");
      zoom_edit->selectAll();
      QTest::keyClicks(zoom_edit, QStringLiteral("150"));
      QTest::keyClick(zoom_edit, Qt::Key_Return);
      process_events_for(50);
      settle_view(*canvas);
      std::printf("  zoom field: view zoom %.3f, session open %d\n", canvas->view_zoom(),
                  live_editor(*canvas) == editor ? 1 : 0);
      expect(std::abs(canvas->view_zoom() - 1.5) < 0.001, "the typed value zoomed the view");
      expect(live_editor(*canvas) == editor, "the zoom left the session open");
      if (live_editor(*canvas) == editor) {
        type_into_focus(Qt::Key_C, QLatin1Char('c'), "the keyboard is back in the text after the zoom field");
      }
    }
  } else {
    expect(false, "the status bar zoom field exists");
  }

  if (live_editor(*canvas) == editor) {
    commit_session(*canvas);
    const auto& live = std::as_const(patchy::ui::MainWindowTestAccess::document(session.window));
    const auto text_id = find_layer_id(live, [](const patchy::Layer& layer) { return patchy::layer_is_text(layer); });
    expect(text_id.has_value() &&
               live.find_layer(*text_id)->metadata().at(patchy::kLayerMetadataText) == expected_text.toStdString(),
           "the commit holds everything typed");
  }
  CHECK(all_held);
}

// GitHub #778, follow-up 3: every pointer move anywhere in the window asked whether a scroll
// bar reached into the frameless window's resize border, and answering searched every widget
// of the window: thousands with 375 rows in the Layers panel, 1.5 ms a move, and Wayland
// delivers every motion. With a text line open the queued moves held the caret, a dragged
// selection and Escape back for seconds. The search now runs only for a pointer within the
// border (the border itself: ui_frameless_window_edges_resize).
void ui_pointer_moves_search_for_scroll_bars_only_at_the_window_border() {
  if (!patchy::ui::MainWindow::use_custom_window_chrome()) {
    patchy::test::skip("native window frame owns resize borders on this platform");
  }
  SessionWindow session;
  auto* editor = open_new_text_session(session, QStringLiteral("Pointer Moves"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  auto* canvas = session.canvas;
  const auto hover = [](QWidget& widget, QPoint position) {
    QMouseEvent event(QEvent::MouseMove, QPointF(position), QPointF(widget.mapToGlobal(position)), Qt::NoButton,
                      Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&widget, &event);
  };
  const auto searches_before = patchy::ui::window_scroll_bar_searches_for_testing();
  for (int move = 0; move < 60; ++move) {
    hover(*canvas, QPoint(200 + move * 6, 300 + move * 2));
  }
  for (int move = 0; move < 20; ++move) {
    hover(*editor->viewport(), QPoint(4 + move * 3, editor->viewport()->height() / 2));
  }
  if (auto* layer_list = session.window.findChild<QListWidget*>(QStringLiteral("layerList")); layer_list != nullptr) {
    for (int move = 0; move < 20; ++move) {
      hover(*layer_list->viewport(), QPoint(20 + move * 2, 10 + move));
    }
  }
  const auto away_from_border = patchy::ui::window_scroll_bar_searches_for_testing() - searches_before;
  // Within the border the question is still asked.
  hover(session.window, QPoint(2, session.window.height() / 2));
  const auto at_border = patchy::ui::window_scroll_bar_searches_for_testing() - searches_before - away_from_border;
  std::printf("  widget searches for scroll bars: %llu for 100 moves inside the window, %llu for one at its edge\n",
              static_cast<unsigned long long>(away_from_border), static_cast<unsigned long long>(at_border));
  CHECK(away_from_border == 0U);
  CHECK(at_border >= 1U);
  hover(*canvas, QPoint(300, 300));  // back inside: the edge's resize cursor goes
  commit_session(*canvas);
}

}  // namespace

std::vector<patchy::test::TestCase> text_canvas_session_tests() {
  return {
      {"ui_pointer_moves_search_for_scroll_bars_only_at_the_window_border",
       ui_pointer_moves_search_for_scroll_bars_only_at_the_window_border},
      {"ui_text_session_undo_redo_steps_through_typing", ui_text_session_undo_redo_steps_through_typing},
      {"ui_text_session_survives_scroll_bar_and_zoom_field", ui_text_session_survives_scroll_bar_and_zoom_field},
      {"ui_scrub_moves_coalesce_to_the_latest_position", ui_scrub_moves_coalesce_to_the_latest_position},
      {"ui_text_size_scrub_during_edit_follows_the_latest_move",
       ui_text_size_scrub_during_edit_follows_the_latest_move},
      {"ui_text_held_enter_relayouts_each_repeat", ui_text_held_enter_relayouts_each_repeat},
      {"ui_text_caret_stays_visible_after_spaces_at_a_right_edge",
       ui_text_caret_stays_visible_after_spaces_at_a_right_edge},
      {"ui_text_session_end_rebuilds_only_the_edited_row", ui_text_session_end_rebuilds_only_the_edited_row},
      {"ui_text_wheel_over_the_editor_moves_the_canvas", ui_text_wheel_over_the_editor_moves_the_canvas},
      {"ui_text_escape_drops_the_untouched_placeholder", ui_text_escape_drops_the_untouched_placeholder},
      {"ui_text_box_outline_shows_on_unrotated_text", ui_text_box_outline_shows_on_unrotated_text},
      {"ui_text_caret_spans_the_drawn_line", ui_text_caret_spans_the_drawn_line},
      {"ui_text_edit_frame_follows_zoom_out", ui_text_edit_frame_follows_zoom_out},
      {"ui_text_session_stays_off_the_rulers_and_scroll_bars", ui_text_session_stays_off_the_rulers_and_scroll_bars},
      {"ui_text_size_points_round_trip_at_common_resolutions", ui_text_size_points_round_trip_at_common_resolutions},
      {"ui_text_size_field_keeps_typed_points", ui_text_size_field_keeps_typed_points},
      {"ui_rotated_psd_box_text_edit_keeps_transform", ui_rotated_psd_box_text_edit_keeps_transform},
      {"ui_psd_frame_box_text_turns_off_the_frame_path", ui_psd_frame_box_text_turns_off_the_frame_path},
      {"ui_text_rotate_sample_edits_keep_transform_if_available",
       ui_text_rotate_sample_edits_keep_transform_if_available},
  };
}
