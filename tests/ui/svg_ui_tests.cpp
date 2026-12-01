#include <QMimeData>
#include <QAbstractButton>
#include <QClipboard>
#include <QPushButton>
#include <QStatusBar>


#include "formats/bmp_document_io.hpp"
#include "formats/aseprite_document_io.hpp"
#include "formats/ico_document_io.hpp"
#include "formats/tga_document_io.hpp"
#include "ui/app_settings.hpp"
#include "psd/psd_document_io.hpp"
#include <QByteArray>
#include <QIODevice>
#include <algorithm>
#include <atomic>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include "ui_test_access.hpp"
// SVG import/export UI coverage: editable-layer opens, the main-thread text
// render pass, data-URI images, save-a-copy semantics, and export/reimport
// visual parity (QSvgRenderer doubles as an independent reference renderer).
#include "core/layer_metadata.hpp"
#include "core/smart_object.hpp"
#include "core/vector_shape.hpp"
#include "formats/svg_document_io.hpp"
#include "render/compositor.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/custom_shape_library.hpp"
#include "ui/main_window.hpp"
#include "ui/smart_object_render.hpp"
#include "local_psd_fixtures.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/ui_test_access.hpp"
#include "ui_test_support.hpp"
#include "unicode_path_names.hpp"
#include "ui/qt_paths.hpp"
#include <QApplication>
#include <QBuffer>
#include <QColor>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QMessageBox>
#include <QPainter>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QTimer>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

using patchy::test::ui::find_top_level_dialog;
using patchy::test::ui::save_widget_artifact;
using patchy::test::ui::SettingsValueRestorer;
using patchy::test::ui::show_window;
using patchy::test::ui::guarded;

QString committed_svg_fixture(const char* name) {
  return QString::fromStdWString(patchy::test::committed_format_fixture_path("svg", name).wstring());
}

const patchy::Layer* find_layer_named(const std::vector<patchy::Layer>& layers, const QString& name) {
  for (const auto& layer : layers) {
    if (QString::fromStdString(layer.name()) == name) {
      return &layer;
    }
    if (const auto* nested = find_layer_named(layer.children(), name); nested != nullptr) {
      return nested;
    }
  }
  return nullptr;
}

QImage flatten_to_qimage(const patchy::Document& document) {
  const auto pixels = patchy::Compositor().flatten_rgb8(document);
  QImage image(pixels.width(), pixels.height(), QImage::Format_RGB888);
  for (int y = 0; y < pixels.height(); ++y) {
    std::memcpy(image.scanLine(y), pixels.row(y).data(), static_cast<std::size_t>(pixels.width()) * 3U);
  }
  return image;
}

double mean_rgb_delta(const QImage& a, const QImage& b) {
  CHECK(a.size() == b.size());
  double total = 0.0;
  for (int y = 0; y < a.height(); ++y) {
    for (int x = 0; x < a.width(); ++x) {
      const auto ca = a.pixelColor(x, y);
      const auto cb = b.pixelColor(x, y);
      total += std::abs(ca.red() - cb.red()) + std::abs(ca.green() - cb.green()) + std::abs(ca.blue() - cb.blue());
    }
  }
  return total / (static_cast<double>(a.width()) * a.height() * 3.0);
}

void ui_svg_open_creates_editable_shape_layers() {
  const auto path = committed_svg_fixture("basic-shapes.svg");
  CHECK(QFileInfo::exists(path));
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();

  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.width() == 240 && document.height() == 160);
  // Bottom-to-top: Backdrop first, Kite last (SVG paint order = layers() order).
  CHECK(document.layers().size() == 6);
  CHECK(document.layers().front().name() == "Backdrop");
  CHECK(document.layers().back().name() == "Kite");
  const auto* cluster = find_layer_named(document.layers(), QStringLiteral("Cluster"));
  CHECK(cluster != nullptr && cluster->kind() == patchy::LayerKind::Group);
  CHECK(cluster->children().size() == 3);
  CHECK(std::abs(cluster->opacity() - 0.85F) < 0.001F);
  const auto* backdrop = find_layer_named(document.layers(), QStringLiteral("Backdrop"));
  CHECK(backdrop != nullptr && patchy::layer_is_vector_shape(*backdrop));
  CHECK(backdrop->vector_shape()->fill.kind == patchy::VectorFillKind::Gradient);
  const auto* dot = find_layer_named(document.layers(), QStringLiteral("Dot"));
  CHECK(dot != nullptr);
  CHECK(!dot->vector_shape()->origination.empty());
  CHECK(dot->vector_shape()->origination.front().kind == patchy::LiveShapeKind::Ellipse);
  CHECK(dot->vector_shape()->stroke.enabled);  // the .badge class stroke applied

  save_widget_artifact("svg_basic_shapes_import", *patchy::ui::MainWindowTestAccess::canvas(window));
}

void ui_svg_import_render_matches_qsvg() {
  const auto path = committed_svg_fixture("basic-shapes.svg");
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);

  QSvgRenderer reference_renderer(path);
  CHECK(reference_renderer.isValid());
  QImage reference(document.width(), document.height(), QImage::Format_RGB888);
  reference.fill(Qt::black);  // the compositor's uncovered background
  {
    QPainter painter(&reference);
    reference_renderer.render(&painter, QRectF(0, 0, document.width(), document.height()));
  }
  const auto composite = flatten_to_qimage(document);
  // Independent renderers with different AA and gradient easing: assert the
  // pictures agree in the mean, not per pixel.
  const auto delta = mean_rgb_delta(composite, reference);
  if (delta >= 14.0) {
    fprintf(stderr, "[svg] qsvg cross-check mean delta %f\n", delta);
  }
  CHECK(delta < 14.0);
}

void ui_svg_text_import_positions_baseline() {
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("text.svg"));
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"480\" height=\"120\">"
        "<text id=\"Start\" x=\"240\" y=\"50\" font-family=\"Arial\" font-size=\"24\" fill=\"#000000\">StartHere</text>"
        "<text id=\"Mid\" x=\"240\" y=\"90\" text-anchor=\"middle\" font-family=\"Arial\" font-size=\"24\" "
        "fill=\"#cc0000\">MiddleHere</text>"
        "</svg>");
  }
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.layers().size() == 2);

  const auto* start = find_layer_named(document.layers(), QStringLiteral("Start"));
  const auto* middle = find_layer_named(document.layers(), QStringLiteral("Mid"));
  CHECK(start != nullptr && middle != nullptr);
  CHECK(patchy::layer_is_text(*start));  // Pixel kind + patchy.text metadata
  // Rendered by the post-open pass: pixels exist and the markers are gone.
  CHECK(!std::as_const(*start).pixels().empty());
  CHECK(!start->metadata().contains(patchy::kLayerMetadataSvgPendingText));
  // A start-anchored baseline at x=240 puts the layer's left edge at 240; the
  // baseline sits font-ascent above y=50 (loose bands: font metrics differ
  // slightly across machines).
  CHECK(start->bounds().x >= 235 && start->bounds().x <= 245);
  CHECK(start->bounds().y >= 20 && start->bounds().y <= 35);
  // A middle-anchored run centers on x=240.
  const auto center = middle->bounds().x + middle->bounds().width / 2;
  CHECK(center >= 232 && center <= 248);
  CHECK(middle->bounds().y >= 60 && middle->bounds().y <= 75);
}

// The row just below the first glyph's stem: where its baseline was drawn. Only the
// leftmost ink columns count, so glyphs from a fallback font do not move it.
int first_stem_bottom(const patchy::Layer& layer) {
  const auto& pixels = std::as_const(layer).pixels();
  for (int left = 0; left < pixels.width(); ++left) {
    int bottom = -1;
    for (int x = left; x < std::min(left + 6, static_cast<int>(pixels.width())); ++x) {
      for (int y = 0; y < pixels.height(); ++y) {
        if (pixels.pixel(x, y)[3] >= 128) {
          bottom = std::max(bottom, y);
        }
      }
    }
    bool starts_here = false;
    for (int y = 0; y < pixels.height() && !starts_here; ++y) {
      starts_here = pixels.pixel(left, y)[3] >= 128;
    }
    if (starts_here) {
      return layer.bounds().y + bottom + 1;
    }
  }
  return -1000;
}

// GitHub #760: the height came from the requested family's ascent as Qt resolves it, while
// the render draws a missing family in Patchy's stand-in for its type. Neither missing name
// can be installed. The "Mono" one is drawn in a typewriter face where Qt alone would take
// its default one, so the two ascents differ; the other usually gets one face both ways.
// Whichever face draws, an H stands on the baseline the file asks for.
void ui_svg_text_with_a_missing_font_sits_on_its_baseline() {
  patchy::test::register_test_fonts(patchy::test::TestFontRole::CourierNew);
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("missing.svg"));
  struct Case {
    const char* name;
    const char* attributes;
    int baseline;
  };
  const std::array<Case, 6> cases{{{"Plain", "", 80},
                                   {"Bold", "font-weight=\"bold\"", 160},
                                   {"Italic", "font-style=\"italic\"", 240},
                                   {"Middle", "text-anchor=\"middle\"", 320},
                                   {"End", "text-anchor=\"end\"", 400},
                                   // The circled dot comes from a fallback font with its own ascent.
                                   {"Mixed", "data-mixed=\"1\"", 480}}};
  const auto write = [&](const QByteArray& family) {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"800\" height=\"520\">");
    for (const auto& item : cases) {
      file.write(QByteArray("<text id=\"") + item.name + "\" x=\"400\" y=\"" + QByteArray::number(item.baseline) +
                 "\" font-family=\"" + family + "\" font-size=\"60\" " + item.attributes + ">HEH" +
                 (QByteArray(item.name) == "Mixed" ? "\xE2\x8A\x99" : "") + "</text>");
    }
    file.write("</svg>");
  };
  // How far the requested family's own ascent is from the baseline that was drawn.
  double ascent_gap = 0.0;
  const auto check_baselines = [&](const char* label, const char* family) {
    patchy::ui::MainWindow window;
    show_window(window);
    patchy::ui::MainWindowTestAccess::open_document_path(window, path);
    QApplication::processEvents();
    const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
    bool all_on_baseline = true;
    for (const auto& item : cases) {
      const auto* layer = find_layer_named(document.layers(), QString::fromLatin1(item.name));
      CHECK(layer != nullptr);
      const auto bottom = first_stem_bottom(*layer);
      fprintf(stderr, "[svg text] %s %s: bounds %d, %d %dx%d, stem ends at %d, baseline %d\n", label, item.name,
              layer->bounds().x, layer->bounds().y, layer->bounds().width, layer->bounds().height, bottom,
              item.baseline);
      all_on_baseline = all_on_baseline && std::abs(bottom - item.baseline) <= 1;
    }
    const auto* plain = find_layer_named(document.layers(), QStringLiteral("Plain"));
    const auto stored = plain->metadata().find(patchy::kLayerMetadataTextFirstBaseline);
    CHECK(stored != plain->metadata().end());
    QFont requested(QString::fromLatin1(family));
    requested.setPixelSize(60);
    ascent_gap = std::abs(QFontMetricsF(requested).ascent() - QString::fromStdString(stored->second).toDouble());
    fprintf(stderr, "[svg text] %s: the requested family's ascent is %.2f px from the drawn baseline\n", label,
            ascent_gap);
    save_widget_artifact(std::string("svg_text_baseline_") + label, window);
    return all_on_baseline;
  };
  write("Patchy Missing 760 Mono");
  const bool missing_mono = check_baselines("missing_mono", "Patchy Missing 760 Mono");
  const double mono_gap = ascent_gap;
  write("Patchy Missing Face 760");
  const bool missing_sans = check_baselines("missing_sans", "Patchy Missing Face 760");
  write("Arial");
  const bool arial = check_baselines("arial", "Arial");
#if defined(Q_OS_WIN)
  CHECK(mono_gap > 2.0);  // else the mono case proves nothing
#else
  (void)mono_gap;  // the stand-in and Qt's default can share metrics there
#endif
  CHECK(missing_mono);
  CHECK(missing_sans);
  CHECK(arial);
}

constexpr const char* kMarkedLineSvg =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"60\" height=\"40\">"
    "<marker id=\"tip\" markerUnits=\"userSpaceOnUse\" markerWidth=\"12\" markerHeight=\"12\" refY=\"6\" "
    "orient=\"auto\"><path d=\"M0 0L12 6L0 12Z\" fill=\"#d92323\"/></marker>"
    "<path id=\"Arrow\" d=\"M10 20H40\" fill=\"none\" stroke=\"#142b70\" stroke-width=\"2\" "
    "marker-end=\"url(#tip)\"/></svg>";

void ui_svg_paste_keeps_a_line_and_its_arrowhead_together() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layers_before = document.layers().size();
  QApplication::clipboard()->setText(QString::fromLatin1(kMarkedLineSvg));
  patchy::ui::MainWindowTestAccess::paste_clipboard(window);
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_before + 1);
  const auto* arrow = find_layer_named(std::as_const(document).layers(), QStringLiteral("Arrow"));
  CHECK(arrow != nullptr && arrow->kind() == patchy::LayerKind::Group && arrow->children().size() == 2);
  for (const auto& child : arrow->children()) {
    CHECK(patchy::layer_is_vector_shape(child));
    CHECK(!child.pixels().empty() && document.find_layer(child.id()) != nullptr);
  }
  const auto pixel = flatten_to_qimage(document).pixelColor(44, 20);
  CHECK(pixel.red() == 0xD9 && pixel.green() == 0x23);
  QApplication::clipboard()->clear();
}

void ui_svg_custom_shape_includes_arrowheads() {
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("marked-line.svg"));
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(kMarkedLineSvg);
  }
  patchy::ui::MainWindow window;
  show_window(window);
  CHECK(patchy::ui::MainWindowTestAccess::define_custom_shape_from_svg_path(window, path));
  auto& library = patchy::ui::MainWindowTestAccess::custom_shape_library(window);
  const patchy::ui::CustomShapeLibraryEntry* imported = nullptr;
  for (const auto& entry : library.entries()) {
    if (entry.name == QStringLiteral("marked-line")) {
      imported = &entry;
    }
  }
  CHECK(imported != nullptr);
  const auto subpaths = imported->path.subpaths;
  library.remove_shape(imported->storage_id);  // before the checks, so a failure leaves nothing behind
  // The line and its arrowhead, 42 units wide together, each its own shape group.
  CHECK(subpaths.size() == 2 && subpaths[0].shape_group != subpaths[1].shape_group);
  CHECK(!subpaths[0].closed && subpaths[1].closed && subpaths[1].anchors.size() >= 3);
  CHECK(std::abs(subpaths[1].anchors[1].anchor_x - 1.0) < 1e-6);
  CHECK(std::abs(subpaths[1].anchors[0].anchor_x - 30.0 / 42.0) < 1e-6);
}

// The reporter's file against headless Chrome's render of it. Neither may be
// redistributed, so both stay in local-test-fixtures; svg_marker_tests.cpp and the
// tests above cover the same ground without them.
void ui_svg_induction_motor_matches_chrome_if_available() {
  const auto svg_path = patchy::test::local_format_fixture_path("svg", "issue-760/induction_motor_editable.svg");
  const auto reference_path = patchy::test::local_format_fixture_path("svg", "issue-760/reference-chrome.png");
  patchy::test::skip_unless_exists(svg_path);
  patchy::test::skip_unless_exists(reference_path);
  const auto reference = QImage(patchy::ui::to_qstring(reference_path)).convertToFormat(QImage::Format_RGB888);
  CHECK(!reference.isNull());
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, patchy::ui::to_qstring(svg_path));
  QApplication::processEvents();
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  const auto render = flatten_to_qimage(document);
  patchy::test::ui::save_image_artifact("svg_induction_motor", render);
  CHECK(render.size() == reference.size());
  CHECK(document.layers().size() == 74);
  std::array<int, 3> colors{};  // red, blue, black
  int folders = 0;
  for (const auto& layer : document.layers()) {
    if (layer.kind() != patchy::LayerKind::Group) {
      continue;
    }
    ++folders;
    CHECK(layer.children().size() == 2);
    const auto& head = layer.children()[1];
    CHECK(head.name() == "End Marker" && head.vector_mask() == nullptr);
    const auto color = head.vector_shape()->fill.color;
    ++colors[color.red == 0xD9 ? 0 : color.blue == 0x70 ? 1 : 2];
    const auto bounds = head.bounds();
    const QRect area = QRect(bounds.x - 4, bounds.y - 4, bounds.width + 8, bounds.height + 8) & render.rect();
    const auto delta = mean_rgb_delta(render.copy(area), reference.copy(area));
    fprintf(stderr, "[svg motor] arrowhead at %d, %d: mean delta %.2f\n", bounds.x, bounds.y, delta);
    CHECK(delta < 4.0);
  }
  CHECK(folders == 18);
  CHECK((colors == std::array<int, 3>{11, 3, 4}));
}

void ui_svg_data_uri_image_round_trip() {
  // Build the data URI from a real QImage so the fixture never depends on
  // hand-typed base64.
  QImage source(8, 6, QImage::Format_RGBA8888);
  source.fill(QColor(30, 200, 90, 255));
  QByteArray png_bytes;
  {
    QBuffer buffer(&png_bytes);
    buffer.open(QIODevice::WriteOnly);
    CHECK(source.save(&buffer, "PNG"));
  }
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("image.svg"));
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40\" height=\"30\">"
               "<image id=\"Photo\" x=\"4\" y=\"5\" width=\"16\" height=\"12\" href=\"data:image/png;base64,");
    file.write(png_bytes.toBase64());
    file.write("\"/></svg>");
  }
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto* photo = find_layer_named(document.layers(), QStringLiteral("Photo"));
  CHECK(photo != nullptr);
  CHECK(!photo->metadata().contains(patchy::kLayerMetadataSvgPendingImage));
  CHECK(photo->bounds().x == 4 && photo->bounds().y == 5);
  CHECK(photo->bounds().width == 16 && photo->bounds().height == 12);
  const auto& pixels = std::as_const(*photo).pixels();
  CHECK(!pixels.empty());
  const auto* sample = pixels.pixel(8, 6);
  CHECK(sample[0] == 30 && sample[1] == 200 && sample[2] == 90 && sample[3] == 255);
}

QString read_text_file(const QString& path) {
  QFile file(path);
  CHECK(file.open(QIODevice::ReadOnly));
  return QString::fromUtf8(file.readAll());
}

// Arms a one-shot watcher for the two dialogs an SVG save must NOT show for a
// shape-only document: the flatten warning and the Save As redirect. Either one
// is dismissed (Cancel / close) so a regression fails instead of hanging.
struct UnexpectedSaveDialogs {
  bool flatten_prompt{false};
  bool save_as_dialog{false};
  void arm() {
    QTimer::singleShot(0, [this] {
      if (auto* box = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("flattenLayersMessageBox")))) {
        flatten_prompt = true;
        box->button(QMessageBox::Cancel)->click();
      }
      if (auto* dialog = find_top_level_dialog(QStringLiteral("saveAsFileDialog"))) {
        save_as_dialog = true;
        dialog->reject();
      }
    });
  }
};

// A shape-only SVG (three folders' worth of shapes, gradients, strokes, a
// pass-through group) holds every layer as vectors, so Save is a real save: no
// flatten warning, no Save As redirect, no save-a-copy, no <image> in the file,
// and the file reopens editable.
void ui_svg_shape_only_save_writes_vectors_without_warning() {
  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto path = temp.filePath(QStringLiteral("shapes.svg"));
  CHECK(QFile::copy(committed_svg_fixture("basic-shapes.svg"), path));
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.layers().size() == 6U);
  CHECK(patchy::svg::DocumentIo::baked_content(std::as_const(document)).empty());

  // Recolor a shape so the rewritten file is distinguishable from the fixture.
  const auto* dot_view = find_layer_named(document.layers(), QStringLiteral("Dot"));
  CHECK(dot_view != nullptr && patchy::layer_is_vector_shape(*dot_view));
  auto* dot = document.find_layer(dot_view->id());
  CHECK(dot != nullptr);
  {
    auto content = *dot->vector_shape();
    content.fill.kind = patchy::VectorFillKind::Solid;
    content.fill.color = patchy::RgbColor{0x12, 0x34, 0x56};
    dot->set_vector_shape(std::move(content));
  }
  patchy::ui::MainWindowTestAccess::canvas(window)->document_changed();

  UnexpectedSaveDialogs dialogs;
  dialogs.arm();
  CHECK(patchy::ui::MainWindowTestAccess::save_document(window));  // plain Save, in place
  QApplication::processEvents();
  CHECK(!dialogs.flatten_prompt);
  CHECK(!dialogs.save_as_dialog);
  CHECK(QFileInfo(patchy::ui::MainWindowTestAccess::active_session_path(window)) == QFileInfo(path));
  CHECK(!patchy::ui::MainWindowTestAccess::active_session_is_modified(window));
  const auto text = read_text_file(path);
  CHECK(text.contains(QStringLiteral("#123456")));
  CHECK(!text.contains(QStringLiteral("<image")));

  // The rewritten file reopens with its vector structure intact.
  patchy::ui::MainWindow reopened_window;
  show_window(reopened_window);
  patchy::ui::MainWindowTestAccess::open_document_path(reopened_window, path);
  QApplication::processEvents();
  auto& reopened = patchy::ui::MainWindowTestAccess::document(reopened_window);
  const auto* reopened_dot = find_layer_named(reopened.layers(), QStringLiteral("Dot"));
  CHECK(reopened_dot != nullptr && patchy::layer_is_vector_shape(*reopened_dot));
  CHECK(!reopened_dot->vector_shape()->origination.empty());
  CHECK(reopened_dot->vector_shape()->fill.color.red == 0x12 && reopened_dot->vector_shape()->fill.color.blue == 0x56);

  // And the composited pictures agree closely (same renderer both sides).
  const auto delta = mean_rgb_delta(flatten_to_qimage(document), flatten_to_qimage(reopened));
  if (delta >= 3.0) {
    fprintf(stderr, "[svg] save/reopen mean delta %f\n", delta);
  }
  CHECK(delta < 3.0);
}

// A text layer bakes into an <image>, so that save still warns, names the text
// layer, and keeps Photoshop's save-a-copy semantics (the session stays on the
// original file).
void ui_svg_save_with_text_layer_warns_and_names_it() {
  const auto fixture = committed_svg_fixture("basic-shapes.svg");
  patchy::ui::MainWindow window;
  show_window(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, fixture);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  {
    patchy::PixelBuffer pixels(20, 10, patchy::PixelFormat::rgba8());
    pixels.clear(255);
    patchy::Layer text(document.allocate_layer_id(), "Headline", std::move(pixels));
    text.set_bounds(patchy::Rect{4, 4, 20, 10});
    text.metadata()[patchy::kLayerMetadataText] = "Headline";
    document.add_layer(std::move(text));
  }
  patchy::ui::MainWindowTestAccess::canvas(window)->document_changed();
  {
    const auto baked = patchy::svg::DocumentIo::baked_content(std::as_const(document));
    CHECK(baked.size() == 1U && baked.front().kind == patchy::svg::BakedContentKind::TextLayer);
  }

  QTemporaryDir temp;
  CHECK(temp.isValid());
  const auto out_path = temp.filePath(QStringLiteral("with-text.svg"));
  bool prompt_seen = false;
  QTimer::singleShot(0, guarded([&prompt_seen] {
    auto* box = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("flattenLayersMessageBox")));
    CHECK(box != nullptr);
    if (box == nullptr) {
      return;
    }
    // The SVG wording promises vectors stay vectors and names what bakes.
    CHECK(box->text().contains(QStringLiteral("SVG keeps shape layers as vectors")));
    CHECK(box->text().contains(QStringLiteral("text layer \"Headline\"")));
    prompt_seen = true;
    box->button(QMessageBox::Save)->click();
  }));
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, out_path, patchy::ui::ImageSaveOptions{}));
  CHECK(prompt_seen);
  const auto text = read_text_file(out_path);
  CHECK(text.contains(QStringLiteral("<image")));
  CHECK(text.contains(QStringLiteral("<rect")));  // the shapes are still vectors
  // Save-a-copy: the session keeps pointing at the original file.
  CHECK(patchy::ui::MainWindowTestAccess::active_session_path(window) == fixture);
}

void ui_svg_paste_creates_shape_layers() {
  patchy::ui::MainWindow window;
  show_window(window);  // the historical 1024x768 startup document
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layers_before = document.layers().size();
  QApplication::clipboard()->setText(QStringLiteral(
      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"60\" height=\"40\">"
      "<rect id=\"PastedRect\" x=\"10\" y=\"8\" width=\"30\" height=\"20\" fill=\"#00aa55\"/>"
      "</svg>"));
  patchy::ui::MainWindowTestAccess::paste_clipboard(window);
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_before + 1);
  const auto* pasted = find_layer_named(document.layers(), QStringLiteral("PastedRect"));
  CHECK(pasted != nullptr);
  CHECK(patchy::layer_is_vector_shape(*pasted));
  CHECK(!pasted->vector_shape()->origination.empty());
  CHECK(pasted->vector_shape()->fill.color.green == 0xAA);
  QApplication::clipboard()->clear();
}

void ui_svg_copy_as_svg_round_trips_shape_layer() {
  patchy::ui::MainWindow window;
  show_window(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  QApplication::clipboard()->setText(QStringLiteral(
      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"1024\" height=\"768\">"
      "<rect id=\"CopyRect\" x=\"40\" y=\"30\" width=\"120\" height=\"80\" fill=\"#3366cc\"/>"
      "</svg>"));
  patchy::ui::MainWindowTestAccess::paste_clipboard(window);
  QApplication::processEvents();
  const auto* pasted = find_layer_named(document.layers(), QStringLiteral("CopyRect"));
  CHECK(pasted != nullptr && patchy::layer_is_vector_shape(*pasted));
  const auto pasted_bounds = pasted->bounds();
  CHECK(document.active_layer_id() == pasted->id());

  // Copy as SVG puts image/svg+xml plus the text form on the clipboard.
  patchy::test::ui::require_action(window, "editCopySvgAction")->trigger();
  QApplication::processEvents();
  const auto* mime = QApplication::clipboard()->mimeData();
  CHECK(mime != nullptr && mime->hasFormat(QStringLiteral("image/svg+xml")));
  CHECK(mime != nullptr && mime->text().contains(QStringLiteral("<rect")) &&
        mime->text().contains(QStringLiteral("CopyRect")));
  CHECK(window.statusBar()->currentMessage().startsWith(QStringLiteral("Copied 1 layer")));

  // Deleting the layer and pasting brings it back in place, still a shape.
  patchy::test::ui::require_action(window, "layerDeleteAction")->trigger();
  QApplication::processEvents();
  CHECK(find_layer_named(document.layers(), QStringLiteral("CopyRect")) == nullptr);
  patchy::ui::MainWindowTestAccess::paste_clipboard(window);
  QApplication::processEvents();
  const auto* repasted = find_layer_named(document.layers(), QStringLiteral("CopyRect"));
  CHECK(repasted != nullptr && patchy::layer_is_vector_shape(*repasted));
  CHECK(repasted != nullptr && repasted->bounds().x == pasted_bounds.x && repasted->bounds().y == pasted_bounds.y);
  QApplication::clipboard()->clear();
}

void ui_svg_define_custom_shape_from_file() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto fixture = committed_svg_fixture("basic-shapes.svg");
  CHECK(patchy::ui::MainWindowTestAccess::define_custom_shape_from_svg_path(window, fixture));
  auto& library = patchy::ui::MainWindowTestAccess::custom_shape_library(window);
  const patchy::ui::CustomShapeLibraryEntry* imported = nullptr;
  for (const auto& entry : library.entries()) {
    if (entry.name == QStringLiteral("basic-shapes")) {
      imported = &entry;
    }
  }
  CHECK(imported != nullptr);
  CHECK(!imported->path.subpaths.empty());
  // Unit-box normalized geometry, holes preserved as Subtract groups.
  const auto bounds = imported->path.bounds();
  CHECK(bounds.has_value());
  CHECK(bounds->right - bounds->left <= 1.0001 && bounds->bottom - bounds->top <= 1.0001);
  library.remove_shape(imported->storage_id);  // keep repeated runs clean
}

void ui_custom_shape_svg_import_reads_unicode_paths() {
  // custom_shape_path_from_svg_file backs Define Custom Shape from SVG File
  // and the Custom Shapes manager's Import (GitHub issue 486).
  const auto fixture = patchy::test::committed_format_fixture_path("svg", "basic-shapes.svg");
  const auto dir = std::filesystem::absolute(patchy::test::unicode_artifact_dir(u8"custom-shape-svg"));
  for (const auto stem : patchy::test::kUnicodePathStems) {
    auto target = dir / patchy::test::unicode_path_piece(stem);
    target += ".svg";
    std::filesystem::copy_file(fixture, target, std::filesystem::copy_options::overwrite_existing);
    QString error;
    const auto shape = patchy::ui::custom_shape_path_from_svg_file(patchy::ui::to_qstring(target), error);
    CHECK(shape.has_value());
    CHECK(error.isEmpty());
    if (shape.has_value()) {
      const auto bounds = shape->bounds();
      CHECK(bounds.has_value() && bounds->right - bounds->left <= 1.0001 && bounds->bottom - bounds->top <= 1.0001);
    }
  }
  QString error;
  CHECK(!patchy::ui::custom_shape_path_from_svg_file(patchy::ui::to_qstring(dir / "missing.svg"), error).has_value());
  CHECK(!error.isEmpty());
}

void ui_svg_place_creates_smart_object() {
  patchy::ui::MainWindow window;
  show_window(window);
  const auto fixture = committed_svg_fixture("basic-shapes.svg");
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto layers_before = document.layers().size();
  patchy::ui::MainWindowTestAccess::place_embedded_file_with_path(window, fixture);
  QApplication::processEvents();
  CHECK(document.layers().size() == layers_before + 1);
  const auto& placed = document.layers().back();
  CHECK(patchy::layer_is_smart_object(placed));
  CHECK(!std::as_const(placed).pixels().empty());
}

// Affinity .af text uses the same main-thread post-open render pass as SVG;
// this lives here beside the SVG text test on purpose.
void ui_af_text_import_renders_post_open() {
  patchy::test::ui::skip_without_arial_for_psd_text_preview();  // the committed fixture's face is Arial
  patchy::ui::MainWindow window;
  show_window(window);
  const auto path = QString::fromStdWString(
      patchy::test::committed_format_fixture_path("af", "tiny-text-artistic.af").wstring());
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(document.layers().size() == 2);  // white Background + the text layer

  const auto& layer = document.layers().back();
  CHECK(patchy::layer_is_text(layer));
  CHECK(!std::as_const(layer).pixels().empty());
  CHECK(!layer.metadata().contains(patchy::kLayerMetadataAfPendingText));
  // Authored: 36px red "Color" anchored at baseline (20, 60). The rendered
  // block's left edge sits at the frame x; the top sits one ascent above the
  // baseline (loose bands: font metrics differ slightly across machines).
  CHECK(layer.bounds().x >= 14 && layer.bounds().x <= 26);
  CHECK(layer.bounds().y >= 18 && layer.bounds().y <= 42);
  // The fill is red.
  const auto& pixels = std::as_const(layer).pixels();
  bool found_red = false;
  for (std::int32_t y = 0; y < pixels.height() && !found_red; ++y) {
    for (std::int32_t x = 0; x < pixels.width() && !found_red; ++x) {
      const std::uint8_t* p = pixels.pixel(x, y);
      if (p[3] > 200 && p[0] > 150 && p[1] < 100 && p[2] < 100) {
        found_red = true;
      }
    }
  }
  CHECK(found_red);
}

// Mixed-run .af text renders per-run styles through the runs metadata: three
// runs (Arial 24 red, Times New Roman 32 blue, Courier New 18 green - the
// last with an emoji, pinning the codepoint run-boundary decode end to end).
void ui_af_mixed_text_runs_render() {
  patchy::test::ui::skip_without_arial_for_psd_text_preview();
  patchy::test::register_test_fonts(patchy::test::TestFontRole::TimesNewRoman);
  patchy::test::register_test_fonts(patchy::test::TestFontRole::CourierNew);
  patchy::ui::MainWindow window;
  show_window(window);
  const auto path = QString::fromStdWString(
      patchy::test::committed_format_fixture_path("af", "tiny-text-runs.af").wstring());
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto& layer = document.layers().back();
  CHECK(patchy::layer_is_text(layer));
  CHECK(!std::as_const(layer).pixels().empty());
  CHECK(!layer.metadata().contains(patchy::kLayerMetadataAfPendingText));
  // Per-run fill colors survive into the render regardless of which faces the
  // platform resolves: red glyphs (run 1), blue (run 2), green (run 3).
  const auto& pixels = std::as_const(layer).pixels();
  bool found_red = false;
  bool found_blue = false;
  bool found_green = false;
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      const std::uint8_t* p = pixels.pixel(x, y);
      if (p[3] < 200) {
        continue;
      }
      found_red = found_red || (p[0] > 150 && p[1] < 90 && p[2] < 90);
      found_blue = found_blue || (p[2] > 150 && p[0] < 90 && p[1] < 90);
      found_green = found_green || (p[1] > 110 && p[0] < 90 && p[2] < 90);
    }
  }
  CHECK(found_red);
  CHECK(found_blue);
  CHECK(found_green);
  patchy::test::ui::save_widget_artifact("af_mixed_text_runs", window);
}

// Rotated .af artistic text renders THROUGH its node affine: the post-open
// pass composes the local anchor with the stored Xfrm, so a -90deg text lands
// portrait, and the layer keeps the standard transformed-text metadata.
void ui_af_rotated_text_renders_through_transform() {
  patchy::test::ui::skip_without_arial_for_psd_text_preview();
  patchy::ui::MainWindow window;
  show_window(window);
  const auto path = QString::fromStdWString(
      patchy::test::committed_format_fixture_path("af", "tiny-text-rotated.af").wstring());
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto& layer = document.layers().back();
  CHECK(patchy::layer_is_text(layer));
  CHECK(!std::as_const(layer).pixels().empty());
  CHECK(!layer.metadata().contains(patchy::kLayerMetadataAfTextXfrm));
  CHECK(layer.metadata().contains(patchy::kLayerMetadataTextTransform));
  // "Rotated" at -90deg: the ink is portrait (taller than wide).
  CHECK(layer.bounds().height > layer.bounds().width * 2);
  patchy::test::ui::save_widget_artifact("af_rotated_text", window);
}

// A pristine .af placed image imports as an embedded smart object; the UI can
// re-render it from its source and reproduce the baked pixels. The remembered
// "smart" preference suppresses the image-layer import dialog.
void ui_af_placed_image_imports_as_smart_object() {
  SettingsValueRestorer af_image_layers_setting(QStringLiteral("imports/afImageLayers"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/afImageLayers"),
                                      QStringLiteral("smart"));
  patchy::ui::MainWindow window;
  show_window(window);
  const auto path = QString::fromStdWString(
      patchy::test::committed_format_fixture_path("af", "tiny-embedded-jpeg.af").wstring());
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  auto* layer = &document.layers().back();
  CHECK(patchy::layer_is_smart_object(*layer));

  std::array<std::uint8_t, 3> before{};
  std::memcpy(before.data(), std::as_const(*layer).pixels().pixel(200, 150), 3);
  CHECK(patchy::ui::refresh_smart_object_layer_preview(
      document, *layer, patchy::ui::CanvasWidget::TransformInterpolation::Bilinear));
  CHECK(std::as_const(*layer).pixels().width() == 400);
  CHECK(std::as_const(*layer).pixels().height() == 300);
  const std::uint8_t* after = std::as_const(*layer).pixels().pixel(200, 150);
  for (int channel = 0; channel < 3; ++channel) {
    const int delta = std::abs(static_cast<int>(after[channel]) - before[channel]);
    CHECK(delta <= 3);  // identity placement re-decode of the same JPEG
  }
}

// The remembered "pixel" preference converts Affinity image layers on open:
// no smart-object metadata, no embedded sources, pixels intact.
void ui_af_image_layers_pixel_preference_converts_on_open() {
  SettingsValueRestorer af_image_layers_setting(QStringLiteral("imports/afImageLayers"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/afImageLayers"),
                                      QStringLiteral("pixel"));
  patchy::ui::MainWindow window;
  show_window(window);
  const auto path = QString::fromStdWString(
      patchy::test::committed_format_fixture_path("af", "tiny-embedded-jpeg.af").wstring());
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto& layer = std::as_const(document).layers().back();
  CHECK(!patchy::layer_is_smart_object(layer));
  CHECK(document.metadata().smart_objects.empty());
  CHECK(std::as_const(layer).pixels().width() == 400);
  CHECK(std::as_const(layer).pixels().height() == 300);
  const std::uint8_t* center = std::as_const(layer).pixels().pixel(200, 150);
  CHECK(std::abs(static_cast<int>(center[0]) - 255 * 200 / 400) <= 8);
  CHECK(std::abs(static_cast<int>(center[1]) - 255 * 150 / 300) <= 8);
}

// With the default "ask" policy, opening an .af with placed images raises the
// image-layer choice dialog; its default button keeps the smart objects and an
// unchecked "remember" leaves the policy on "ask".
void ui_af_image_layers_ask_dialog_defaults_to_smart_objects() {
  SettingsValueRestorer af_image_layers_setting(QStringLiteral("imports/afImageLayers"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/afImageLayers"), QStringLiteral("ask"));
  patchy::ui::MainWindow window;
  show_window(window);

  // Repeating dismisser (a one-shot fires during the open-progress phase and
  // the suite hangs): accept the dialog through its default button.
  bool saw_dialog = false;
  int poll_attempts = 0;
  QTimer poller;
  QObject::connect(&poller, &QTimer::timeout, [&saw_dialog, &poll_attempts, &poller] {
    if (++poll_attempts > 500) {
      poller.stop();
      return;
    }
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box != nullptr && box->objectName() == QStringLiteral("afImageLayersMessageBox") &&
          box->isVisible()) {
        saw_dialog = true;
        box->defaultButton()->click();
        poller.stop();
        return;
      }
    }
  });
  poller.start(50);

  const auto path = QString::fromStdWString(
      patchy::test::committed_format_fixture_path("af", "tiny-embedded-jpeg.af").wstring());
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  QApplication::processEvents();
  poller.stop();
  CHECK(saw_dialog);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(patchy::layer_is_smart_object(std::as_const(document).layers().back()));
  CHECK(patchy::ui::app_settings()
            .value(QStringLiteral("imports/afImageLayers"), QStringLiteral("ask"))
            .toString() == QStringLiteral("ask"));
}

}  // namespace

std::vector<patchy::test::TestCase> svg_ui_tests() {
  return {
      {"ui_af_text_import_renders_post_open", ui_af_text_import_renders_post_open},
      {"ui_af_mixed_text_runs_render", ui_af_mixed_text_runs_render},
      {"ui_af_rotated_text_renders_through_transform", ui_af_rotated_text_renders_through_transform},
      {"ui_af_placed_image_imports_as_smart_object", ui_af_placed_image_imports_as_smart_object},
      {"ui_af_image_layers_pixel_preference_converts_on_open",
       ui_af_image_layers_pixel_preference_converts_on_open},
      {"ui_af_image_layers_ask_dialog_defaults_to_smart_objects",
       ui_af_image_layers_ask_dialog_defaults_to_smart_objects},
      {"ui_svg_open_creates_editable_shape_layers", ui_svg_open_creates_editable_shape_layers},
      {"ui_svg_import_render_matches_qsvg", ui_svg_import_render_matches_qsvg},
      {"ui_svg_text_import_positions_baseline", ui_svg_text_import_positions_baseline},
      {"ui_svg_text_with_a_missing_font_sits_on_its_baseline", ui_svg_text_with_a_missing_font_sits_on_its_baseline},
      {"ui_svg_paste_keeps_a_line_and_its_arrowhead_together", ui_svg_paste_keeps_a_line_and_its_arrowhead_together},
      {"ui_svg_custom_shape_includes_arrowheads", ui_svg_custom_shape_includes_arrowheads},
      {"ui_svg_induction_motor_matches_chrome_if_available", ui_svg_induction_motor_matches_chrome_if_available},
      {"ui_svg_data_uri_image_round_trip", ui_svg_data_uri_image_round_trip},
      {"ui_svg_shape_only_save_writes_vectors_without_warning", ui_svg_shape_only_save_writes_vectors_without_warning},
      {"ui_svg_save_with_text_layer_warns_and_names_it", ui_svg_save_with_text_layer_warns_and_names_it},
      {"ui_svg_paste_creates_shape_layers", ui_svg_paste_creates_shape_layers},
      {"ui_svg_copy_as_svg_round_trips_shape_layer", ui_svg_copy_as_svg_round_trips_shape_layer},
      {"ui_svg_define_custom_shape_from_file", ui_svg_define_custom_shape_from_file},
      {"ui_custom_shape_svg_import_reads_unicode_paths", ui_custom_shape_svg_import_reads_unicode_paths},
      {"ui_svg_place_creates_smart_object", ui_svg_place_creates_smart_object},
  };
}
