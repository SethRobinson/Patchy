#include <QStatusBar>
#include "ui/canvas_widget.hpp"
#include "core/layer_metadata.hpp"
#include "core/pattern_resource.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "core/vector_shape.hpp"
#include "core/smart_object.hpp"
#include "core/text_warp.hpp"
#include "ui/pdf_export.hpp"
#include "ui/pdf_import.hpp"
#include "ui/ui_font.hpp"
#include "formats/pdf_document_io.hpp"
#include "formats/pdf_file.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/image_document_io.hpp"
#include "ui/image_save_options_dialog.hpp"
#include "ui/main_window.hpp"
#include "ui/print_dialog.hpp"
#include "ui/app_settings.hpp"
#include "ui/script_engine.hpp"
#include "test_fonts.hpp"
#include "ui/qt_paths.hpp"
#include "unicode_path_names.hpp"
#include "test_harness.hpp"
#include "local_psd_fixtures.hpp"
#include <QApplication>
#include <QAction>
#include <QBuffer>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QImage>
#include <QImageWriter>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QIODevice>
#if defined(PATCHY_HAVE_QT_PDF)
#include <QPdfDocument>
#endif
#include <QPushButton>
#include <QSpinBox>
#include <QStringList>
#include <QTabWidget>
#include <QTest>
#include <QTimer>
#include <QTextEdit>
#include <QRegion>
#include <QPointer>
#include <QPaintEvent>
#include <QElapsedTimer>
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
#include "import_print_resolution_test_support.hpp"

namespace {
using namespace patchy::test::ui;
using namespace patchy::test::ui::import_print_resolution_support;

#if defined(PATCHY_HAVE_QT_PDF)
// A two-page PDF built byte by byte, the way the other adversarial format fixtures are
// synthesized in-test: no binary fixture to maintain and no external generator. Page 1 is
// 144 x 72 pt of red, page 2 is 72 x 144 pt of blue, so the layer canvas has to come out
// 144 x 144 (the per-axis maximum) with the second page top-left aligned.
QByteArray two_page_pdf_bytes();

// The bounding box of the dark ink inside `region` of an image flattened over white
// (nullopt when the region holds no ink).
std::optional<QRect> dark_ink_bounds(const QImage& image, QRect region);

// A horizontal ramp with a little vertical variation: gray when `gray`, else with
// distinct channels, so a channel mix-up cannot pass by accident.
patchy::PixelBuffer ramp_pixels(int width, int height, bool gray);

patchy::Document ramp_document(int width, int height, bool gray);

QImage render_pdf_page(const QString& path, int page, QSize size);

// Two visible pixel layers: an editable export of this cannot be one image, so it goes
// through Qt's engine (QtPdfOutput) rather than the image writer.
patchy::Document two_layer_pdf_page(const QColor& color);

QByteArray gray_jpeg_bytes(int width, int height, int quality);

// A scanned PDF in miniature: every page is one gray JPEG over the whole page. Page
// boxes are in points; `rotate` goes on every page.
QByteArray scanned_pdf_bytes(const std::vector<QByteArray>& jpegs, QSize pixels, QSizeF points, int rotate);

// The image XObject streams of a written PDF, in page order, through Patchy's Qt-free
// reader (which shares nothing with either writer).
std::vector<QByteArray> page_image_streams(const QString& path, std::vector<int>* rotations = nullptr);


// A two-page editable PDF: a blue rectangle on page 1, a red one on page 2.
QByteArray two_page_editable_pdf_bytes();

// A one-page PDF with a filled rectangle and a text run, xref offsets computed.
QByteArray editable_pdf_bytes();

QByteArray two_page_pdf_bytes() {
  const QByteArray objects[6] = {
      QByteArrayLiteral("<</Type/Catalog/Pages 2 0 R>>"),
      QByteArrayLiteral("<</Type/Pages/Kids[3 0 R 5 0 R]/Count 2>>"),
      QByteArrayLiteral("<</Type/Page/Parent 2 0 R/MediaBox[0 0 144 72]/Contents 4 0 R>>"),
      QByteArrayLiteral("<</Length 24>>\nstream\n1 0 0 rg 0 0 144 72 re f\nendstream"),
      QByteArrayLiteral("<</Type/Page/Parent 2 0 R/MediaBox[0 0 72 144]/Contents 6 0 R>>"),
      QByteArrayLiteral("<</Length 24>>\nstream\n0 0 1 rg 0 0 72 144 re f\nendstream"),
  };
  QByteArray pdf = QByteArrayLiteral("%PDF-1.4\n");
  std::array<int, 6> offsets{};
  for (int index = 0; index < 6; ++index) {
    offsets[static_cast<std::size_t>(index)] = static_cast<int>(pdf.size());
    pdf += QByteArray::number(index + 1) + " 0 obj\n" + objects[index] + "\nendobj\n";
  }
  const int xref_offset = static_cast<int>(pdf.size());
  pdf += "xref\n0 7\n0000000000 65535 f \n";
  for (const int offset : offsets) {
    pdf += QStringLiteral("%1 00000 n \n").arg(offset, 10, 10, QLatin1Char('0')).toLatin1();
  }
  pdf += "trailer\n<</Size 7/Root 1 0 R>>\nstartxref\n" + QByteArray::number(xref_offset) + "\n%%EOF\n";
  return pdf;
}

std::optional<QRect> dark_ink_bounds(const QImage& image, QRect region) {
  const QImage flat = over_white(image);
  region = region.intersected(flat.rect());
  int left = region.right() + 1;
  int top = region.bottom() + 1;
  int right = region.left() - 1;
  int bottom = region.top() - 1;
  for (int y = region.top(); y <= region.bottom(); ++y) {
    for (int x = region.left(); x <= region.right(); ++x) {
      const auto color = flat.pixelColor(x, y);
      if (color.red() + color.green() + color.blue() < 384) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
    }
  }
  if (right < left || bottom < top) {
    return std::nullopt;
  }
  return QRect(QPoint(left, top), QPoint(right, bottom));
}

patchy::PixelBuffer ramp_pixels(int width, int height, bool gray) {
  auto pixels = solid_pixels(width, height, patchy::PixelFormat::rgba8(), QColor(0, 0, 0));
  for (std::int32_t y = 0; y < height; ++y) {
    auto row = pixels.row(y);
    for (std::int32_t x = 0; x < width; ++x) {
      const auto value = static_cast<std::uint8_t>((x * 255) / std::max(1, width - 1));
      const auto other = static_cast<std::uint8_t>((y * 255) / std::max(1, height - 1));
      row[static_cast<std::size_t>(x) * 4 + 0] = value;
      row[static_cast<std::size_t>(x) * 4 + 1] = gray ? value : other;
      row[static_cast<std::size_t>(x) * 4 + 2] = gray ? value : static_cast<std::uint8_t>(255 - value);
      row[static_cast<std::size_t>(x) * 4 + 3] = 255;
    }
  }
  return pixels;
}

patchy::Document ramp_document(int width, int height, bool gray) {
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 100.0;
  document.print_settings().vertical_ppi = 100.0;
  document.add_pixel_layer("Ramp", ramp_pixels(width, height, gray));
  return document;
}

QImage render_pdf_page(const QString& path, int page, QSize size) {
  QPdfDocument reader;
  CHECK(reader.load(path) == QPdfDocument::Error::None);
  return reader.render(page, size);
}

patchy::Document two_layer_pdf_page(const QColor& color) {
  patchy::Document document(60, 40, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  document.add_pixel_layer("Base", solid_pixels(60, 40, patchy::PixelFormat::rgba8(), color));
  document.add_pixel_layer("Top", solid_pixels(60, 40, patchy::PixelFormat::rgba8(), QColor(10, 10, 10, 96)));
  return document;
}

QByteArray gray_jpeg_bytes(int width, int height, int quality) {
  QImage image(width, height, QImage::Format_Grayscale8);
  for (int y = 0; y < height; ++y) {
    auto* row = image.scanLine(y);
    for (int x = 0; x < width; ++x) {
      row[x] = static_cast<uchar>(((x * 3) ^ (y * 5)) & 0xFF);
    }
  }
  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  QImageWriter writer(&buffer, "JPEG");
  writer.setQuality(quality);
  CHECK(writer.write(image));
  return bytes;
}

QByteArray scanned_pdf_bytes(const std::vector<QByteArray>& jpegs, QSize pixels, QSizeF points, int rotate) {
  std::vector<QByteArray> objects;
  objects.push_back("<</Type/Catalog/Pages 2 0 R>>");
  QByteArray kids;
  for (std::size_t index = 0; index < jpegs.size(); ++index) {
    kids += QByteArray::number(static_cast<int>(3 + index * 3)) + " 0 R ";
  }
  objects.push_back("<</Type/Pages/Kids[" + kids + "]/Count " + QByteArray::number(static_cast<int>(jpegs.size())) +
                    ">>");
  for (std::size_t index = 0; index < jpegs.size(); ++index) {
    const int first = static_cast<int>(3 + index * 3);
    const QByteArray content = "q " + QByteArray::number(points.width()) + " 0 0 " +
                               QByteArray::number(points.height()) + " 0 0 cm /Im0 Do Q";
    objects.push_back("<</Type/Page/Parent 2 0 R/MediaBox[0 0 " + QByteArray::number(points.width()) + " " +
                      QByteArray::number(points.height()) + "]/Rotate " + QByteArray::number(rotate) +
                      "/Resources<</XObject<</Im0 " + QByteArray::number(first + 2) + " 0 R>>>>/Contents " +
                      QByteArray::number(first + 1) + " 0 R>>");
    objects.push_back("<</Length " + QByteArray::number(content.size()) + ">>\nstream\n" + content + "\nendstream");
    objects.push_back("<</Type/XObject/Subtype/Image/Width " + QByteArray::number(pixels.width()) + "/Height " +
                      QByteArray::number(pixels.height()) +
                      "/ColorSpace/DeviceGray/BitsPerComponent 8/Filter/DCTDecode/Length " +
                      QByteArray::number(jpegs[index].size()) + ">>\nstream\n" + jpegs[index] + "\nendstream");
  }
  QByteArray pdf = QByteArrayLiteral("%PDF-1.4\n");
  std::vector<qsizetype> offsets;
  for (std::size_t index = 0; index < objects.size(); ++index) {
    offsets.push_back(pdf.size());
    pdf += QByteArray::number(static_cast<int>(index + 1)) + " 0 obj\n" + objects[index] + "\nendobj\n";
  }
  const auto xref_offset = pdf.size();
  pdf += "xref\n0 " + QByteArray::number(static_cast<int>(objects.size() + 1)) + "\n0000000000 65535 f \n";
  for (const auto offset : offsets) {
    pdf += QStringLiteral("%1 00000 n \n").arg(offset, 10, 10, QLatin1Char('0')).toLatin1();
  }
  pdf += "trailer\n<</Size " + QByteArray::number(static_cast<int>(objects.size() + 1)) +
         "/Root 1 0 R>>\nstartxref\n" + QByteArray::number(xref_offset) + "\n%%EOF\n";
  return pdf;
}

std::vector<QByteArray> page_image_streams(const QString& path, std::vector<int>* rotations) {
  const QByteArray bytes = read_file_bytes(path);
  auto file = patchy::pdf::File::open(
      std::vector<std::uint8_t>(bytes.begin(), bytes.end()), nullptr);
  std::vector<QByteArray> streams;
  if (!file.has_value()) {
    return streams;
  }
  for (const auto& page : file->pages()) {
    if (rotations != nullptr) {
      rotations->push_back(page.rotate);
    }
    const auto* xobjects = file->get(page.resources, "XObject").dictionary();
    if (xobjects == nullptr || xobjects->empty()) {
      streams.emplace_back();
      continue;
    }
    const auto data = file->stream_data(file->resolve(xobjects->begin()->second));
    streams.emplace_back(reinterpret_cast<const char*>(data.data.data()), static_cast<qsizetype>(data.data.size()));
  }
  return streams;
}

QByteArray two_page_editable_pdf_bytes() {
  const std::string first = "0 0 1 rg 10 20 100 50 re f";
  const std::string second = "1 0 0 rg 5 5 40 40 re f";
  const std::vector<std::string> objects = {
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R 5 0 R]/Count 2>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R>>",
      "<</Length " + std::to_string(first.size()) + ">>\nstream\n" + first + "\nendstream",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 50 50]/Contents 6 0 R>>",
      "<</Length " + std::to_string(second.size()) + ">>\nstream\n" + second + "\nendstream",
  };
  std::string pdf = "%PDF-1.7\n";
  std::vector<std::size_t> offsets;
  for (std::size_t index = 0; index < objects.size(); ++index) {
    offsets.push_back(pdf.size());
    pdf += std::to_string(index + 1) + " 0 obj\n" + objects[index] + "\nendobj\n";
  }
  const std::size_t xref_offset = pdf.size();
  pdf += "xref\n0 " + std::to_string(objects.size() + 1) + "\n0000000000 65535 f \n";
  for (const auto offset : offsets) {
    pdf += QStringLiteral("%1 00000 n \n").arg(offset, 10, 10, QLatin1Char('0')).toStdString();
  }
  pdf += "trailer\n<</Size " + std::to_string(objects.size() + 1) +
         "/Root 1 0 R>>\nstartxref\n" + std::to_string(xref_offset) + "\n%%EOF\n";
  return QByteArray::fromStdString(pdf);
}

QByteArray editable_pdf_bytes() {
  const std::string content =
      "0 0 1 rg 10 20 100 50 re f "
      "BT /F1 18 Tf 1 0 0 1 20 60 Tm 1 0 0 rg (Hello PDF) Tj ET";
  const std::vector<std::string> objects = {
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R"
      "/Resources<</Font<</F1 5 0 R>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding"
      "/FirstChar 32/LastChar 122/Widths[500]>>",
  };
  std::string pdf = "%PDF-1.7\n";
  std::vector<std::size_t> offsets;
  for (std::size_t index = 0; index < objects.size(); ++index) {
    offsets.push_back(pdf.size());
    pdf += std::to_string(index + 1) + " 0 obj\n" + objects[index] + "\nendobj\n";
  }
  const std::size_t xref_offset = pdf.size();
  pdf += "xref\n0 " + std::to_string(objects.size() + 1) + "\n0000000000 65535 f \n";
  for (const auto offset : offsets) {
    pdf += QStringLiteral("%1 00000 n \n").arg(offset, 10, 10, QLatin1Char('0')).toStdString();
  }
  pdf += "trailer\n<</Size " + std::to_string(objects.size() + 1) +
         "/Root 1 0 R>>\nstartxref\n" + std::to_string(xref_offset) + "\n%%EOF\n";
  return QByteArray::fromStdString(pdf);
}

#endif

#if defined(PATCHY_HAVE_QT_PDF)
// An untouched Photoshop type layer (raster status "psd_raster_preview", transform anchored
// at the baseline) exports as real text placed on its raster's ink, and a layer whose font is
// not installed is drawn in the substitute face with a notice naming the font, unless the
// missing-fonts-as-images option asks for its pixels instead.
void ui_pdf_export_editable_keeps_psd_preview_text_and_substitutes_missing_fonts() {
  ensure_artifact_dir();
  patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
  const auto installed_family = patchy::test::visual_test_font().family();
  if (installed_family.isEmpty() || !QFontDatabase::families().contains(installed_family)) {
    patchy::test::skip("no registered UI-default family for the PSD preview text export test");
  }

  patchy::Document built(320, 200, patchy::PixelFormat::rgba8());
  built.print_settings().horizontal_ppi = 72.0;
  built.print_settings().vertical_ppi = 72.0;
  built.add_pixel_layer("Paper", solid_pixels(320, 200, patchy::PixelFormat::rgba8(), QColor(255, 255, 255)));
  const auto add_text_layer = [&built](const char* name, const char* text, const QString& family, int top) {
    patchy::Layer layer(built.allocate_layer_id(), name,
                        solid_pixels(1, 1, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0)));
    layer.set_bounds(patchy::Rect{24, top, 1, 1});
    layer.metadata()[patchy::kLayerMetadataText] = text;
    layer.metadata()[patchy::kLayerMetadataTextFlow] = "point";
    layer.metadata()[patchy::kLayerMetadataTextFont] = family.toStdString();
    layer.metadata()[patchy::kLayerMetadataTextSize] = "28";
    layer.metadata()[patchy::kLayerMetadataTextColor] = "#101010";
    layer.metadata()[patchy::kLayerMetadataTextLayoutMode] = patchy::kTextLayoutModePhotoshop;
    const auto id = layer.id();
    built.add_layer(std::move(layer));
    return id;
  };
  const auto title_id = add_text_layer("Title", "Poster Title", installed_family, 30);
  const auto missing_id = add_text_layer("Missing", "Missing", QStringLiteral("PatchyDefinitelyMissingFont123456"), 110);

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(built), QStringLiteral("PSD preview text PDF"));
  show_window(window);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  // Give both layers a real raster (Patchy's render stands in for Photoshop's: the missing
  // family renders in the same fallback face the PDF will draw), then make them look like
  // untouched imports: preview status and a PSD transform anchored one ascent BELOW the
  // layout top, which is where Photoshop puts the first baseline. Drawing through that
  // transform as-is would land the text an ascent low.
  for (const auto id : {title_id, missing_id}) {
    auto* layer = document.find_layer(id);
    CHECK(layer != nullptr);
    if (layer == nullptr) {
      return;
    }
    CHECK(patchy::ui::MainWindowTestAccess::apply_text_warp(window, *layer, patchy::TextWarp{}));
    CHECK(!layer->pixels().empty());
    const auto baseline_anchored = patchy::serialize_layer_affine_transform(
        {1.0, 0.0, 0.0, 1.0, static_cast<double>(layer->bounds().x), static_cast<double>(layer->bounds().y) + 24.0});
    layer->metadata()[patchy::kLayerMetadataTextTransform] = baseline_anchored;
    layer->metadata()[patchy::kLayerMetadataPsdTextTransform] = baseline_anchored;
    layer->metadata()[patchy::kLayerMetadataTextRasterStatus] = "psd_raster_preview";
  }
  const auto* title = std::as_const(document).find_layer(title_id);
  const auto* missing = std::as_const(document).find_layer(missing_id);
  CHECK(title != nullptr && missing != nullptr);
  if (title == nullptr || missing == nullptr) {
    return;
  }
  const QRect title_region(title->bounds().x - 4, title->bounds().y - 4, title->bounds().width + 8,
                           title->bounds().height + 8);
  const QRect missing_region(missing->bounds().x - 4, missing->bounds().y - 4, missing->bounds().width + 8,
                             missing->bounds().height + 8);
  const QImage composite = patchy::ui::qimage_from_document(std::as_const(document), true);
  const auto composite_title_ink = dark_ink_bounds(composite, title_region);
  const auto composite_missing_ink = dark_ink_bounds(composite, missing_region);
  CHECK(composite_title_ink.has_value() && composite_missing_ink.has_value());
  if (!composite_title_ink.has_value() || !composite_missing_ink.has_value()) {
    return;
  }

  const auto rects_close = [](const QRect& a, const QRect& b, int tolerance) {
    return std::abs(a.left() - b.left()) <= tolerance && std::abs(a.top() - b.top()) <= tolerance &&
           std::abs(a.right() - b.right()) <= tolerance && std::abs(a.bottom() - b.bottom()) <= tolerance;
  };
  const auto export_and_check = [&](bool missing_fonts_as_images, const char* suffix) {
    const auto path = QStringLiteral("test-artifacts/ui_pdf_export_editable_psd_preview_%1.pdf").arg(QLatin1String(suffix));
    QFile::remove(path);
    std::vector<std::string> notices;
    patchy::ui::write_pdf_document_file(std::as_const(document), path,
                                        patchy::ui::PdfExportOptions{true, true, missing_fonts_as_images}, &notices);
    CHECK(QFileInfo(path).isFile());
    for (const auto& notice : notices) {
      std::printf("[pdf] %s notice: %s\n", suffix, notice.c_str());
    }
    // Exactly one notice either way, about the missing family, never about the title.
    CHECK(notices.size() == 1);
    bool names_missing_font = false;
    for (const auto& notice : notices) {
      CHECK(notice.find("Title") == std::string::npos);
      names_missing_font = names_missing_font || (notice.find("'Missing'") != std::string::npos &&
                                                  notice.find("PatchyDefinitelyMissingFont123456") != std::string::npos &&
                                                  notice.find("not installed") != std::string::npos);
      if (missing_fonts_as_images) {
        CHECK(notice.find("flattened to an image") != std::string::npos);
      } else {
        CHECK(notice.find("substitute font") != std::string::npos);
      }
    }
    CHECK(names_missing_font);

    const QByteArray bytes = read_file_bytes(path);
    CHECK(bytes.contains("/FontFile"));
    patchy::pdf::VectorReadOptions read_options;
    read_options.pixels_per_point = 1.0;
    const auto read = patchy::pdf::read_page_as_vectors(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                      static_cast<std::size_t>(bytes.size())),
        read_options);
    std::vector<std::string> texts;
    const std::function<void(const std::vector<patchy::Layer>&)> visit = [&](const std::vector<patchy::Layer>& layers) {
      for (const auto& layer : layers) {
        if (const auto found = layer.metadata().find(patchy::kLayerMetadataText); found != layer.metadata().end()) {
          texts.push_back(found->second);
        }
        visit(layer.children());
      }
    };
    visit(std::as_const(read.document).layers());
    for (const auto& text : texts) {
      std::printf("[pdf] %s text read back: '%s'\n", suffix, text.c_str());
    }
    CHECK(read.text_layers == (missing_fonts_as_images ? 1 : 2));
    CHECK(std::find(texts.begin(), texts.end(), "Poster Title") != texts.end());
    CHECK((std::find(texts.begin(), texts.end(), "Missing") != texts.end()) == !missing_fonts_as_images);
    CHECK(read.image_layers >= (missing_fonts_as_images ? 2 : 1));

    QPdfDocument reader;
    CHECK(reader.load(path) == QPdfDocument::Error::None);
    const QImage rendered = reader.render(0, QSize(320, 200));
    CHECK(!rendered.isNull());
    const double delta = mean_rgb_delta_over_white(rendered, composite);
    if (delta >= 6.0) {
      std::fprintf(stderr, "[pdf] psd preview export (%s) mean delta %f\n", suffix, delta);
      rendered.save(QStringLiteral("test-artifacts/ui_pdf_export_editable_psd_preview_%1_pdfium.png").arg(QLatin1String(suffix)));
      composite.save(QStringLiteral("test-artifacts/ui_pdf_export_editable_psd_preview_%1_composite.png").arg(QLatin1String(suffix)));
    }
    CHECK(delta < 6.0);
    // Placement, directly: the real text's ink box sits on the raster's ink box. A draw
    // through the baseline-anchored transform would put it ~24 px lower.
    const auto rendered_title_ink = dark_ink_bounds(rendered, title_region);
    const auto rendered_missing_ink = dark_ink_bounds(rendered, missing_region);
    CHECK(rendered_title_ink.has_value() && rendered_missing_ink.has_value());
    if (rendered_title_ink.has_value()) {
      if (!rects_close(*rendered_title_ink, *composite_title_ink, 2)) {
        std::fprintf(stderr, "[pdf] title ink %d,%d-%d,%d vs composite %d,%d-%d,%d\n", rendered_title_ink->left(),
                     rendered_title_ink->top(), rendered_title_ink->right(), rendered_title_ink->bottom(),
                     composite_title_ink->left(), composite_title_ink->top(), composite_title_ink->right(),
                     composite_title_ink->bottom());
      }
      CHECK(rects_close(*rendered_title_ink, *composite_title_ink, 2));
    }
    if (rendered_missing_ink.has_value()) {
      CHECK(rects_close(*rendered_missing_ink, *composite_missing_ink, 2));
    }
  };
  export_and_check(false, "substitute");
  export_and_check(true, "images");
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The features that ride Qt's PDF engine rather than an image: a gradient fill, an
// inside-aligned stroke (double width under a self clip), a group clipped by a vector
// mask, and constant layer opacity. No notices, and PDFium agrees with the canvas.
void ui_pdf_export_editable_gradients_clips_and_opacity_render_like_canvas() {
  ensure_artifact_dir();
  patchy::Document document(240, 160, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  document.add_pixel_layer("Paper", solid_pixels(240, 160, patchy::PixelFormat::rgba8(), QColor(250, 250, 245)));

  // A left-to-right red -> blue gradient inside an ellipse with an inside stroke.
  {
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Ellipse;
    params.left = 20;
    params.top = 20;
    params.right = 120;
    params.bottom = 100;
    params.index = 0;
    patchy::populate_live_shape_box_corners(params);
    patchy::VectorShapeContent content;
    content.path.subpaths = patchy::generate_live_shape_subpaths(params);
    content.origination = {params};
    content.fill.kind = patchy::VectorFillKind::Gradient;
    content.fill.gradient.type = patchy::LayerStyleGradientType::Linear;
    content.fill.gradient.angle_degrees = 0.0F;
    content.fill.gradient.interpolation = patchy::GradientInterpolationMethod::Linear;
    content.fill.gradient.color_stops = {{0.0F, {220, 30, 30}}, {1.0F, {30, 30, 220}}};
    content.fill.gradient.alpha_stops = {{0.0F, 1.0F}, {1.0F, 1.0F}};
    content.stroke.enabled = true;
    content.stroke.width = 6.0;
    content.stroke.alignment = patchy::VectorStrokeAlignment::Inside;
    content.stroke.content.kind = patchy::VectorFillKind::Solid;
    content.stroke.content.color = {20, 120, 20};
    patchy::Layer layer(document.allocate_layer_id(), "Gradient Ellipse", patchy::LayerKind::Pixel);
    layer.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::mark_layer_vector_block_dirty(layer);
    layer.set_vector_shape(std::move(content));
    patchy::update_vector_shape_raster(layer, patchy::Rect::from_size(document.width(), document.height()),
                                       &document.metadata().patterns);
    document.add_layer(std::move(layer));
  }

  // A group whose vector mask (a square) clips a larger shape child.
  {
    patchy::Layer group(document.allocate_layer_id(), "Clipped Group", patchy::LayerKind::Group);
    group.add_child(solid_rect_shape_layer(document, "Wide", 130, 20, 230, 100, {240, 180, 20}, 0.0));
    patchy::LiveShapeParams mask_params;
    mask_params.kind = patchy::LiveShapeKind::Rectangle;
    mask_params.left = 150;
    mask_params.top = 40;
    mask_params.right = 210;
    mask_params.bottom = 80;
    mask_params.index = 0;
    patchy::populate_live_shape_box_corners(mask_params);
    patchy::LayerVectorMask mask;
    mask.path.subpaths = patchy::generate_live_shape_subpaths(mask_params);
    group.set_vector_mask(std::move(mask));
    // The compositor reads the mask's baked coverage cache, never the path.
    patchy::update_vector_mask_raster(group, patchy::Rect::from_size(document.width(), document.height()));
    document.add_layer(std::move(group));
  }

  // A half-transparent shape over the paper.
  {
    auto layer = solid_rect_shape_layer(document, "Ghost", 20, 110, 220, 150, {0, 0, 0}, 0.0);
    layer.set_opacity(0.5F);
    document.add_layer(std::move(layer));
  }

  const auto path = QStringLiteral("test-artifacts/ui_pdf_export_editable_paint.pdf");
  QFile::remove(path);
  std::vector<std::string> notices;
  patchy::ui::write_pdf_document_file(document, path, patchy::ui::PdfExportOptions{true, true}, &notices);
  for (const auto& notice : notices) {
    std::printf("[pdf] unexpected notice: %s\n", notice.c_str());
  }
  CHECK(notices.empty());
  const QByteArray bytes = read_file_bytes(path);
  CHECK(bytes.contains("/Shading"));  // the gradient is a real shading, not a picture

  QPdfDocument reader;
  CHECK(reader.load(path) == QPdfDocument::Error::None);
  const QImage rendered = reader.render(0, QSize(240, 160));
  CHECK(!rendered.isNull());
  const QImage composite = patchy::ui::qimage_from_document(document, true);
  const double delta = mean_rgb_delta_over_white(rendered, composite);
  if (delta >= 6.0) {
    std::fprintf(stderr, "[pdf] editable paint export mean delta %f\n", delta);
    rendered.save(QStringLiteral("test-artifacts/ui_pdf_export_editable_paint_pdfium.png"));
    composite.save(QStringLiteral("test-artifacts/ui_pdf_export_editable_paint_composite.png"));
  }
  CHECK(delta < 6.0);
  // Gradient ends inside the ellipse, inside stroke at the rim, mask clip, and opacity.
  CHECK(rendered.pixelColor(34, 60).red() > rendered.pixelColor(106, 60).red());
  CHECK(rendered.pixelColor(106, 60).blue() > rendered.pixelColor(34, 60).blue());
  CHECK(color_close(rendered.pixelColor(70, 22), QColor(20, 120, 20), 6));  // the inside stroke band
  CHECK(color_close(rendered.pixelColor(180, 60), QColor(240, 180, 20), 2));  // inside the mask
  CHECK(color_close(rendered.pixelColor(140, 30), QColor(250, 250, 245), 2));  // clipped away
  CHECK(color_close(over_white(rendered).pixelColor(120, 130), QColor(125, 125, 122), 3));
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// A pattern fill's angle is counterclockwise-positive (the Photoshop dial, PatternTileSampler)
// while QTransform::rotate() is clockwise on the y-down page, so the exported tiling pattern
// must turn the same way as the layer's own raster: bands that start horizontal climb to the
// right at +30 degrees.
void ui_pdf_export_editable_pattern_fill_rotates_like_canvas() {
  ensure_artifact_dir();
  patchy::Document document(200, 200, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  document.add_pixel_layer("Paper", solid_pixels(200, 200, patchy::PixelFormat::rgba8(), QColor(250, 250, 245)));

  // Horizontal bands: the top half of the tile dark, the bottom half light.
  const QColor dark(20, 40, 160);
  const QColor light(240, 220, 60);
  patchy::PatternResource bands;
  bands.id = "3f0e9d52-6c1b-4a77-9e21-5b8c4d1a7e90";
  bands.name = "Bands";
  bands.tile = solid_pixels(16, 32, patchy::PixelFormat::rgba8(), light);
  fill_pixel_rect(bands.tile, QRect(0, 0, 16, 16), dark);
  document.metadata().patterns.adopt(bands);

  constexpr double kAngleDegrees = 30.0;
  constexpr double kPhaseX = 5.0;
  constexpr double kPhaseY = 3.0;
  {
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Rectangle;
    params.left = 20;
    params.top = 20;
    params.right = 180;
    params.bottom = 180;
    params.index = 0;
    patchy::populate_live_shape_box_corners(params);
    patchy::VectorShapeContent content;
    content.path.subpaths = patchy::generate_live_shape_subpaths(params);
    content.origination = {params};
    content.fill.kind = patchy::VectorFillKind::Pattern;
    content.fill.pattern_id = bands.id;
    content.fill.pattern_name = bands.name;
    content.fill.pattern_angle_degrees = kAngleDegrees;
    content.fill.pattern_linked = false;
    content.fill.pattern_phase_x = kPhaseX;
    content.fill.pattern_phase_y = kPhaseY;
    patchy::Layer layer(document.allocate_layer_id(), "Banded", patchy::LayerKind::Pixel);
    layer.metadata()[patchy::kLayerMetadataVectorShape] = "1";
    patchy::mark_layer_vector_block_dirty(layer);
    layer.set_vector_shape(std::move(content));
    patchy::update_vector_shape_raster(layer, patchy::Rect::from_size(document.width(), document.height()),
                                       &document.metadata().patterns);
    document.add_layer(std::move(layer));
  }

  const auto path = QStringLiteral("test-artifacts/ui_pdf_export_editable_pattern.pdf");
  QFile::remove(path);
  std::vector<std::string> notices;
  patchy::ui::write_pdf_document_file(document, path, patchy::ui::PdfExportOptions{true, true}, &notices);
  for (const auto& notice : notices) {
    std::printf("[pdf] unexpected notice: %s\n", notice.c_str());
  }
  CHECK(notices.empty());
  CHECK(read_file_bytes(path).contains("/PatternType"));  // a real tiling pattern, not a picture

  QPdfDocument reader;
  CHECK(reader.load(path) == QPdfDocument::Error::None);
  const QImage page = reader.render(0, QSize(200, 200));
  CHECK(!page.isNull());
  const QImage rendered = over_white(page);
  const QImage composite = over_white(patchy::ui::qimage_from_document(document, true));

  // The middle of a dark band, from the sampler's document-to-tile mapping
  // (tile = R(angle) @ (p - phase)): tile row 7.5 of the fourth repeat.
  constexpr double kPi = 3.14159265358979323846;
  const double cosine = std::cos(kAngleDegrees * kPi / 180.0);
  const double sine = std::sin(kAngleDegrees * kPi / 180.0);
  const double tile_row = 7.5 + 32.0 * 3.0;
  const QPointF start(kPhaseX + tile_row * sine, kPhaseY + tile_row * cosine);
  // The share of dark samples 40 px either way from `start` along `direction`.
  const auto dark_share = [&](const QImage& image, QPointF direction) {
    int dark_samples = 0;
    int samples = 0;
    for (int step = -40; step <= 40; ++step) {
      const QPoint pixel(static_cast<int>(std::floor(start.x() + direction.x() * step)),
                         static_cast<int>(std::floor(start.y() + direction.y() * step)));
      dark_samples += image.pixelColor(pixel).red() < 130 ? 1 : 0;
      ++samples;
    }
    return static_cast<double>(dark_samples) / samples;
  };
  const QPointF climbing(cosine, -sine);  // counterclockwise on screen: up to the right
  const QPointF falling(cosine, sine);
  const double composite_climbing = dark_share(composite, climbing);
  const double composite_falling = dark_share(composite, falling);
  const double rendered_climbing = dark_share(rendered, climbing);
  const double rendered_falling = dark_share(rendered, falling);
  const double delta = mean_rgb_delta_over_white(rendered, composite);
  // Band edges antialias differently and PDFium draws faint tile seams: the delta is
  // about 4 when the bands line up and about 54 when they are mirrored.
  constexpr double kMaxDelta = 12.0;
  const bool matches = rendered_climbing > 0.95 && rendered_falling < 0.75 && delta < kMaxDelta;
  if (!matches) {
    std::fprintf(stderr,
                 "[pdf] pattern export: dark share along the climbing band %f (canvas %f), across it %f (canvas %f), "
                 "mean delta %f\n",
                 rendered_climbing, composite_climbing, rendered_falling, composite_falling, delta);
    rendered.save(QStringLiteral("test-artifacts/ui_pdf_export_editable_pattern_pdfium.png"));
    composite.save(QStringLiteral("test-artifacts/ui_pdf_export_editable_pattern_composite.png"));
  }
  // The layer's own raster is the reference: its bands climb to the right.
  CHECK(composite_climbing > 0.95);
  CHECK(composite_falling < 0.75);
  CHECK(rendered_climbing > 0.95);
  CHECK(rendered_falling < 0.75);
  CHECK(delta < kMaxDelta);
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// PDF has no Linear Burn, so a layer in that mode is a barrier: everything below it merges
// into one image (reported), hidden layers vanish, and the page still composites exactly
// like the canvas. Without transparency groups (the fallback when the pass over Qt's file
// refuses it) a Multiply layer is such a barrier too.
void ui_pdf_export_editable_flattens_blend_modes_with_notice() {
  ensure_artifact_dir();
  patchy::Document document(100, 100, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  document.add_pixel_layer("Base", solid_pixels(100, 100, patchy::PixelFormat::rgba8(), QColor(200, 200, 200)));
  auto hidden_pixels = solid_pixels(100, 100, patchy::PixelFormat::rgba8(), QColor(255, 0, 0));
  patchy::Layer hidden(document.allocate_layer_id(), "Hidden", std::move(hidden_pixels));
  hidden.set_visible(false);
  document.add_layer(std::move(hidden));
  auto multiply_pixels = solid_pixels(100, 100, patchy::PixelFormat::rgba8(), QColor(0, 0, 0, 0));
  fill_pixel_rect(multiply_pixels, QRect(20, 20, 60, 60), QColor(128, 128, 128));
  patchy::Layer multiply(document.allocate_layer_id(), "Darken", std::move(multiply_pixels));
  multiply.set_blend_mode(patchy::BlendMode::LinearBurn);
  document.add_layer(std::move(multiply));
  document.add_layer(solid_rect_shape_layer(document, "Badge", 70, 70, 95, 95, {10, 200, 30}, 0.0));

  const auto path = QStringLiteral("test-artifacts/ui_pdf_export_editable_blend.pdf");
  QFile::remove(path);
  std::vector<std::string> notices;
  patchy::ui::write_pdf_document_file(document, path, patchy::ui::PdfExportOptions{true, true}, &notices);
  bool merged_notice = false;
  for (const auto& notice : notices) {
    merged_notice = merged_notice || (notice.find("Merged") != std::string::npos &&
                                      notice.find("Darken") != std::string::npos);
    CHECK(notice.find("Hidden") == std::string::npos);  // hidden layers are not "lost", they were never drawn
  }
  CHECK(merged_notice);

  const QByteArray bytes = read_file_bytes(path);
  CHECK(bytes.contains("/Image"));
  CHECK(!bytes.contains("/FontFile"));  // no text on this page, so no embedded face

  QPdfDocument reader;
  CHECK(reader.load(path) == QPdfDocument::Error::None);
  const QImage rendered = reader.render(0, QSize(100, 100));
  CHECK(!rendered.isNull());
  // 200 + 128 - 255 = 73: the linear burn result survives inside the merged chunk.
  CHECK(color_close(rendered.pixelColor(50, 50), QColor(73, 73, 73), 2));
  CHECK(color_close(rendered.pixelColor(5, 5), QColor(200, 200, 200), 2));
  // The shape above the barrier stays a real path drawn on top.
  CHECK(color_close(rendered.pixelColor(82, 82), QColor(10, 200, 30), 2));
  CHECK(!bytes.contains("/BM "));

  // Multiply is a mode PDF has: with groups the layer keeps it (no notice); without them
  // it merges what is below it, as it always did. 200 x 128 / 255 = 100 either way.
  for (auto& layer : document.layers()) {
    if (std::as_const(layer).name() == "Darken") {
      layer.set_blend_mode(patchy::BlendMode::Multiply);
    }
  }
  for (const bool with_groups : {true, false}) {
    const auto multiply_path = QStringLiteral("test-artifacts/ui_pdf_export_editable_blend_%1.pdf")
                                   .arg(with_groups ? QStringLiteral("groups") : QStringLiteral("flattened"));
    QFile::remove(multiply_path);
    patchy::ui::PdfExportOptions multiply_options{true, true};
    multiply_options.transparency_groups = with_groups;
    std::vector<std::string> multiply_notices;
    patchy::ui::write_pdf_document_file(document, multiply_path, multiply_options, &multiply_notices);
    const bool merged = std::any_of(multiply_notices.begin(), multiply_notices.end(), [](const std::string& notice) {
      return notice.find("Merged") != std::string::npos;
    });
    CHECK(merged == !with_groups);
    CHECK(read_file_bytes(multiply_path).contains("/BM /Multiply") == with_groups);
    QPdfDocument multiply_reader;
    CHECK(multiply_reader.load(multiply_path) == QPdfDocument::Error::None);
    CHECK(multiply_reader.pageCount() == 1);
    const QImage multiplied = multiply_reader.render(0, QSize(100, 100));
    CHECK(color_close(multiplied.pixelColor(50, 50), QColor(100, 100, 100), 2));
    CHECK(color_close(multiplied.pixelColor(5, 5), QColor(200, 200, 200), 2));
    CHECK(color_close(multiplied.pixelColor(82, 82), QColor(10, 200, 30), 2));
  }
  // The flat mode is untouched by the option: no notices, still one picture.
  std::vector<std::string> flat_notices;
  patchy::ui::write_pdf_document_file(document, QStringLiteral("test-artifacts/ui_pdf_export_flat_check.pdf"),
                                      patchy::ui::PdfExportOptions{true, false}, &flat_notices);
  CHECK(flat_notices.empty());
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// GitHub issue 831: what Qt's PDF engine cannot write is written as PDF transparency
// groups, so these stay objects instead of flattening into images: a shape in a blend mode
// at an opacity, a folder with an opacity, a shape and a folder with a layer mask, and a
// text layer in a blend mode. No notices; the editable reader gets the same layers, modes,
// opacities and masks back; PDFium agrees with the canvas.
void ui_pdf_export_editable_keeps_blends_opacity_and_masks_as_objects() {
  ensure_artifact_dir();
  patchy::Document document(240, 200, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  document.add_pixel_layer("Paper", solid_pixels(240, 200, patchy::PixelFormat::rgba8(), QColor(250, 250, 245)));

  // A two-value mask over `bounds`: 255 in the left half, 64 in the right.
  const auto half_mask = [](patchy::Rect bounds) {
    patchy::LayerMask mask;
    mask.bounds = bounds;
    mask.default_color = 0;
    mask.pixels = patchy::PixelBuffer(bounds.width, bounds.height, patchy::PixelFormat::gray8());
    for (std::int32_t y = 0; y < bounds.height; ++y) {
      auto row = mask.pixels.row(y);
      for (std::int32_t x = 0; x < bounds.width; ++x) {
        row[static_cast<std::size_t>(x)] = x < bounds.width / 2 ? 255 : 64;
      }
    }
    return mask;
  };
  {
    auto layer = solid_rect_shape_layer(document, "Multiplied", 20, 20, 120, 80, {200, 60, 60}, 0.0);
    layer.set_blend_mode(patchy::BlendMode::Multiply);
    layer.set_opacity(0.75F);
    document.add_layer(std::move(layer));
  }
  {
    // A Normal folder at 50%: the upper shape hides the lower one before the fade.
    patchy::Layer group(document.allocate_layer_id(), "Faded", patchy::LayerKind::Group);
    group.set_blend_mode(patchy::BlendMode::Normal);
    group.set_opacity(0.5F);
    group.add_child(solid_rect_shape_layer(document, "Lower", 130, 20, 200, 70, {30, 30, 220}, 0.0));
    group.add_child(solid_rect_shape_layer(document, "Upper", 160, 40, 230, 90, {240, 200, 20}, 0.0));
    document.add_layer(std::move(group));
  }
  {
    auto layer = solid_rect_shape_layer(document, "Masked", 20, 100, 220, 130, {20, 160, 60}, 0.0);
    layer.set_mask(half_mask(patchy::Rect{20, 100, 200, 30}));
    document.add_layer(std::move(layer));
  }
  {
    patchy::Layer group(document.allocate_layer_id(), "Masked Pair", patchy::LayerKind::Group);
    group.set_blend_mode(patchy::BlendMode::PassThrough);
    group.add_child(solid_rect_shape_layer(document, "Left", 20, 140, 110, 190, {150, 40, 160}, 0.0));
    group.add_child(solid_rect_shape_layer(document, "Right", 130, 140, 220, 190, {40, 150, 160}, 0.0));
    group.set_mask(half_mask(patchy::Rect{20, 140, 200, 50}));
    document.add_layer(std::move(group));
  }

  const auto path = QStringLiteral("test-artifacts/ui_pdf_export_editable_groups.pdf");
  QFile::remove(path);
  std::vector<std::string> notices;
  patchy::ui::write_pdf_document_file(document, path, patchy::ui::PdfExportOptions{true, true}, &notices);
  for (const auto& notice : notices) {
    std::printf("[pdf] unexpected notice: %s\n", notice.c_str());
  }
  CHECK(notices.empty());
  const QByteArray bytes = read_file_bytes(path);
  CHECK(bytes.contains("/BM /Multiply"));
  CHECK(bytes.contains("/S /Luminosity"));
  CHECK(bytes.contains("/S /Transparency"));
  CHECK(bytes.contains("/I false"));  // the Pass Through folder is not isolated

  // Structure, through Patchy's own reader: the paper is the only picture.
  patchy::pdf::VectorReadOptions read_options;
  read_options.pixels_per_point = 1.0;
  const std::span<const std::uint8_t> span(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                           static_cast<std::size_t>(bytes.size()));
  CHECK(patchy::pdf::page_count(span) == 1);
  const auto read = patchy::pdf::read_page_as_vectors(span, read_options);
  for (const auto& notice : read.notices) {
    std::printf("[pdf] read notice: %s\n", notice.c_str());
  }
  CHECK(read.image_layers == 1);
  CHECK(read.shape_layers == 6);
  const auto& layers = std::as_const(read.document).layers();
  CHECK(layers.size() == 5);
  const auto mask_at = [](const patchy::Layer& layer, int x, int y) -> int {
    const auto& mask = layer.mask();
    if (!mask.has_value()) {
      return -1;
    }
    if (!mask->bounds.contains(x, y)) {
      return mask->default_color;
    }
    return mask->pixels.pixel(x - mask->bounds.x, y - mask->bounds.y)[0];
  };
  if (layers.size() == 5) {
    CHECK(patchy::layer_is_vector_shape(layers[1]));
    CHECK(layers[1].blend_mode() == patchy::BlendMode::Multiply);
    CHECK(std::abs(layers[1].opacity() - 0.75F) < 0.01F);
    CHECK(layers[2].kind() == patchy::LayerKind::Group);
    CHECK(layers[2].blend_mode() == patchy::BlendMode::Normal);
    CHECK(std::abs(layers[2].opacity() - 0.5F) < 0.01F);
    CHECK(layers[2].children().size() == 2);
    CHECK(!layers[2].mask().has_value());
    CHECK(patchy::layer_is_vector_shape(layers[3]));
    CHECK(layers[3].blend_mode() == patchy::BlendMode::Normal);
    CHECK(mask_at(layers[3], 60, 115) == 255);
    CHECK(std::abs(mask_at(layers[3], 180, 115) - 64) <= 1);
    CHECK(mask_at(layers[3], 5, 115) == 0);
    CHECK(layers[4].kind() == patchy::LayerKind::Group);
    CHECK(layers[4].children().size() == 2);
    CHECK(mask_at(layers[4], 60, 165) == 255);
    CHECK(std::abs(mask_at(layers[4], 180, 165) - 64) <= 1);
  }

  // Pixels, through PDFium: the page is the canvas.
  QPdfDocument reader;
  CHECK(reader.load(path) == QPdfDocument::Error::None);
  CHECK(reader.pageCount() == 1);
  const QImage rendered = over_white(reader.render(0, QSize(240, 200)));
  CHECK(!rendered.isNull());
  const QImage composite = over_white(patchy::ui::qimage_from_document(document, true));
  const double delta = mean_rgb_delta_over_white(rendered, composite);
  const std::array<QPoint, 8> probes = {QPoint(70, 50),    // multiplied at 75%
                                        QPoint(145, 30),   // the faded folder's lower shape
                                        QPoint(180, 55),   // its overlap: the upper shape only
                                        QPoint(60, 115),   // the mask's white half
                                        QPoint(180, 115),  // its quarter-gray half
                                        QPoint(60, 165),   // the masked folder, white half
                                        QPoint(180, 165),  // and gray half
                                        QPoint(8, 8)};     // the paper
  bool probes_match = true;
  for (const auto& probe : probes) {
    if (!color_close(rendered.pixelColor(probe), composite.pixelColor(probe), 3)) {
      probes_match = false;
      const QColor got = rendered.pixelColor(probe);
      const QColor want = composite.pixelColor(probe);
      std::fprintf(stderr, "[pdf] groups export at %d,%d: PDF %d,%d,%d canvas %d,%d,%d\n", probe.x(), probe.y(),
                   got.red(), got.green(), got.blue(), want.red(), want.green(), want.blue());
    }
  }
  if (delta >= 6.0 || !probes_match) {
    std::fprintf(stderr, "[pdf] groups export mean delta %f\n", delta);
    rendered.save(QStringLiteral("test-artifacts/ui_pdf_export_editable_groups_pdfium.png"));
    composite.save(QStringLiteral("test-artifacts/ui_pdf_export_editable_groups_composite.png"));
  }
  CHECK(delta < 6.0);
  CHECK(probes_match);
  // The canvas itself: Multiply darkens the paper, and the folder's overlap is not the
  // lower shape showing through the upper one.
  CHECK(composite.pixelColor(70, 50).green() < 130);
  CHECK(composite.pixelColor(180, 55).blue() < composite.pixelColor(145, 30).blue());

  // Without groups (the fallback) the same document still looks right, as pictures with
  // notices that name what flattened.
  const auto flattened_path = QStringLiteral("test-artifacts/ui_pdf_export_editable_groups_flattened.pdf");
  QFile::remove(flattened_path);
  patchy::ui::PdfExportOptions flattened_options{true, true};
  flattened_options.transparency_groups = false;
  std::vector<std::string> flattened_notices;
  patchy::ui::write_pdf_document_file(document, flattened_path, flattened_options, &flattened_notices);
  CHECK(!flattened_notices.empty());
  const QByteArray flattened_bytes = read_file_bytes(flattened_path);
  CHECK(!flattened_bytes.contains("/BM "));
  QPdfDocument flattened_reader;
  CHECK(flattened_reader.load(flattened_path) == QPdfDocument::Error::None);
  CHECK(flattened_reader.pageCount() == 1);
  const QImage flattened = over_white(flattened_reader.render(0, QSize(240, 200)));
  CHECK(mean_rgb_delta_over_white(flattened, composite) < 6.0);
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// A vector mask of several shape groups clips by the rasterizer's rule, each group even-odd
// and the groups combined in order by their op (GitHub issue 831: a PDF import makes nested
// clips Intersect groups, and one even-odd path of every subpath turned Stamp.ai's arrow
// buttons into 1 px rings). An Intersect pair, the same rectangle twice, and a Subtract
// first; PDFium agrees with the canvas.
void ui_pdf_export_editable_vector_masks_combine_like_canvas() {
  ensure_artifact_dir();
  patchy::Document document(240, 80, patchy::PixelFormat::rgba8());
  document.print_settings().horizontal_ppi = 72.0;
  document.print_settings().vertical_ppi = 72.0;
  document.add_pixel_layer("Paper", solid_pixels(240, 80, patchy::PixelFormat::rgba8(), QColor(250, 250, 245)));
  const auto rect_subpaths = [](double left, double top, double right, double bottom, std::int32_t group,
                                patchy::PathCombineOp op) {
    patchy::LiveShapeParams params;
    params.kind = patchy::LiveShapeKind::Rectangle;
    params.left = left;
    params.top = top;
    params.right = right;
    params.bottom = bottom;
    params.index = 0;
    patchy::populate_live_shape_box_corners(params);
    auto subpaths = patchy::generate_live_shape_subpaths(params);
    for (auto& subpath : subpaths) {
      subpath.shape_group = group;
      subpath.op = op;
    }
    return subpaths;
  };
  const auto masked = [&](const char* name, int left, const std::vector<std::vector<patchy::PathSubpath>>& groups) {
    auto layer = solid_rect_shape_layer(document, name, left, 10, left + 70, 70, {120, 120, 120}, 0.0);
    patchy::LayerVectorMask mask;
    for (const auto& group : groups) {
      mask.path.subpaths.insert(mask.path.subpaths.end(), group.begin(), group.end());
    }
    layer.set_vector_mask(std::move(mask));
    patchy::update_vector_mask_raster(layer, patchy::Rect::from_size(document.width(), document.height()));
    document.add_layer(std::move(layer));
  };
  // Outer 5..75 x 5..75 intersected with 20..60 x 25..55: the inner box.
  masked("Intersect", 0,
         {rect_subpaths(5, 5, 75, 75, 0, patchy::PathCombineOp::Add),
          rect_subpaths(20, 25, 60, 55, 1, patchy::PathCombineOp::Intersect)});
  // The same rectangle twice, both Add: that rectangle.
  masked("Twice", 80,
         {rect_subpaths(90, 20, 140, 60, 0, patchy::PathCombineOp::Add),
          rect_subpaths(90, 20, 140, 60, 1, patchy::PathCombineOp::Add)});
  // Subtract first: everything but 175..215 x 25..55.
  masked("Subtract", 160, {rect_subpaths(175, 25, 215, 55, 0, patchy::PathCombineOp::Subtract)});

  const auto path = QStringLiteral("test-artifacts/ui_pdf_export_editable_vector_masks.pdf");
  QFile::remove(path);
  std::vector<std::string> notices;
  patchy::ui::write_pdf_document_file(document, path, patchy::ui::PdfExportOptions{true, true}, &notices);
  CHECK(notices.empty());
  QPdfDocument reader;
  CHECK(reader.load(path) == QPdfDocument::Error::None);
  const QImage rendered = over_white(reader.render(0, QSize(240, 80)));
  const QImage composite = over_white(patchy::ui::qimage_from_document(document, true));
  const QColor gray(120, 120, 120);
  const QColor paper(250, 250, 245);
  // The canvas first, so the expectations are the compositor's.
  CHECK(color_close(composite.pixelColor(40, 40), gray, 2));
  CHECK(color_close(composite.pixelColor(10, 15), paper, 2));
  CHECK(color_close(composite.pixelColor(115, 40), gray, 2));
  CHECK(color_close(composite.pixelColor(165, 15), gray, 2));
  CHECK(color_close(composite.pixelColor(195, 40), paper, 2));
  for (const QPoint probe : {QPoint(40, 40), QPoint(10, 15), QPoint(115, 40), QPoint(165, 15), QPoint(195, 40)}) {
    if (!color_close(rendered.pixelColor(probe), composite.pixelColor(probe), 3)) {
      std::fprintf(stderr, "[pdf] vector mask at %d,%d: PDF %s canvas %s\n", probe.x(), probe.y(),
                   qPrintable(rendered.pixelColor(probe).name()), qPrintable(composite.pixelColor(probe).name()));
      rendered.save(QStringLiteral("test-artifacts/ui_pdf_export_editable_vector_masks_pdfium.png"));
    }
    CHECK(color_close(rendered.pixelColor(probe), composite.pixelColor(probe), 3));
  }
  CHECK(mean_rgb_delta_over_white(rendered, composite) < 3.0);
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// Transparency groups in a file of several pages: each page's groups are painted on pages
// of their own, in that page's size, and none of those is left as a page.
void ui_pdf_export_multipage_editable_groups_follow_their_page() {
  ensure_artifact_dir();
  std::vector<patchy::Document> documents;
  const std::array<QSize, 3> sizes = {QSize(200, 100), QSize(120, 160), QSize(90, 90)};
  for (std::size_t index = 0; index < sizes.size(); ++index) {
    patchy::Document document(sizes[index].width(), sizes[index].height(), patchy::PixelFormat::rgba8());
    document.print_settings().horizontal_ppi = 72.0;
    document.print_settings().vertical_ppi = 72.0;
    document.add_pixel_layer("Paper", solid_pixels(sizes[index].width(), sizes[index].height(),
                                                   patchy::PixelFormat::rgba8(), QColor(240, 240, 240)));
    if (index != 1) {  // the middle page has nothing to group
      auto layer = solid_rect_shape_layer(document, "Tint", 10, 10, 70, 70, {200, 100, 50}, 0.0);
      layer.set_blend_mode(index == 0 ? patchy::BlendMode::Multiply : patchy::BlendMode::Screen);
      document.add_layer(std::move(layer));
    }
    document.add_layer(solid_rect_shape_layer(document, "Plain", 40, 40, 85, 85, {20, 20, 200}, 0.0));
    documents.push_back(std::move(document));
  }
  std::vector<const patchy::Document*> pages;
  for (const auto& document : documents) {
    pages.push_back(&document);
  }
  const auto path = QStringLiteral("test-artifacts/ui_pdf_export_multipage_groups.pdf");
  QFile::remove(path);
  patchy::ui::PdfExportOptions options;
  options.editable_layers = true;
  std::vector<std::string> notices;
  CHECK(patchy::ui::write_multipage_pdf_file(pages, path, options, &notices));
  CHECK(notices.empty());

  const QByteArray bytes = read_file_bytes(path);
  const std::span<const std::uint8_t> span(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                           static_cast<std::size_t>(bytes.size()));
  CHECK(patchy::pdf::page_count(span) == 3);
  QPdfDocument reader;
  CHECK(reader.load(path) == QPdfDocument::Error::None);
  CHECK(reader.pageCount() == 3);
  for (int page = 0; page < 3 && page < reader.pageCount(); ++page) {
    const QSize size = sizes[static_cast<std::size_t>(page)];
    CHECK(std::abs(reader.pagePointSize(page).width() - size.width()) < 0.01);
    CHECK(std::abs(reader.pagePointSize(page).height() - size.height()) < 0.01);
    patchy::pdf::VectorReadOptions read_options;
    read_options.page = page;
    read_options.pixels_per_point = 1.0;
    const auto vectors = patchy::pdf::read_page_as_vectors(span, read_options);
    const auto& layers = std::as_const(vectors.document).layers();
    CHECK(vectors.image_layers == 1);
    CHECK(layers.size() == (page == 1 ? 2U : 3U));
    if (page != 1 && layers.size() == 3) {
      CHECK(layers[1].blend_mode() == (page == 0 ? patchy::BlendMode::Multiply : patchy::BlendMode::Screen));
      CHECK(layers[2].blend_mode() == patchy::BlendMode::Normal);
    }
    const QImage rendered = over_white(reader.render(page, size));
    const QImage composite =
        over_white(patchy::ui::qimage_from_document(documents[static_cast<std::size_t>(page)], true));
    CHECK(mean_rgb_delta_over_white(rendered, composite) < 6.0);
    CHECK(color_close(rendered.pixelColor(20, 20), composite.pixelColor(20, 20), 3));
  }
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// Registering a system font FILE as an application font makes Qt unable to embed that
// family in a PDF: QPdfEngine draws every glyph as a filled path instead, so editable
// PDF export loses its text (August 2026 - Segoe UI text from a PDF import came back out
// as shape layers). The UI-font bootstrap must therefore register nothing when the family
// is already installed.
void ui_font_bootstrap_never_registers_installed_families() {
  const QStringList with_arial = {QStringLiteral("Arial"), QStringLiteral("Consolas"), QStringLiteral("Tahoma")};
  CHECK(patchy::ui::installed_ui_font_family(with_arial) == QStringLiteral("Arial"));
  CHECK(patchy::ui::ui_font_files_to_register(with_arial).isEmpty());

  // Case-insensitive, and the preference order falls through to the next family.
  const QStringList with_segoe = {QStringLiteral("segoe ui"), QStringLiteral("Consolas")};
  CHECK(patchy::ui::installed_ui_font_family(with_segoe) == QStringLiteral("Segoe UI"));
  CHECK(patchy::ui::ui_font_files_to_register(with_segoe).isEmpty());
  const QStringList with_calibri = {QStringLiteral("Calibri")};
  CHECK(patchy::ui::installed_ui_font_family(with_calibri) == QStringLiteral("Calibri"));
  CHECK(patchy::ui::ui_font_files_to_register(with_calibri).isEmpty());

  // Only a Windows install with none of them falls back to registering files, where a UI
  // font at all beats PDF-embeddable text.
  const QStringList without = {QStringLiteral("Consolas"), QStringLiteral("Tahoma")};
  CHECK(patchy::ui::installed_ui_font_family(without).isEmpty());
  const auto files = patchy::ui::ui_font_files_to_register(without);
  CHECK(!files.isEmpty());
  CHECK(files.front().endsWith(QStringLiteral("arial.ttf")));

  // The real font database this suite runs against must not need any of them either:
  // the fixture fonts the harness registers are exactly the ones tests use.
  CHECK(patchy::ui::windows_ui_font_candidates().size() == 3);
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The codec and colour space that land in the file, and the pixels a decoder that is
// not the writer (PDFium) reads back. File sizes are never asserted: they flip with the
// content.
void ui_pdf_export_image_pages_pick_codec_and_channels() {
  ensure_artifact_dir();
  const auto gray = ramp_document(200, 100, true);
  const auto color = ramp_document(200, 100, false);
  const QImage gray_reference = patchy::ui::flat_export_qimage(gray, true);
  const QImage color_reference = patchy::ui::flat_export_qimage(color, true);

  // Gray, lossy: one-channel JPEG, no mask (every pixel is opaque).
  {
    const auto path = QStringLiteral("test-artifacts/ui_pdf_image_gray_jpeg.pdf");
    QFile::remove(path);
    patchy::ui::PdfExportOptions options;
    CHECK(patchy::ui::apply_pdf_image_quality(QStringLiteral("high"), options));
    patchy::ui::write_pdf_document_file(gray, path, options);
    const auto bytes = read_file_bytes(path);
    CHECK(bytes.contains("/DCTDecode"));
    CHECK(bytes.contains("/DeviceGray"));
    CHECK(!bytes.contains("/DeviceRGB"));
    CHECK(!bytes.contains("/SMask"));
    CHECK(!bytes.contains("/FlateDecode"));
    CHECK(bytes.contains("/Producer (Patchy)"));
    CHECK(mean_rgb_delta_over_white(render_pdf_page(path, 0, QSize(200, 100)), gray_reference) < 2.0);
  }
  // Gray, lossless: one-channel Flate, pixel exact.
  {
    const auto path = QStringLiteral("test-artifacts/ui_pdf_image_gray_flate.pdf");
    QFile::remove(path);
    patchy::ui::write_pdf_document_file(gray, path, patchy::ui::PdfExportOptions{true});
    const auto bytes = read_file_bytes(path);
    CHECK(bytes.contains("/FlateDecode"));
    CHECK(bytes.contains("/DeviceGray"));
    CHECK(!bytes.contains("/DeviceRGB"));
    CHECK(!bytes.contains("/DCTDecode"));
    CHECK(mean_rgb_delta_over_white(render_pdf_page(path, 0, QSize(200, 100)), gray_reference) < 0.01);
  }
  // Colour stays three channels in both modes; auto_grayscale off keeps a gray page RGB.
  {
    const auto path = QStringLiteral("test-artifacts/ui_pdf_image_color_flate.pdf");
    QFile::remove(path);
    patchy::ui::write_pdf_document_file(color, path, patchy::ui::PdfExportOptions{true});
    const auto bytes = read_file_bytes(path);
    CHECK(bytes.contains("/DeviceRGB"));
    CHECK(!bytes.contains("/DeviceGray"));
    CHECK(mean_rgb_delta_over_white(render_pdf_page(path, 0, QSize(200, 100)), color_reference) < 0.01);

    const auto lossy_path = QStringLiteral("test-artifacts/ui_pdf_image_color_jpeg.pdf");
    QFile::remove(lossy_path);
    patchy::ui::PdfExportOptions lossy{false};
    lossy.jpeg_quality = 90;
    patchy::ui::write_pdf_document_file(color, lossy_path, lossy);
    const auto lossy_bytes = read_file_bytes(lossy_path);
    CHECK(lossy_bytes.contains("/DCTDecode"));
    CHECK(lossy_bytes.contains("/DeviceRGB"));
    CHECK(mean_rgb_delta_over_white(render_pdf_page(lossy_path, 0, QSize(200, 100)), color_reference) < 4.0);

    const auto forced_path = QStringLiteral("test-artifacts/ui_pdf_image_gray_forced_rgb.pdf");
    QFile::remove(forced_path);
    patchy::ui::PdfExportOptions forced{true};
    forced.auto_grayscale = false;
    patchy::ui::write_pdf_document_file(gray, forced_path, forced);
    CHECK(read_file_bytes(forced_path).contains("/DeviceRGB"));
  }
  // A lower quality writes fewer bytes for the same page: the knob is wired through.
  {
    const auto high_path = QStringLiteral("test-artifacts/ui_pdf_image_q_high.pdf");
    const auto low_path = QStringLiteral("test-artifacts/ui_pdf_image_q_low.pdf");
    patchy::ui::PdfExportOptions high;
    patchy::ui::PdfExportOptions low;
    CHECK(patchy::ui::apply_pdf_image_quality(QStringLiteral("high"), high));
    CHECK(patchy::ui::apply_pdf_image_quality(QStringLiteral("low"), low));
    patchy::ui::write_pdf_document_file(color, high_path, high);
    patchy::ui::write_pdf_document_file(color, low_path, low);
    CHECK(QFileInfo(low_path).size() < QFileInfo(high_path).size());
  }
  // The lossless page also reads back through Patchy's own Qt-free reader as one image.
  {
    const auto bytes = read_file_bytes(QStringLiteral("test-artifacts/ui_pdf_image_gray_flate.pdf"));
    const std::span<const std::uint8_t> span(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                             static_cast<std::size_t>(bytes.size()));
    patchy::pdf::VectorReadOptions read_options;
    read_options.pixels_per_point = 100.0 / 72.0;
    const auto result = patchy::pdf::read_page_as_vectors(span, read_options);
    CHECK(result.image_layers == 1);
    CHECK(result.shape_layers == 0);
    CHECK(result.document.width() == 200);
    CHECK(result.document.height() == 100);
  }
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// Editable mode routes by content: a page that is one pixel layer can only ever be one
// image, so it takes the image writer (and its codecs); a page with a shape keeps Qt's
// engine, and in a multi-page file one such page sends every page that way.
void ui_pdf_export_editable_routes_single_raster_pages_to_image_writer() {
  ensure_artifact_dir();
  const auto raster = ramp_document(120, 80, true);
  CHECK(patchy::ui::pdf_detail::document_is_single_raster_layer(raster));

  patchy::Document with_shape(120, 80, patchy::PixelFormat::rgba8());
  with_shape.add_pixel_layer("Ramp", ramp_pixels(120, 80, true));
  with_shape.add_layer(solid_rect_shape_layer(with_shape, "Box", 10, 10, 60, 40, {200, 30, 30}, 0.0));
  CHECK(!patchy::ui::pdf_detail::document_is_single_raster_layer(with_shape));

  patchy::Document two_layers(120, 80, patchy::PixelFormat::rgba8());
  two_layers.add_pixel_layer("Bottom", ramp_pixels(120, 80, true));
  two_layers.add_pixel_layer("Top", ramp_pixels(120, 80, false));
  CHECK(!patchy::ui::pdf_detail::document_is_single_raster_layer(two_layers));
  // A hidden second layer is not content: the page is one image again.
  two_layers.layers()[1].set_visible(false);
  CHECK(patchy::ui::pdf_detail::document_is_single_raster_layer(two_layers));
  patchy::Document empty(120, 80, patchy::PixelFormat::rgba8());
  CHECK(!patchy::ui::pdf_detail::document_is_single_raster_layer(empty));

  patchy::ui::PdfExportOptions editable;
  CHECK(patchy::ui::apply_pdf_image_quality(QStringLiteral("medium"), editable));
  editable.editable_layers = true;

  const auto raster_path = QStringLiteral("test-artifacts/ui_pdf_editable_raster_page.pdf");
  QFile::remove(raster_path);
  patchy::ui::write_pdf_document_file(raster, raster_path, editable);
  const auto raster_bytes = read_file_bytes(raster_path);
  CHECK(raster_bytes.contains("/Producer (Patchy)"));
  CHECK(raster_bytes.contains("/DeviceGray"));
  CHECK(raster_bytes.contains("/DCTDecode"));

  const auto shape_path = QStringLiteral("test-artifacts/ui_pdf_editable_shape_page.pdf");
  QFile::remove(shape_path);
  patchy::ui::write_pdf_document_file(with_shape, shape_path, editable);
  CHECK(!read_file_bytes(shape_path).contains("/Producer (Patchy)"));

  const auto all_raster_path = QStringLiteral("test-artifacts/ui_pdf_editable_all_raster.pdf");
  const auto mixed_path = QStringLiteral("test-artifacts/ui_pdf_editable_mixed.pdf");
  QFile::remove(all_raster_path);
  QFile::remove(mixed_path);
  const std::array<const patchy::Document*, 2> all_raster{&raster, &raster};
  const std::array<const patchy::Document*, 2> mixed{&raster, &with_shape};
  CHECK(patchy::ui::write_multipage_pdf_file(all_raster, all_raster_path, editable));
  CHECK(patchy::ui::write_multipage_pdf_file(mixed, mixed_path, editable));
  CHECK(read_file_bytes(all_raster_path).contains("/Producer (Patchy)"));
  CHECK(!read_file_bytes(mixed_path).contains("/Producer (Patchy)"));
  QPdfDocument reader;
  CHECK(reader.load(all_raster_path) == QPdfDocument::Error::None);
  CHECK(reader.pageCount() == 2);
  CHECK(reader.load(mixed_path) == QPdfDocument::Error::None);
  CHECK(reader.pageCount() == 2);
  // The mixed file still holds the shape as a path.
  const auto mixed_bytes = read_file_bytes(mixed_path);
  const std::span<const std::uint8_t> mixed_span(reinterpret_cast<const std::uint8_t*>(mixed_bytes.constData()),
                                                 static_cast<std::size_t>(mixed_bytes.size()));
  patchy::pdf::VectorReadOptions second_page;
  second_page.page = 1;
  CHECK(patchy::pdf::read_page_as_vectors(mixed_span, second_page).shape_layers >= 1);
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// Many pages through the encode window (more pages than workers in flight), in order,
// each at its own size, and a cancel that leaves no file behind.
void ui_pdf_export_image_pages_keep_order_and_cancel_cleanly() {
  ensure_artifact_dir();
  std::vector<patchy::Document> documents;
  for (int index = 0; index < 9; ++index) {
    patchy::Document document(40 + index * 10, 60, patchy::PixelFormat::rgba8());
    document.print_settings().horizontal_ppi = 72.0;
    document.print_settings().vertical_ppi = 72.0;
    const auto shade = 20 + index * 25;
    document.add_pixel_layer("Page", solid_pixels(document.width(), 60, patchy::PixelFormat::rgba8(),
                                                  QColor(shade, shade, shade)));
    documents.push_back(std::move(document));
  }
  std::vector<const patchy::Document*> pages;
  for (const auto& document : documents) {
    pages.push_back(&document);
  }
  const auto path = QStringLiteral("test-artifacts/ui_pdf_image_pages_order.pdf");
  QFile::remove(path);
  std::vector<int> reported;
  CHECK(patchy::ui::write_multipage_pdf_file(pages, path, patchy::ui::PdfExportOptions{true}, nullptr,
                                             [&reported](int page, int count) {
                                               CHECK(count == 9);
                                               reported.push_back(page);
                                               return true;
                                             }));
  CHECK((reported == std::vector<int>{1, 2, 3, 4, 5, 6, 7, 8, 9}));
  QPdfDocument reader;
  CHECK(reader.load(path) == QPdfDocument::Error::None);
  CHECK(reader.pageCount() == 9);
  for (int index = 0; index < reader.pageCount(); ++index) {
    CHECK(std::abs(reader.pagePointSize(index).width() - (40.0 + index * 10.0)) < 0.5);
    const auto shade = 20 + index * 25;
    const QImage rendered = reader.render(index, QSize(40 + index * 10, 60));
    CHECK(color_close(rendered.pixelColor(20, 30), QColor(shade, shade, shade), 1));
  }

  const auto cancelled_path = QStringLiteral("test-artifacts/ui_pdf_image_pages_cancelled.pdf");
  QFile::remove(cancelled_path);
  CHECK(!patchy::ui::write_multipage_pdf_file(pages, cancelled_path, patchy::ui::PdfExportOptions{true}, nullptr,
                                              [](int page, int) { return page < 6; }));
  CHECK(!QFileInfo::exists(cancelled_path));
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// AGENTS.md "Never truncate a user's file in place": every PDF writer goes through a
// sibling temporary file. A cancelled or failed export, through the image writer or Qt's
// engine, leaves the file already at the destination byte for byte and no temporary;
// a finished one replaces it.
void ui_pdf_export_failure_keeps_existing_file() {
  ensure_artifact_dir();
  const auto dir = QFileInfo(QStringLiteral("test-artifacts")).absoluteFilePath() + QStringLiteral("/pdf-atomic");
  remove_test_scratch_dir(dir);
  CHECK(QDir().mkpath(dir));
  const auto entries = [&dir] {
    return QDir(dir).entryList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name);
  };
  const auto red = two_layer_pdf_page(QColor(200, 20, 30));
  const auto blue = two_layer_pdf_page(QColor(30, 20, 200));
  const auto path = dir + QStringLiteral("/existing.pdf");
  patchy::ui::write_pdf_document_file(red, path, patchy::ui::PdfExportOptions{true});
  const QByteArray original = read_file_bytes(path);
  CHECK(original.startsWith("%PDF-"));

  std::array<const patchy::Document*, 2> pages{&blue, &blue};
  const auto cancel_on_page_two = [](int page, int) { return page < 2; };
  // Image writer (flat) and Qt's engine (editable, two layers), each cancelled mid-file.
  CHECK(!patchy::ui::write_multipage_pdf_file(pages, path, patchy::ui::PdfExportOptions{true}, nullptr,
                                              cancel_on_page_two));
  CHECK(read_file_bytes(path) == original);
  CHECK(!patchy::ui::write_multipage_pdf_file(pages, path, patchy::ui::PdfExportOptions{true, true}, nullptr,
                                              cancel_on_page_two));
  CHECK(read_file_bytes(path) == original);
  CHECK(entries() == QStringList{QStringLiteral("existing.pdf")});

  // A destination the rename cannot replace (a folder stands in its place) fails through
  // both engines, keeps the folder, and leaves no temporary.
  const auto blocked = dir + QStringLiteral("/blocked.pdf");
  CHECK(QDir().mkpath(blocked + QStringLiteral("/child")));
  const auto throws = [](auto&& call) {
    try {
      call();
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  CHECK(throws([&] { patchy::ui::write_pdf_document_file(blue, blocked, patchy::ui::PdfExportOptions{true}); }));
  CHECK(throws([&] {
    patchy::ui::write_pdf_document_file(blue, blocked, patchy::ui::PdfExportOptions{true, true});
  }));
  CHECK(throws([&] {
    patchy::ui::write_multipage_pdf_file(pages, blocked, patchy::ui::PdfExportOptions{true, true});
  }));
  CHECK(QFileInfo(blocked + QStringLiteral("/child")).isDir());
  // A missing folder cannot even hold the temporary.
  const auto missing = dir + QStringLiteral("/missing/out.pdf");
  CHECK(throws([&] { patchy::ui::write_pdf_document_file(blue, missing, patchy::ui::PdfExportOptions{true}); }));
  CHECK(throws([&] {
    patchy::ui::write_pdf_document_file(blue, missing, patchy::ui::PdfExportOptions{true, true});
  }));
  CHECK(entries() == (QStringList{QStringLiteral("blocked.pdf"), QStringLiteral("existing.pdf")}));

  // Finished exports replace the file, through the flat-save entry point and both engines.
  patchy::ui::ImageSaveOptions save_options;
  save_options.pdf_lossless = true;
  patchy::ui::write_flat_image_file(blue, path, QStringLiteral("pdf"), save_options);
  const QByteArray flat = read_file_bytes(path);
  CHECK(flat.startsWith("%PDF-") && flat != original);
  CHECK(patchy::ui::write_multipage_pdf_file(pages, path, patchy::ui::PdfExportOptions{true, true}));
  QPdfDocument reader;
  CHECK(reader.load(path) == QPdfDocument::Error::None);
  CHECK(reader.pageCount() == 2);
  reader.close();
  CHECK(entries() == (QStringList{QStringLiteral("blocked.pdf"), QStringLiteral("existing.pdf")}));
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// AGENTS.md: every file-writing entry point gets a Unicode-path test. The temporary
// file takes the destination's name plus a suffix, so it must survive the same names.
void ui_pdf_export_writes_unicode_paths() {
  const auto dir = patchy::test::unicode_artifact_dir(u8"pdf-export");
  const auto page = two_layer_pdf_page(QColor(20, 160, 40));
  std::array<const patchy::Document*, 2> pages{&page, &page};
  std::vector<std::filesystem::path> expected;
  for (const auto stem : patchy::test::kUnicodePathStems) {
    const auto base = dir / patchy::test::unicode_path_piece(stem);
    auto flat = base;
    flat += ".pdf";
    auto editable = base;
    editable += " editable.pdf";
    auto multipage = base;
    multipage += " pages.pdf";
    patchy::ui::write_pdf_document_file(page, patchy::ui::to_qstring(flat), patchy::ui::PdfExportOptions{true});
    patchy::ui::write_pdf_document_file(page, patchy::ui::to_qstring(editable),
                                        patchy::ui::PdfExportOptions{true, true});
    CHECK(patchy::ui::write_multipage_pdf_file(pages, patchy::ui::to_qstring(multipage),
                                               patchy::ui::PdfExportOptions{true, true}));
    for (const auto& path : {flat, editable, multipage}) {
      QPdfDocument reader;
      CHECK(reader.load(patchy::ui::to_qstring(path)) == QPdfDocument::Error::None);
      CHECK(reader.pageCount() == (path == multipage ? 2 : 1));
      expected.push_back(path);
    }
  }
  auto printed = dir / patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem);
  printed += " print.pdf";
  auto settings = patchy::ui::default_print_settings(page, std::nullopt);
  CHECK(patchy::ui::write_print_pdf(patchy::ui::to_qstring(printed), page, settings,
                                    patchy::ui::default_print_page_layout(), QStringLiteral("page.psd")));
  CHECK(read_file_bytes(patchy::ui::to_qstring(printed)).startsWith("%PDF-"));
  expected.push_back(printed);
  CHECK(patchy::test::directory_holds_only(dir, expected));
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The preset ids are persisted and scripted. The older saveOptions/pdfLossless bool was
// rewritten to true after every flat save of any format, so it cannot be read as a
// choice: with the new key absent the answer is the default preset.
void ui_pdf_image_quality_presets_and_settings() {
  const auto presets = patchy::ui::pdf_image_quality_presets();
  CHECK(presets.size() == 4);
  CHECK(QLatin1String(presets[0].id) == QLatin1String("lossless"));
  CHECK(QLatin1String(presets[1].id) == QLatin1String("high"));
  CHECK(QLatin1String(presets[2].id) == QLatin1String("medium"));
  CHECK(QLatin1String(presets[3].id) == QLatin1String("low"));

  patchy::ui::PdfExportOptions options;
  CHECK(options.lossless);  // the struct default serves scripts and the CLI
  CHECK(patchy::ui::apply_pdf_image_quality(QStringLiteral("medium"), options));
  CHECK(!options.lossless);
  CHECK(options.jpeg_quality == 75);
  CHECK(!patchy::ui::apply_pdf_image_quality(QStringLiteral("ultra"), options));
  CHECK(options.jpeg_quality == 75);  // an unknown id changes nothing
  CHECK(patchy::ui::pdf_image_quality_id(true, 10) == QStringLiteral("lossless"));
  CHECK(patchy::ui::pdf_image_quality_id(false, 94) == QStringLiteral("high"));
  CHECK(patchy::ui::pdf_image_quality_id(false, 70) == QStringLiteral("medium"));
  CHECK(patchy::ui::pdf_image_quality_id(false, 1) == QStringLiteral("low"));

  auto settings = patchy::ui::app_settings();
  const auto previous_quality = settings.value(QStringLiteral("saveOptions/pdfImageQuality"));
  const auto previous_lossless = settings.value(QStringLiteral("saveOptions/pdfLossless"));
  const auto restore = qScopeGuard([previous_quality, previous_lossless] {
    auto restored = patchy::ui::app_settings();
    for (const auto& [key, value] : {std::pair{QStringLiteral("saveOptions/pdfImageQuality"), previous_quality},
                                     std::pair{QStringLiteral("saveOptions/pdfLossless"), previous_lossless}}) {
      if (value.isValid()) {
        restored.setValue(key, value);
      } else {
        restored.remove(key);
      }
    }
  });

  // A preset an earlier test or run stored decides the quality by itself.
  SettingsValueRestorer preset_setting(QStringLiteral("saveOptions/pdfPreset"));
  settings.remove(QStringLiteral("saveOptions/pdfPreset"));
  settings.remove(QStringLiteral("saveOptions/pdfImageQuality"));
  settings.setValue(QStringLiteral("saveOptions/pdfLossless"), true);
  CHECK(patchy::ui::stored_pdf_image_quality_id() == QStringLiteral("high"));
  auto defaults = patchy::ui::load_image_save_option_defaults();
  CHECK(!defaults.pdf_lossless);
  CHECK(defaults.pdf_jpeg_quality == 90);

  settings.setValue(QStringLiteral("saveOptions/pdfImageQuality"), QStringLiteral("nonsense"));
  CHECK(patchy::ui::stored_pdf_image_quality_id() == QStringLiteral("high"));

  patchy::ui::store_pdf_image_quality_id(QStringLiteral("lossless"));
  CHECK(settings.value(QStringLiteral("saveOptions/pdfImageQuality")).toString() == QStringLiteral("lossless"));
  CHECK(settings.value(QStringLiteral("saveOptions/pdfLossless")).toBool());  // older builds read this
  CHECK(patchy::ui::load_image_save_option_defaults().pdf_lossless);

  // Saving the defaults after any flat save round-trips the choice instead of resetting it.
  defaults = patchy::ui::load_image_save_option_defaults();
  defaults.pdf_lossless = false;
  defaults.pdf_jpeg_quality = 50;
  patchy::ui::save_image_save_option_defaults(defaults);
  CHECK(patchy::ui::stored_pdf_image_quality_id() == QStringLiteral("low"));
  CHECK(!settings.value(QStringLiteral("saveOptions/pdfLossless")).toBool());
  CHECK(patchy::ui::load_image_save_option_defaults().pdf_jpeg_quality == 50);
  patchy::ui::store_pdf_image_quality_id(QStringLiteral("ultra"));  // ignored
  CHECK(patchy::ui::stored_pdf_image_quality_id() == QStringLiteral("low"));
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The PDF Options dialog offers the presets, starts on the options it was given, and
// returns the pair the chosen preset stands for.
void ui_pdf_options_dialog_offers_image_quality_presets() {
  patchy::ui::ImageSaveOptions defaults;
  defaults.pdf_lossless = false;
  defaults.pdf_jpeg_quality = 90;
  bool saw_dialog = false;
  QTimer::singleShot(0, guarded([&saw_dialog] {
    auto* dialog = find_top_level_dialog(QStringLiteral("pdfSaveOptionsDialog"));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* quality = dialog->findChild<QComboBox*>(QStringLiteral("pdfImageQualityCombo"));
    CHECK(quality != nullptr);
    CHECK(dialog->findChild<QCheckBox*>(QStringLiteral("pdfLosslessCheck")) == nullptr);
    if (quality == nullptr) {
      dialog->reject();
      return;
    }
    CHECK(quality->count() == 4);
    CHECK(quality->currentData().toString() == QStringLiteral("high"));
    CHECK(quality->findData(QStringLiteral("lossless")) == 0);
    quality->setCurrentIndex(quality->findData(QStringLiteral("medium")));
    saw_dialog = true;
    dialog->accept();
  }));
  const auto chosen = patchy::ui::prompt_image_save_options(nullptr, QStringLiteral("pdf"), defaults);
  CHECK(saw_dialog);
  CHECK(chosen.has_value());
  if (chosen.has_value()) {
    CHECK(!chosen->pdf_lossless);
    CHECK(chosen->pdf_jpeg_quality == 75);
  }
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The point of the whole feature: a scanned PDF opened and exported again comes out
// with the image bytes it went in with. An edited page re-encodes, and only that page;
// undoing the edit brings its original bytes back.
void ui_pdf_pass_through_keeps_original_image_bytes() {
  ensure_artifact_dir();
  const std::vector<QByteArray> jpegs{gray_jpeg_bytes(300, 200, 60), gray_jpeg_bytes(300, 200, 35)};
  CHECK(jpegs[0] != jpegs[1]);
  const auto source_path = QStringLiteral("test-artifacts/ui_pdf_pass_through_source.pdf");
  {
    QFile file(source_path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(scanned_pdf_bytes(jpegs, QSize(300, 200), QSizeF(144.0, 96.0), 90));
  }

  patchy::ui::PdfImportOptions import_options;
  import_options.pages = {0, 1};
  import_options.resolution_ppi = 150;
  import_options.separate_documents = true;
  QString error;
  auto imported = patchy::ui::load_pdf_document(source_path, import_options, QString(), &error);
  CHECK(imported.has_value());
  if (!imported.has_value() || imported->extra_documents.size() != 1) {
    CHECK(false);
    return;
  }
  auto& first = imported->document;
  auto& second = imported->extra_documents.front().document;
  // /Rotate 90 swaps the axes: 96 x 144 pt at 150 ppi.
  CHECK(first.width() == 200 && first.height() == 300);
  const auto first_source = std::as_const(first).metadata().pdf_source_page;
  CHECK(first_source != nullptr);
  if (first_source == nullptr) {
    return;
  }
  CHECK(first_source->composite_hash_valid);
  CHECK(first_source->filter == "DCTDecode");
  CHECK(first_source->rotate == 90);
  CHECK(first_source->document_width == 200 && first_source->document_height == 300);
  CHECK(std::as_const(second).metadata().pdf_source_page != nullptr);

  const std::array<const patchy::Document*, 2> pages{&first, &second};
  patchy::ui::PdfExportOptions options;
  CHECK(patchy::ui::apply_pdf_image_quality(QStringLiteral("low"), options));
  options.editable_layers = true;  // the Export Multi-Page PDF default
  CHECK(options.keep_original_image_data);

  const auto out_path = QStringLiteral("test-artifacts/ui_pdf_pass_through_out.pdf");
  QFile::remove(out_path);
  CHECK(patchy::ui::write_multipage_pdf_file(pages, out_path, options));
  std::vector<int> rotations;
  auto streams = page_image_streams(out_path, &rotations);
  CHECK(streams.size() == 2);
  if (streams.size() != 2) {
    return;
  }
  CHECK(streams[0] == jpegs[0]);
  CHECK(streams[1] == jpegs[1]);
  CHECK((rotations == std::vector<int>{90, 90}));
  // And it still looks like the source to a decoder that is neither writer.
  const QImage original = render_pdf_page(source_path, 0, QSize(200, 300));
  const QImage round_trip = render_pdf_page(out_path, 0, QSize(200, 300));
  CHECK(mean_rgb_delta_over_white(original, round_trip) < 0.01);

  // A second generation passes through too: the written file probes like the source.
  auto reimported = patchy::ui::load_pdf_document(out_path, import_options, QString(), &error);
  CHECK(reimported.has_value());
  if (reimported.has_value()) {
    const auto again = std::as_const(reimported->document).metadata().pdf_source_page;
    CHECK(again != nullptr && again->image_bytes != nullptr &&
          QByteArray(reinterpret_cast<const char*>(again->image_bytes->data()),
                     static_cast<qsizetype>(again->image_bytes->size())) == jpegs[0]);
  }

  // Edit one pixel of page 1: that page re-encodes (gray JPEG at the chosen quality),
  // page 2 still passes through.
  {
    // The page is opaque on its white paper (an RGB layer) or not (RGBA): edit pixel 10.
    auto& layer = first.layers().front();
    const auto pixel = static_cast<std::size_t>(10U * std::as_const(layer).pixels().format().channels);
    auto row = layer.pixels().row(10);
    const auto before = row[pixel];
    row[pixel] = static_cast<std::uint8_t>(before ^ 0xFFU);
    row[pixel + 1U] = row[pixel];
    row[pixel + 2U] = row[pixel];
    const auto edited_path = QStringLiteral("test-artifacts/ui_pdf_pass_through_edited.pdf");
    QFile::remove(edited_path);
    CHECK(patchy::ui::write_multipage_pdf_file(pages, edited_path, options));
    const auto edited = page_image_streams(edited_path);
    CHECK(edited.size() == 2);
    if (edited.size() == 2) {
      CHECK(edited[0] != jpegs[0]);
      CHECK(edited[0].startsWith("\xFF\xD8"));  // a fresh JPEG, not the source's
      CHECK(edited[1] == jpegs[1]);
    }
    // Undo: the same pixels as at import are the same page again.
    row[pixel] = before;
    row[pixel + 1U] = before;
    row[pixel + 2U] = before;
    const auto undone_path = QStringLiteral("test-artifacts/ui_pdf_pass_through_undone.pdf");
    QFile::remove(undone_path);
    CHECK(patchy::ui::write_multipage_pdf_file(pages, undone_path, options));
    const auto undone = page_image_streams(undone_path);
    CHECK(undone.size() == 2 && undone[0] == jpegs[0]);
  }

  // A hidden extra layer changes nothing anyone can see; a visible one does.
  {
    first.add_pixel_layer("Note", solid_pixels(200, 300, patchy::PixelFormat::rgba8(), QColor(255, 0, 0, 90)));
    first.layers().back().set_visible(false);
    const auto hidden_path = QStringLiteral("test-artifacts/ui_pdf_pass_through_hidden_layer.pdf");
    QFile::remove(hidden_path);
    patchy::ui::write_pdf_document_file(first, hidden_path, options);
    const auto hidden = page_image_streams(hidden_path);
    CHECK(hidden.size() == 1 && hidden[0] == jpegs[0]);
    first.layers().back().set_visible(true);
    const auto visible_path = QStringLiteral("test-artifacts/ui_pdf_pass_through_visible_layer.pdf");
    QFile::remove(visible_path);
    patchy::ui::write_pdf_document_file(first, visible_path, options);
    CHECK(!read_file_bytes(visible_path).contains(jpegs[0]));
    first.layers().back().set_visible(false);
  }

  // Off means off, and a changed resolution is a different page even with the same pixels.
  {
    auto forced = options;
    forced.keep_original_image_data = false;
    const auto forced_path = QStringLiteral("test-artifacts/ui_pdf_pass_through_forced.pdf");
    QFile::remove(forced_path);
    patchy::ui::write_pdf_document_file(second, forced_path, forced);
    const auto streams_forced = page_image_streams(forced_path);
    CHECK(streams_forced.size() == 1 && streams_forced[0] != jpegs[1]);

    second.print_settings().horizontal_ppi = 300.0;
    second.print_settings().vertical_ppi = 300.0;
    const auto resized_path = QStringLiteral("test-artifacts/ui_pdf_pass_through_resized.pdf");
    QFile::remove(resized_path);
    patchy::ui::write_pdf_document_file(second, resized_path, options);
    const auto streams_resized = page_image_streams(resized_path);
    CHECK(streams_resized.size() == 1 && streams_resized[0] != jpegs[1]);
  }
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// Imports that are not "this document is that page" keep no original data: a trimmed
// page, and several pages stacked as layers.
void ui_pdf_pass_through_is_not_captured_for_trimmed_or_stacked_pages() {
  ensure_artifact_dir();
  // A white border around a dark block, so the trim has something to remove.
  QImage bordered(300, 200, QImage::Format_Grayscale8);
  bordered.fill(255);
  for (int y = 40; y < 160; ++y) {
    std::memset(bordered.scanLine(y) + 60, 30, 180);
  }
  QByteArray jpeg;
  {
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    QImageWriter writer(&buffer, "JPEG");
    writer.setQuality(95);
    CHECK(writer.write(bordered));
  }
  const auto source_path = QStringLiteral("test-artifacts/ui_pdf_pass_through_trim_source.pdf");
  {
    QFile file(source_path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(scanned_pdf_bytes({jpeg, jpeg}, QSize(300, 200), QSizeF(144.0, 96.0), 0));
  }
  QString error;
  patchy::ui::PdfImportOptions trimmed;
  trimmed.pages = {0};
  trimmed.resolution_ppi = 150;
  trimmed.separate_documents = true;
  trimmed.trim_to_bounding_box = true;
  const auto trimmed_result = patchy::ui::load_pdf_document(source_path, trimmed, QString(), &error);
  CHECK(trimmed_result.has_value());
  if (trimmed_result.has_value()) {
    CHECK(trimmed_result->document.width() < 300);
    CHECK(std::as_const(trimmed_result->document).metadata().pdf_source_page == nullptr);
  }
  patchy::ui::PdfImportOptions stacked;
  stacked.pages = {0, 1};
  stacked.resolution_ppi = 150;
  const auto stacked_result = patchy::ui::load_pdf_document(source_path, stacked, QString(), &error);
  CHECK(stacked_result.has_value());
  if (stacked_result.has_value()) {
    CHECK(stacked_result->document.layers().size() == 2);
    CHECK(std::as_const(stacked_result->document).metadata().pdf_source_page == nullptr);
  }
  // One page as a layer IS that page.
  stacked.pages = {1};
  const auto single = patchy::ui::load_pdf_document(source_path, stacked, QString(), &error);
  CHECK(single.has_value() && std::as_const(single->document).metadata().pdf_source_page != nullptr);
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The page picker shows before any thumbnail exists (every thumbnail is a PDFium page
// render, and a long scanned PDF used to render them all first), fills them in from a
// timer, and says how much memory the selection will take when that is a real number.
void ui_pdf_import_dialog_fills_thumbnails_lazily_and_estimates_memory() {
  ensure_artifact_dir();
  const auto path = QStringLiteral("test-artifacts/ui_pdf_import_lazy_thumbnails.pdf");
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    // Two 200 x 200 inch pages: at 300 ppi each clamps to 20000 x 20000 px, 1.5 GB of RGBA.
    const std::vector<QByteArray> jpegs{gray_jpeg_bytes(64, 64, 80), gray_jpeg_bytes(64, 64, 70)};
    file.write(scanned_pdf_bytes(jpegs, QSize(64, 64), QSizeF(14400.0, 14400.0), 0));
  }
  patchy::ui::MainWindow window;
  show_window(window);

  constexpr int kPendingRole = Qt::UserRole + 1;
  auto first_look = std::make_shared<bool>(false);
  auto done = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [first_look, done] {
    auto* dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
    if (dialog == nullptr) {
      return false;
    }
    auto* pages = dialog->findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* size_label = dialog->findChild<QLabel*>(QStringLiteral("pdfImportSizeLabel"));
    auto* resolution = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    if (pages == nullptr || size_label == nullptr || resolution == nullptr) {
      return false;
    }
    if (!*first_look) {
      *first_look = true;
      CHECK(pages->count() == 2);
      // Every row has its placeholder icon from the start, so text never shifts.
      for (int row = 0; row < pages->count(); ++row) {
        CHECK(!pages->item(row)->icon().isNull());
      }
      resolution->setCurrentText(QStringLiteral("300"));
      pages->selectAll();
      CHECK(size_label->text().contains(QStringLiteral("20000")));
      CHECK(size_label->text().contains(QStringLiteral("GB")));
      resolution->setCurrentText(QStringLiteral("12"));
      CHECK(!size_label->text().contains(QStringLiteral("GB")));  // 2400 px pages: not worth a line
    }
    for (int row = 0; row < pages->count(); ++row) {
      if (pages->item(row)->data(kPendingRole).toBool()) {
        return false;  // the timer has not reached this row yet
      }
    }
    // With nothing left to render the timer stops itself, one tick after the last row.
    auto* timer = dialog->findChild<QTimer*>(QStringLiteral("pdfImportThumbnailTimer"));
    if (timer == nullptr || timer->isActive()) {
      return false;
    }
    // Filled in: a rendered thumbnail is not the transparent placeholder.
    const QImage thumbnail = pages->item(0)->icon().pixmap(96, 96).toImage();
    bool any_opaque = false;
    for (int y = 0; y < thumbnail.height() && !any_opaque; ++y) {
      for (int x = 0; x < thumbnail.width() && !any_opaque; ++x) {
        any_opaque = qAlpha(thumbnail.pixel(x, y)) != 0;
      }
    }
    CHECK(any_opaque);
    *done = true;
    dialog->reject();
    return true;
  };
  drive_modal_dialog(step);
  const auto sessions_before = patchy::ui::MainWindowTestAccess::session_count(window);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  CHECK(*first_look);
  CHECK(*done);
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == sessions_before);  // cancelled: nothing opened
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The checkbox is a question only for a document that still carries original data.
void ui_pdf_options_dialog_offers_keep_original_only_with_source_data() {
  for (const bool available : {true, false}) {
    patchy::ui::ImageSaveOptions defaults;
    defaults.pdf_original_image_data_available = available;
    defaults.pdf_keep_original_images = true;
    bool saw_dialog = false;
    QTimer::singleShot(0, guarded([&saw_dialog, available] {
      auto* dialog = find_top_level_dialog(QStringLiteral("pdfSaveOptionsDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* keep = dialog->findChild<QCheckBox*>(QStringLiteral("pdfKeepOriginalCheck"));
      CHECK(keep != nullptr);
      if (keep != nullptr) {
        CHECK(keep->isVisible() == available);
        CHECK(keep->isChecked());
        keep->setChecked(false);
      }
      saw_dialog = true;
      dialog->accept();
    }));
    const auto chosen = patchy::ui::prompt_image_save_options(nullptr, QStringLiteral("pdf"), defaults);
    CHECK(saw_dialog);
    CHECK(chosen.has_value());
    if (chosen.has_value()) {
      // The hidden checkbox of a document with no original data changes nothing.
      CHECK(chosen->pdf_keep_original_images == !available);
    }
  }
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The PDF Options dialog after the flatten-or-keep choice: the fidelity warning is
// visible exactly when layers are kept, and the export Scale combo (pixel-only) grays out
// with it; the choice itself is never persisted as a save default.
void ui_pdf_options_dialog_shows_editable_warning() {
  for (const bool keep_layers : {true, false}) {
    patchy::ui::ImageSaveOptions defaults;
    defaults.pdf_editable_layers = keep_layers;
    bool saw_dialog = false;
    QTimer::singleShot(0, guarded([&saw_dialog, keep_layers] {
      auto* dialog = find_top_level_dialog(QStringLiteral("pdfSaveOptionsDialog"));
      CHECK(dialog != nullptr);
      if (dialog == nullptr) {
        return;
      }
      auto* warning = dialog->findChild<QLabel*>(QStringLiteral("pdfEditableLayersWarning"));
      auto* scale = dialog->findChild<QComboBox*>(QStringLiteral("exportScaleCombo"));
      CHECK(warning != nullptr);
      CHECK(scale != nullptr);
      if (warning == nullptr || scale == nullptr) {
        dialog->reject();
        return;
      }
      CHECK(dialog->findChild<QCheckBox*>(QStringLiteral("pdfEditableLayersCheck")) == nullptr);
      CHECK(warning->isVisible() == keep_layers);
      CHECK(warning->text().contains(QStringLiteral("may not look")));
      CHECK(scale->isEnabled() == !keep_layers);
      scale->setCurrentIndex(std::max(0, scale->findData(4)));
      // Missing-font handling only matters while text is kept as text.
      auto* missing_fonts = dialog->findChild<QCheckBox*>(QStringLiteral("pdfMissingFontsAsImagesCheck"));
      CHECK(missing_fonts != nullptr);
      if (missing_fonts != nullptr) {
        CHECK(missing_fonts->isVisible() == keep_layers);
        CHECK(!missing_fonts->isChecked());
        missing_fonts->setChecked(true);
      }
      saw_dialog = true;
      dialog->accept();
    }));
    const auto chosen =
        patchy::ui::prompt_image_save_options(nullptr, QStringLiteral("pdf"), defaults, /*for_export*/ true);
    CHECK(saw_dialog);
    CHECK(chosen.has_value());
    if (!chosen.has_value()) {
      continue;
    }
    CHECK(chosen->pdf_editable_layers == keep_layers);
    // Vectors scale with the page; the pixel scale only applies to the flattened image.
    CHECK(chosen->export_scale == (keep_layers ? 1 : 4));
    // The hidden checkbox of a flattened save changes nothing.
    CHECK(chosen->pdf_missing_fonts_as_images == keep_layers);
  }
  patchy::ui::app_settings().setValue(QStringLiteral("saveOptions/exportScale"), 1);  // leave no 4x behind

  // The choice persists with the other save-option defaults under its own key.
  {
    auto settings = patchy::ui::app_settings();
    const auto previous = settings.value(QStringLiteral("saveOptions/pdfMissingFontsAsImages"));
    const auto current = patchy::ui::load_image_save_option_defaults();
    auto to_save = current;
    to_save.pdf_missing_fonts_as_images = true;
    patchy::ui::save_image_save_option_defaults(to_save);
    CHECK(settings.value(QStringLiteral("saveOptions/pdfMissingFontsAsImages")).toBool());
    CHECK(patchy::ui::load_image_save_option_defaults().pdf_missing_fonts_as_images);
    to_save.pdf_missing_fonts_as_images = false;
    patchy::ui::save_image_save_option_defaults(to_save);
    CHECK(!patchy::ui::load_image_save_option_defaults().pdf_missing_fonts_as_images);
    patchy::ui::save_image_save_option_defaults(current);
    if (previous.isValid()) {
      settings.setValue(QStringLiteral("saveOptions/pdfMissingFontsAsImages"), previous);
    } else {
      settings.remove(QStringLiteral("saveOptions/pdfMissingFontsAsImages"));
    }
  }
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The flatten-or-keep question and its preference: "ask" raises the three-way dialog
// (Remember writes the policy), a set policy answers silently, Cancel answers nothing.
void ui_pdf_layer_choice_dialog_and_preference() {
  auto settings = patchy::ui::app_settings();
  const auto previous = settings.value(QStringLiteral("saveOptions/pdfLayerPolicy"));
  settings.setValue(QStringLiteral("saveOptions/pdfLayerPolicy"), QStringLiteral("ask"));
  patchy::ui::MainWindow window;
  show_window(window);

  const auto drive = [](const char* button_text, bool remember) {
    QTimer::singleShot(0, guarded([button_text, remember] {
      auto* box = qobject_cast<QMessageBox*>(find_top_level_dialog(QStringLiteral("pdfLayersMessageBox")));
      CHECK(box != nullptr);
      if (box == nullptr) {
        return;
      }
      CHECK(box->informativeText().contains(QStringLiteral("may not look exactly like the canvas")));
      if (auto* check = box->checkBox()) {
        check->setChecked(remember);
      }
      if (button_text == nullptr) {
        box->reject();
        return;
      }
      for (auto* button : box->buttons()) {
        if (button->text().contains(QString::fromUtf8(button_text))) {
          button->click();
          return;
        }
      }
      CHECK(false);  // button not found
    }));
  };

  drive(nullptr, false);
  auto choice = patchy::ui::MainWindowTestAccess::resolve_pdf_layer_choice(window, false);
  CHECK(!choice.has_value());
  CHECK(settings.value(QStringLiteral("saveOptions/pdfLayerPolicy")).toString() == QStringLiteral("ask"));

  drive("Flatten", false);
  choice = patchy::ui::MainWindowTestAccess::resolve_pdf_layer_choice(window, true);
  CHECK(choice.has_value() && !*choice);
  CHECK(settings.value(QStringLiteral("saveOptions/pdfLayerPolicy")).toString() == QStringLiteral("ask"));

  drive("Keep", true);
  choice = patchy::ui::MainWindowTestAccess::resolve_pdf_layer_choice(window, false);
  CHECK(choice.has_value() && *choice);
  CHECK(settings.value(QStringLiteral("saveOptions/pdfLayerPolicy")).toString() == QStringLiteral("editable"));

  // A remembered policy answers without any dialog (a stray box would fail the lookup below).
  bool stray_dialog = false;
  QTimer::singleShot(0, [&stray_dialog] {
    stray_dialog = find_top_level_dialog(QStringLiteral("pdfLayersMessageBox")) != nullptr;
  });
  choice = patchy::ui::MainWindowTestAccess::resolve_pdf_layer_choice(window, false);
  QApplication::processEvents();
  CHECK(choice.has_value() && *choice);
  CHECK(!stray_dialog);
  settings.setValue(QStringLiteral("saveOptions/pdfLayerPolicy"), QStringLiteral("flatten"));
  choice = patchy::ui::MainWindowTestAccess::resolve_pdf_layer_choice(window, true);
  CHECK(choice.has_value() && !*choice);

  if (previous.isValid()) {
    settings.setValue(QStringLiteral("saveOptions/pdfLayerPolicy"), previous);
  } else {
    settings.remove(QStringLiteral("saveOptions/pdfLayerPolicy"));
  }
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// End to end through save_document_to_path: a layered document saved to .pdf follows the
// policy. "editable" writes the shape as a path; "flatten" writes one picture.
void ui_pdf_save_follows_layer_policy() {
  ensure_artifact_dir();
  auto settings = patchy::ui::app_settings();
  const auto previous = settings.value(QStringLiteral("saveOptions/pdfLayerPolicy"));
  patchy::Document built(120, 80, patchy::PixelFormat::rgba8());
  built.print_settings().horizontal_ppi = 72.0;
  built.print_settings().vertical_ppi = 72.0;
  built.add_pixel_layer("Paper", solid_pixels(120, 80, patchy::PixelFormat::rgba8(), QColor(240, 240, 240)));
  built.add_layer(solid_rect_shape_layer(built, "Badge", 10, 10, 60, 50, {200, 30, 30}, 0.0));
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(built), QStringLiteral("PDF Policy"));
  show_window(window);

  const auto read_back = [](const QString& path) {
    const QByteArray bytes = read_file_bytes(path);
    patchy::pdf::VectorReadOptions read_options;
    read_options.pixels_per_point = 1.0;
    return patchy::pdf::read_page_as_vectors(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                      static_cast<std::size_t>(bytes.size())),
        read_options);
  };
  // No options object: the save consults the preference, the way a scripted or
  // already-confirmed save does.
  settings.setValue(QStringLiteral("saveOptions/pdfLayerPolicy"), QStringLiteral("editable"));
  const auto editable_path = QStringLiteral("test-artifacts/ui_pdf_policy_editable.pdf");
  QFile::remove(editable_path);
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, editable_path));
  CHECK(QFileInfo::exists(editable_path));
  const auto editable = read_back(editable_path);
  CHECK(editable.shape_layers >= 1);
  CHECK(editable.image_layers >= 1);
  CHECK(window.statusBar()->currentMessage().contains(QStringLiteral("copy")));

  settings.setValue(QStringLiteral("saveOptions/pdfLayerPolicy"), QStringLiteral("flatten"));
  const auto flat_path = QStringLiteral("test-artifacts/ui_pdf_policy_flat.pdf");
  QFile::remove(flat_path);
  CHECK(patchy::ui::MainWindowTestAccess::save_document_to_path(window, flat_path));
  CHECK(QFileInfo::exists(flat_path));
  const auto flat = read_back(flat_path);
  CHECK(flat.shape_layers == 0);
  CHECK(flat.image_layers == 1);

  if (previous.isValid()) {
    settings.setValue(QStringLiteral("saveOptions/pdfLayerPolicy"), previous);
  } else {
    settings.remove(QStringLiteral("saveOptions/pdfLayerPolicy"));
  }
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
void ui_pdf_import_builds_one_layer_per_page() {
  ensure_artifact_dir();
  const auto path = QStringLiteral("test-artifacts/ui_pdf_import_two_pages.pdf");
  QFile::remove(path);
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(two_page_pdf_bytes());
  }
  CHECK(patchy::ui::pdf_import_is_available());
  CHECK(patchy::ui::is_pdf_extension(QStringLiteral("PDF")));
  const auto bytes = two_page_pdf_bytes();
  CHECK(patchy::ui::bytes_look_like_pdf(
      std::span(reinterpret_cast<const std::uint8_t*>(bytes.constData()), static_cast<std::size_t>(bytes.size()))));

  patchy::ui::PdfImportOptions options;
  options.pages = {0, 1};
  options.resolution_ppi = 72;
  QString error;
  auto result = patchy::ui::load_pdf_document(path, options, QString(), &error);
  CHECK(result.has_value());
  if (!result.has_value()) {
    return;
  }
  const auto& document = result->document;
  // Canvas is the per-axis maximum across pages; page 2 is narrower and taller.
  CHECK(document.width() == 144);
  CHECK(document.height() == 144);
  CHECK(document.layers().size() == 2);
  CHECK(document.layers()[0].name() == "Page 1");
  CHECK(document.layers()[1].name() == "Page 2");
  // Only the first page starts visible, matching the image-sequence import.
  CHECK(document.layers()[0].visible());
  CHECK(!document.layers()[1].visible());
  // The import resolution becomes the document's, so Image Size and print agree with it.
  CHECK(std::abs(document.print_settings().horizontal_ppi - 72.0) < 0.01);
  CHECK(std::abs(document.print_settings().vertical_ppi - 72.0) < 0.01);
  CHECK(!result->notices.empty());
  CHECK(result->notices.front().find("rasterized") != std::string::npos);

  // Progress reports every selected page in order; cancelling keeps the pages done so
  // far and says where it stopped.
  patchy::ui::PdfImportOptions separate;
  separate.pages = {0, 1};
  separate.resolution_ppi = 72;
  separate.separate_documents = true;
  std::vector<std::pair<int, int>> reported;
  separate.progress = [&reported](int position, int count) {
    reported.emplace_back(position, count);
    return position < 2;
  };
  auto partial = patchy::ui::load_pdf_document(path, separate, QString(), &error);
  CHECK(partial.has_value());
  if (partial.has_value()) {
    CHECK(reported == (std::vector<std::pair<int, int>>{{1, 2}, {2, 2}}));
    CHECK(partial->document.width() == 144);
    CHECK(partial->extra_documents.empty());
    CHECK(partial->document_title == QStringLiteral("Page 1"));
    bool stopped_notice = false;
    for (const auto& notice : partial->notices) {
      stopped_notice = stopped_notice || notice.find("stopped after 1 of 2") != std::string::npos;
    }
    CHECK(stopped_notice);
  }

  // A single-page selection still works and names the layer after the real page number.
  patchy::ui::PdfImportOptions second_only;
  second_only.pages = {1};
  second_only.resolution_ppi = 72;
  auto single = patchy::ui::load_pdf_document(path, second_only, QString(), &error);
  CHECK(single.has_value());
  if (single.has_value()) {
    CHECK(single->document.layers().size() == 1);
    CHECK(single->document.layers()[0].name() == "Page 2");
    CHECK(single->document.width() == 72);
    CHECK(single->document.height() == 144);
  }

}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The page picker starts with every page selected and page 1 as the current row, so
// Import with the list untouched opens the whole file.
void ui_pdf_import_dialog_starts_with_all_pages_selected() {
  const auto path = QStringLiteral("test-artifacts/ui_pdf_import_all_pages.pdf");
  QFile::remove(path);
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(two_page_pdf_bytes());
  }
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = patchy::ui::MainWindowTestAccess::session_count(window);

  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    auto* dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
    if (dialog == nullptr) {
      return false;
    }
    auto* pages = dialog->findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* resolution = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* mode = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* pages_target = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    auto* import_button = dialog->findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    if (pages == nullptr || resolution == nullptr || mode == nullptr || pages_target == nullptr ||
        import_button == nullptr) {
      return false;
    }
    CHECK(pages->count() == 2);
    CHECK(pages->selectedItems().size() == 2);
    CHECK(pages->currentRow() == 0);
    pages_target->setCurrentIndex(std::max(0, pages_target->findData(QStringLiteral("documents"))));
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("flatten"))));
    resolution->setCurrentText(QStringLiteral("72"));
    // Changing the options keeps the selection.
    CHECK(pages->selectedItems().size() == 2);
    CHECK(import_button->isEnabled());
    import_button->click();
    *clicked = true;
    return true;
  };
  drive_modal_dialog(step);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);
  // Both pages opened, each as its own document.
  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == sessions_before + 2);
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
void ui_pdf_import_dialog_opens_selected_pages() {
  const auto path = QStringLiteral("test-artifacts/ui_pdf_import_dialog.pdf");
  QFile::remove(path);
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(two_page_pdf_bytes());
  }
  patchy::ui::MainWindow window;
  show_window(window);

  // The Open command routes a .pdf through the page picker, so the dialog has to be
  // driven from a timer while open_document_path blocks in its exec() loop.
  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    auto* dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
    if (dialog == nullptr) {
      return false;
    }
    auto* pages = dialog->findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* resolution = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* mode = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* import_button = dialog->findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    if (pages == nullptr || resolution == nullptr || mode == nullptr || import_button == nullptr) {
      return false;
    }
    CHECK(pages->count() == 2);
    // This test pins the FLATTEN path (layer-per-page raster); the mode persists in
    // settings and editable is the default, so it is selected explicitly. Likewise the
    // pages target: separate documents is the default, layers is what this pins.
    auto* pages_target = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    CHECK(pages_target != nullptr);
    if (pages_target != nullptr) {
      pages_target->setCurrentIndex(std::max(0, pages_target->findData(QStringLiteral("layers"))));
    }
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("flatten"))));
    resolution->setCurrentText(QStringLiteral("72"));
    pages->selectAll();
    CHECK(import_button->isEnabled());
    import_button->click();
    *clicked = true;
    return true;
  };
  drive_modal_dialog(step);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);

  auto& opened = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(opened.width() == 144);
  CHECK(opened.height() == 144);
  CHECK(opened.layers().size() == 2);
  // One folder per page, page 1 on top and the only one shown, each holding its page.
  if (opened.layers().size() == 2) {
    const auto& top = std::as_const(opened).layers()[1];
    const auto& bottom = std::as_const(opened).layers()[0];
    CHECK(top.name() == "Page 1" && top.kind() == patchy::LayerKind::Group && top.visible());
    CHECK(bottom.name() == "Page 2" && bottom.kind() == patchy::LayerKind::Group && !bottom.visible());
    CHECK(top.children().size() == 1U && bottom.children().size() == 1U);
    CHECK(top.metadata().at(patchy::kLayerMetadataPdfPageRect) == "0,0,144,72");
  }
  CHECK(patchy::ui::MainWindowTestAccess::active_session_path(window) == path);
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The default target: every selected page opens as its own document, page 1 first and
// active, each at its own size, titled after the file and page.
void ui_pdf_import_dialog_opens_pages_as_documents() {
  const auto path = QStringLiteral("test-artifacts/ui_pdf_import_documents.pdf");
  QFile::remove(path);
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(two_page_pdf_bytes());
  }
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = patchy::ui::MainWindowTestAccess::session_count(window);

  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    auto* dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
    if (dialog == nullptr) {
      return false;
    }
    auto* pages = dialog->findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* resolution = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* mode = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* pages_target = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    auto* size_label = dialog->findChild<QLabel*>(QStringLiteral("pdfImportSizeLabel"));
    auto* import_button = dialog->findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    if (pages == nullptr || resolution == nullptr || mode == nullptr || pages_target == nullptr ||
        size_label == nullptr || import_button == nullptr) {
      return false;
    }
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("flatten"))));
    pages_target->setCurrentIndex(std::max(0, pages_target->findData(QStringLiteral("documents"))));
    resolution->setCurrentText(QStringLiteral("72"));
    pages->selectAll();
    QApplication::processEvents();
    CHECK(size_label->text().startsWith(QStringLiteral("2 document")));
    import_button->click();
    *clicked = true;
    return true;
  };
  drive_modal_dialog(step);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);

  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == sessions_before + 2);
  if (patchy::ui::MainWindowTestAccess::session_count(window) != sessions_before + 2) {
    return;
  }
  // Page 1 (144 x 72 pt at 72 ppi) is the active session and carries the file path;
  // page 2 (72 x 144) is its own pathless session.
  auto& first = patchy::ui::MainWindowTestAccess::session_document(window, sessions_before);
  auto& second = patchy::ui::MainWindowTestAccess::session_document(window, sessions_before + 1);
  CHECK(&patchy::ui::MainWindowTestAccess::document(window) == &first);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_path(window) == path);
  CHECK(first.width() == 144 && first.height() == 72);
  CHECK(second.width() == 72 && second.height() == 144);
  CHECK(first.layers().size() == 1 && second.layers().size() == 1);
  CHECK(first.layers().size() == 1 && first.layers()[0].name() == "Page 1");
  CHECK(second.layers().size() == 1 && second.layers()[0].name() == "Page 2");
  CHECK(second.layers().size() == 1 && second.layers()[0].visible());
  CHECK(std::abs(second.print_settings().horizontal_ppi - 72.0) < 0.01);
  CHECK(patchy::ui::MainWindowTestAccess::session_title(window, sessions_before)
            .endsWith(QStringLiteral("ui_pdf_import_documents.pdf - Page 1")));
  CHECK(patchy::ui::MainWindowTestAccess::session_title(window, sessions_before + 1)
            .endsWith(QStringLiteral("ui_pdf_import_documents.pdf - Page 2")));

  // Pages after the first open in the BACKGROUND: a tab each, but page 1 never stopped
  // being the current tab and the active canvas. Selecting page 2's tab (the real user
  // path, through the tab widget) activates it and fits its never-shown canvas.
  auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("documentTabs"));
  CHECK(tabs != nullptr);
  if (tabs == nullptr) {
    return;
  }
  CHECK(tabs->count() == static_cast<int>(sessions_before + 2));
  auto* first_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(tabs->currentWidget() == first_canvas);
  CHECK(patchy::ui::MainWindowTestAccess::document_for_canvas(window, first_canvas) == &first);
  const int second_tab = tabs->count() - 1;
  tabs->setCurrentIndex(second_tab);
  QApplication::processEvents();
  QApplication::processEvents();
  auto* second_canvas = patchy::ui::MainWindowTestAccess::canvas(window);
  CHECK(second_canvas != first_canvas);
  CHECK(patchy::ui::MainWindowTestAccess::document_for_canvas(window, second_canvas) == &second);
  CHECK(&patchy::ui::MainWindowTestAccess::document(window) == &second);
  // Fitted to the size it actually has, with the same no-enlarging fit every open uses
  // (a document never opens above 100%): fitting again changes nothing. Comparing with
  // the enlarging fit_to_view() only held where the offscreen screen was small enough
  // that both fits agreed (macOS, Linux), and failed on Windows.
  const double fitted_zoom = second_canvas->zoom();
  second_canvas->fit_to_view_without_enlarging();
  CHECK(std::abs(second_canvas->zoom() - fitted_zoom) < 1e-9);
  // The view was fitted at all (a 72 x 144 px page is smaller than any window-sized
  // canvas, so the capped fit lands on 100%).
  CHECK(std::abs(second_canvas->view_zoom() - 1.0) < 1e-9);
  // Going back and forth does not refit a view the user may have changed.
  second_canvas->set_zoom(0.5);
  tabs->setCurrentIndex(static_cast<int>(sessions_before));
  QApplication::processEvents();
  tabs->setCurrentIndex(second_tab);
  QApplication::processEvents();
  QApplication::processEvents();
  CHECK(std::abs(patchy::ui::MainWindowTestAccess::canvas(window)->zoom() - 0.5) < 1e-9);
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// Editable import used to bring in one page no matter the selection; with separate
// documents every selected page gets the vector reader.
void ui_pdf_import_editable_opens_every_selected_page() {
  const auto path = QStringLiteral("test-artifacts/ui_pdf_import_editable_pages.pdf");
  QFile::remove(path);
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(two_page_editable_pdf_bytes());
  }
  patchy::ui::MainWindow window;
  show_window(window);
  const auto sessions_before = patchy::ui::MainWindowTestAccess::session_count(window);

  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    auto* dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
    if (dialog == nullptr) {
      return false;
    }
    auto* pages = dialog->findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* resolution = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* mode = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* pages_target = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    auto* import_button = dialog->findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    if (pages == nullptr || resolution == nullptr || mode == nullptr || pages_target == nullptr ||
        import_button == nullptr) {
      return false;
    }
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
    pages_target->setCurrentIndex(std::max(0, pages_target->findData(QStringLiteral("documents"))));
    resolution->setCurrentText(QStringLiteral("72"));
    if (auto* paper = dialog->findChild<QCheckBox*>(QStringLiteral("pdfImportWhiteBackgroundCheck"))) {
      paper->setChecked(false);
    }
    pages->selectAll();
    import_button->click();
    *clicked = true;
    return true;
  };
  drive_modal_dialog(step);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);

  CHECK(patchy::ui::MainWindowTestAccess::session_count(window) == sessions_before + 2);
  if (patchy::ui::MainWindowTestAccess::session_count(window) != sessions_before + 2) {
    return;
  }
  auto& first = patchy::ui::MainWindowTestAccess::session_document(window, sessions_before);
  auto& second = patchy::ui::MainWindowTestAccess::session_document(window, sessions_before + 1);
  CHECK(&patchy::ui::MainWindowTestAccess::document(window) == &first);
  CHECK(first.width() == 200 && first.height() == 100);
  CHECK(second.width() == 50 && second.height() == 50);
  CHECK(first.layers().size() == 1 && patchy::layer_is_vector_shape(first.layers()[0]));
  CHECK(second.layers().size() == 1 && patchy::layer_is_vector_shape(second.layers()[0]));
  if (second.layers().size() == 1 && second.layers()[0].vector_shape() != nullptr) {
    CHECK(second.layers()[0].vector_shape()->fill.color.red == 255);
  }
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
void ui_pdf_import_editable_mode_builds_vector_and_text_layers() {
  const auto path = QStringLiteral("test-artifacts/ui_pdf_import_editable.pdf");
  QFile::remove(path);
  {
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(editable_pdf_bytes());
  }
  patchy::ui::MainWindow window;
  show_window(window);

  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    auto* dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
    if (dialog == nullptr) {
      return false;
    }
    auto* resolution = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* mode = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* annotations = dialog->findChild<QCheckBox*>(QStringLiteral("pdfImportAnnotationsCheck"));
    auto* import_button = dialog->findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    if (resolution == nullptr || mode == nullptr || annotations == nullptr || import_button == nullptr) {
      return false;
    }
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
    // The raster-only toggles gray out in editable mode.
    CHECK(!annotations->isEnabled());
    resolution->setCurrentText(QStringLiteral("144"));
    // The paper layer stays on (the default): an editable page gets a white Background
    // under its artwork (GitHub issue 153).
    if (auto* paper = dialog->findChild<QCheckBox*>(QStringLiteral("pdfImportWhiteBackgroundCheck"))) {
      paper->setChecked(true);
    }
    import_button->click();
    *clicked = true;
    return true;
  };
  drive_modal_dialog(step);
  patchy::ui::MainWindowTestAccess::open_document_path(window, path);
  CHECK(*clicked);

  auto& opened = patchy::ui::MainWindowTestAccess::document(window);
  // 200 x 100 points at 144 ppi doubles the canvas, and the resolution rides along.
  CHECK(opened.width() == 400);
  CHECK(opened.height() == 200);
  CHECK(std::abs(opened.print_settings().horizontal_ppi - 144.0) < 0.01);
  CHECK(opened.layers().size() == 3);
  if (opened.layers().size() != 3) {
    return;
  }
  const auto& paper = opened.layers()[0];
  CHECK(paper.name() == "Background");
  CHECK(paper.bounds().width == 400 && paper.bounds().height == 200);
  if (!paper.pixels().empty()) {
    const auto* corner = paper.pixels().pixel(0, 0);
    CHECK(corner[0] == 255 && corner[1] == 255 && corner[2] == 255);
  }

  const auto& shape = opened.layers()[1];
  CHECK(patchy::layer_is_vector_shape(shape));
  CHECK(shape.vector_shape() != nullptr);
  if (shape.vector_shape() != nullptr) {
    CHECK(shape.vector_shape()->fill.color.blue == 255);
  }

  // The text layer arrived rendered: the post-open pass rasterized it through the
  // reader's matrix and stamped the standard transformed-text metadata.
  const auto& text = opened.layers()[2];
  CHECK(patchy::layer_is_text(text));
  CHECK(text.metadata().at(patchy::kLayerMetadataText) == "Hello PDF");
  CHECK(!text.metadata().contains(patchy::kLayerMetadataPdfPendingText));
  CHECK(text.metadata().contains(patchy::kLayerMetadataTextTransform));
  CHECK(!text.pixels().empty());
  // 18 pt at 144 ppi renders 36 px tall, so the glyph block must be at least that
  // wide for a nine-character run, and its top must sit above the baseline row.
  CHECK(text.bounds().width > 36);
  const double baseline_document_y = 200.0 - 60.0 * 2.0;  // flipped, then scaled
  CHECK(text.bounds().y < static_cast<std::int32_t>(baseline_document_y));
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// The whole feature end to end on a real document: the untracked brochure fixture
// imports editable, and the composite is saved as a visual-QA artifact.
void ui_pdf_local_brochure_editable_import_composites_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "HoloVCS_C2_A4_Brochure.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  const auto fixture = QString::fromStdString(fixture_path.string());
  ensure_artifact_dir();
  patchy::ui::MainWindow window;
  show_window(window);

  auto clicked = std::make_shared<bool>(false);
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked] {
    auto* dialog = find_top_level_dialog(QStringLiteral("pdfImportDialog"));
    if (dialog == nullptr) {
      return false;
    }
    auto* resolution = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportResolutionCombo"));
    auto* mode = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportModeCombo"));
    auto* import_button = dialog->findChild<QPushButton*>(QStringLiteral("pdfImportButton"));
    auto* pages = dialog->findChild<QListWidget*>(QStringLiteral("pdfImportPagesList"));
    auto* target = dialog->findChild<QComboBox*>(QStringLiteral("pdfImportPagesTargetCombo"));
    if (resolution == nullptr || mode == nullptr || import_button == nullptr || pages == nullptr ||
        target == nullptr || pages->count() == 0) {
      return false;
    }
    // The dialog starts with every page selected; this test reads page 1 as one document.
    pages->clearSelection();
    pages->item(0)->setSelected(true);
    target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
    mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
    resolution->setCurrentText(QStringLiteral("96"));
    import_button->click();
    *clicked = true;
    return true;
  };
  drive_modal_dialog(step);
  patchy::ui::MainWindowTestAccess::open_document_path(window, fixture);
  CHECK(*clicked);

  auto& opened = patchy::ui::MainWindowTestAccess::document(window);
  // A4 at 96 ppi.
  CHECK(std::abs(opened.width() - 794) <= 2);
  CHECK(std::abs(opened.height() - 1123) <= 2);
  CHECK(opened.layers().size() > 400);

  int rendered_text = 0;
  int pending_text = 0;
  int smart_objects_with_pixels = 0;
  for (const auto& layer : opened.layers()) {
    if (patchy::layer_is_text(layer)) {
      if (layer.metadata().contains(patchy::kLayerMetadataPdfPendingText)) {
        ++pending_text;
      } else if (!layer.pixels().empty()) {
        ++rendered_text;
      }
    } else if (patchy::layer_is_smart_object(layer) && !layer.pixels().empty()) {
      ++smart_objects_with_pixels;
    }
  }
  // Every text layer got rasterized by the post-open pass, and both images decoded.
  CHECK(pending_text == 0);
  CHECK(rendered_text >= 30);
  CHECK(smart_objects_with_pixels == 2);

  const auto composite = patchy::ui::qimage_from_document(opened, false);
  CHECK(!composite.isNull());
  CHECK(composite.save(QStringLiteral("test-artifacts/ui_pdf_brochure_editable.png")));
  // Not blank: the page background is warm off-white with dark panels and text.
  int dark_pixels = 0;
  for (int y = 0; y < composite.height(); y += 7) {
    for (int x = 0; x < composite.width(); x += 7) {
      if (qGray(composite.pixel(x, y)) < 96) {
        ++dark_pixels;
      }
    }
  }
  CHECK(dark_pixels > 200);
}
#endif

#if defined(PATCHY_HAVE_QT_PDF)
// Issue 778's file, an Illustrator 9 PDF from 2000, through the real Import PDF dialog:
// its images carry predictor settings for 4-bit samples around 8-bit data, every letter
// is its own Tj, and two captions are outlined glyphs whose subpaths are left open. The
// composites are saved as visual-QA artifacts, the flattened import beside the editable one.
void ui_pdf_local_stamp_editable_import_matches_flattened_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  const auto fixture = QString::fromStdString(fixture_path.string());
  ensure_artifact_dir();

  // 144 ppi: the 792 x 612 pt page is 1584 x 1224 px, two pixels per point.
  constexpr double kScale = 2.0;
  // The flattened reference needs the whole page; the box is put back as it was found.
  auto trim_before = std::make_shared<std::optional<bool>>();
  const auto import_as = [&fixture, trim_before](patchy::ui::MainWindow& window, const QString& mode_name) {
    auto clicked = std::make_shared<bool>(false);
    auto step = std::make_shared<std::function<bool()>>();
    *step = [clicked, mode_name, trim_before] {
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
      target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
      mode->setCurrentIndex(std::max(0, mode->findData(mode_name)));
      resolution->setCurrentText(QStringLiteral("144"));
      if (auto* paper = dialog->findChild<QCheckBox*>(QStringLiteral("pdfImportWhiteBackgroundCheck"))) {
        paper->setChecked(true);
      }
      if (auto* trim = dialog->findChild<QCheckBox*>(QStringLiteral("pdfImportTrimCheck"))) {
        if (!trim_before->has_value()) {
          *trim_before = trim->isChecked();
          trim->setChecked(false);
        } else {
          trim->setChecked(**trim_before);
        }
      }
      import_button->click();
      *clicked = true;
      return true;
    };
    drive_modal_dialog(step);
    patchy::ui::MainWindowTestAccess::open_document_path(window, fixture);
    CHECK(*clicked);
  };

  QImage flattened;
  {
    patchy::ui::MainWindow window;
    show_window(window);
    import_as(window, QStringLiteral("flatten"));
    flattened = patchy::ui::qimage_from_document(patchy::ui::MainWindowTestAccess::document(window), false)
                    .convertToFormat(QImage::Format_ARGB32);
    CHECK(flattened.save(QStringLiteral("test-artifacts/ui_pdf_stamp_flattened.png")));
  }

  patchy::ui::MainWindow window;
  show_window(window);
  import_as(window, QStringLiteral("editable"));
  auto& opened = patchy::ui::MainWindowTestAccess::document(window);
  CHECK(opened.width() == 1584 && opened.height() == 1224);
  const auto composite = patchy::ui::qimage_from_document(opened, false).convertToFormat(QImage::Format_ARGB32);
  CHECK(!composite.isNull());
  CHECK(composite.save(QStringLiteral("test-artifacts/ui_pdf_stamp_editable.png")));
  CHECK(flattened.size() == composite.size());

  // The layer list, for whoever reads the artifact folder after a failure.
  {
    QFile listing(QStringLiteral("test-artifacts/ui_pdf_stamp_editable_layers.txt"));
    CHECK(listing.open(QIODevice::WriteOnly | QIODevice::Truncate));
    for (const auto& layer : std::as_const(opened).layers()) {
      const auto bounds = layer.bounds();
      const char* kind = patchy::layer_is_text(layer)            ? "text"
                         : patchy::layer_is_smart_object(layer)  ? "image"
                         : patchy::layer_is_vector_shape(layer)  ? "shape"
                                                                 : "pixel";
      listing.write(QStringLiteral("%1\t%2\tblend %3\topacity %4\t%5,%6 %7x%8\n")
                        .arg(QString::fromLatin1(kind), QString::fromStdString(layer.name()))
                        .arg(static_cast<int>(layer.blend_mode()))
                        .arg(static_cast<double>(layer.opacity()), 0, 'f', 2)
                        .arg(bounds.x)
                        .arg(bounds.y)
                        .arg(bounds.width)
                        .arg(bounds.height)
                        .toUtf8());
    }
  }

  // Text: a line Illustrator wrote letter by letter is one layer, so the page has a few
  // dozen text layers instead of several hundred.
  int text_layers = 0;
  bool saw_trademark_line = false;
  bool saw_single_letter_run = false;
  for (const auto& layer : std::as_const(opened).layers()) {
    if (!patchy::layer_is_text(layer)) {
      continue;
    }
    ++text_layers;
    CHECK(!layer.metadata().contains(patchy::kLayerMetadataPdfPendingText));
    const auto& text = layer.metadata().at(patchy::kLayerMetadataText);
    if (text.find("Adobe, and Illustrator are either registered trademarks or trademarks of Adobe Systems Incorporated") == 0) {
      saw_trademark_line = true;
    }
    if (text == "d") {
      saw_single_letter_run = true;
    }
    // A joined line keeps the width the file gave it, whatever font stands in for Myriad:
    // its ink ends just short of where the last letter's advance does (page pixels, from
    // the file's own moves and widths).
    const auto ends_near = [&layer](double intended_end) {
      const double right = static_cast<double>(layer.bounds().x) + static_cast<double>(layer.bounds().width);
      return right >= intended_end - 6.0 && right <= intended_end + 2.0;
    };
    if (text == "Stamp Collectors") {
      CHECK(layer.bounds().x >= 1144 && layer.bounds().x <= 1150);
      CHECK(ends_near(1346.1));
    } else if (text == "Wissenschaft") {
      CHECK(ends_near(597.4));
    } else if (text == "e-mail") {
      CHECK(ends_near(1266.3));
    }
  }
  CHECK(saw_trademark_line);
  CHECK(!saw_single_letter_run);
  CHECK(text_layers > 10 && text_layers < 80);

  // Images: the embedded sources hold the picture the file means (samples decoded with
  // the predictor's byte step rounded up), not colour noise.
  int images = 0;
  for (const auto& layer : std::as_const(opened).layers()) {
    if (!patchy::layer_is_smart_object(layer)) {
      continue;
    }
    ++images;
    CHECK(!layer.pixels().empty());
    const auto* source = opened.metadata().smart_objects.find(patchy::smart_object_source_uuid(layer));
    CHECK(source != nullptr && source->file_bytes != nullptr);
    if (source == nullptr || source->file_bytes == nullptr) {
      continue;
    }
    const auto picture = QImage::fromData(QByteArray::fromRawData(
                                              reinterpret_cast<const char*>(source->file_bytes->data()),
                                              static_cast<qsizetype>(source->file_bytes->size())))
                             .convertToFormat(QImage::Format_ARGB32);
    if (picture.width() == 352 && picture.height() == 405) {
      CHECK(picture.pixel(176, 202) == qRgba(137, 120, 136, 255));
      CHECK(picture.pixel(100, 150) == qRgba(88, 86, 87, 255));
      CHECK(picture.pixel(351, 404) == qRgba(151, 134, 150, 255));
    } else {
      CHECK(picture.width() == 224 && picture.height() == 191);
      CHECK(picture.pixel(112, 95) == qRgba(182, 109, 92, 255));
      CHECK(picture.pixel(100, 150) == qRgba(184, 102, 90, 255));
      // The soft mask: clear at the corner, opaque to the last row (its predictor rows
      // do not line up with the image's, and the data ends in a partial one).
      CHECK(qAlpha(picture.pixel(10, 20)) == 0);
      CHECK(picture.pixel(223, 190) == qRgba(191, 166, 165, 255));
    }
  }
  CHECK(images == 3);

  // The two outlined captions of the Credits layer, in page points (origin -90, 702):
  // black "artwork created with" above a black box, white "Adobe Illustrator" inside it.
  const auto count_pixels = [&composite, kScale](double left, double bottom, double right, double top, bool dark) {
    int count = 0;
    const int x0 = static_cast<int>(std::floor((left + 90.0) * kScale));
    const int x1 = static_cast<int>(std::ceil((right + 90.0) * kScale));
    const int y0 = static_cast<int>(std::floor((702.0 - top) * kScale));
    const int y1 = static_cast<int>(std::ceil((702.0 - bottom) * kScale));
    for (int y = std::max(0, y0); y < std::min(composite.height(), y1); ++y) {
      for (int x = std::max(0, x0); x < std::min(composite.width(), x1); ++x) {
        const int gray = qGray(composite.pixel(x, y));
        count += (dark ? gray < 96 : gray > 180) ? 1 : 0;
      }
    }
    return count;
  };
  CHECK(count_pixels(109.0, 140.0, 200.0, 147.0, true) > 150);    // black letters on the paper
  CHECK(count_pixels(112.0, 116.0, 262.0, 134.0, false) > 400);   // white letters in the box
  CHECK(count_pixels(112.0, 116.0, 262.0, 134.0, true) > 2000);   // the box itself

  // Blend modes set on a whole Illustrator group, each a form XObject with a transparency
  // group whose own content starts by setting Normal: Overlay on the first stamp's
  // "NIPPON" (orange on the stamp's paper, not the dark red it is written in) and
  // Multiply on the two "3" digits of the last stamp. The boxes are the forms' /BBox.
  struct RegionColor {
    double red{0.0};
    double green{0.0};
    double blue{0.0};
    int darkest{255};
  };
  const auto region_color = [kScale](const QImage& image, double left, double bottom, double right, double top) {
    RegionColor result;
    const int x0 = std::max(0, static_cast<int>(std::floor((left + 90.0) * kScale)));
    const int x1 = std::min(image.width(), static_cast<int>(std::ceil((right + 90.0) * kScale)));
    const int y0 = std::max(0, static_cast<int>(std::floor((702.0 - top) * kScale)));
    const int y1 = std::min(image.height(), static_cast<int>(std::ceil((702.0 - bottom) * kScale)));
    int count = 0;
    for (int y = y0; y < y1; ++y) {
      for (int x = x0; x < x1; ++x) {
        const QRgb pixel = image.pixel(x, y);
        result.red += qRed(pixel);
        result.green += qGreen(pixel);
        result.blue += qBlue(pixel);
        result.darkest = std::min(result.darkest, qGray(pixel));
        ++count;
      }
    }
    if (count > 0) {
      result.red /= count;
      result.green /= count;
      result.blue /= count;
    }
    return result;
  };
  const auto matches_flattened = [&](double left, double bottom, double right, double top, double slack) {
    const auto editable = region_color(composite, left, bottom, right, top);
    const auto reference = region_color(flattened, left, bottom, right, top);
    return std::abs(editable.red - reference.red) <= slack && std::abs(editable.green - reference.green) <= slack &&
           std::abs(editable.blue - reference.blue) <= slack;
  };
  // The digits are outlines, so the two imports draw the same pixels.
  CHECK(matches_flattened(581.82324, 442.0, 590.55371, 454.99561, 6.0));
  CHECK(matches_flattened(591.47168, 442.0, 600.20117, 454.99561, 6.0));
  // "NIPPON" is live text in a substituted font: the average agrees more loosely, and
  // nothing in the box is anywhere near as dark as the unblended ink.
  CHECK(matches_flattened(24.60254, 450.23291, 46.10449, 457.25928, 16.0));
  CHECK(region_color(composite, 24.60254, 450.23291, 46.10449, 457.25928).darkest > 110);
  int multiply_shapes = 0;
  bool nippon_overlay = false;
  for (const auto& layer : std::as_const(opened).layers()) {
    if (patchy::layer_is_vector_shape(layer) && layer.blend_mode() == patchy::BlendMode::Multiply) {
      ++multiply_shapes;
    }
    if (patchy::layer_is_text(layer) && layer.blend_mode() == patchy::BlendMode::Overlay &&
        layer.metadata().at(patchy::kLayerMetadataText) == "NIPPON") {
      nippon_overlay = true;
    }
  }
  // Four shapes painted Multiply themselves, and the two digits through their groups.
  CHECK(multiply_shapes == 6);
  CHECK(nippon_overlay);
}

// Issue 778, follow-up 2: the Stamp file's editable import has no "no Unicode mapping" note.
// Its one unmapped code was the line feed Illustrator shows after a paragraph's last line,
// which draws nothing. The Import Notes box, if any, is saved for the issue's shots.
void ui_pdf_local_stamp_import_has_no_unmapped_font_note_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  const auto fixture = QString::fromStdString(fixture_path.string());
  ensure_artifact_dir();
  SettingsValueRestorer notes_setting(QStringLiteral("imports/showPsdWarningsAndInfo"));
  patchy::ui::app_settings().setValue(QStringLiteral("imports/showPsdWarningsAndInfo"), true);
  patchy::ui::MainWindow window;
  show_window(window);

  auto clicked = std::make_shared<bool>(false);
  auto notes_box_text = std::make_shared<QString>();
  auto step = std::make_shared<std::function<bool()>>();
  *step = [clicked, notes_box_text] {
    if (!*clicked) {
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
      target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
      mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
      resolution->setCurrentText(QStringLiteral("144"));
      *clicked = true;
      import_button->click();
      return true;
    }
    return true;
  };
  // The Import Notes box opens after the import, from a later event; poll for it.
  QTimer poller;
  int polls = 0;
  QObject::connect(&poller, &QTimer::timeout, [&poller, &polls, notes_box_text] {
    if (++polls > 3000) {
      poller.stop();
      return;
    }
    for (auto* widget : QApplication::topLevelWidgets()) {
      auto* box = qobject_cast<QMessageBox*>(widget);
      if (box != nullptr && box->objectName() == QStringLiteral("importNoticesMessageBox") && box->isVisible()) {
        *notes_box_text = box->text();
        box->grab().save(QStringLiteral("test-artifacts/ui_pdf_stamp_import_notes.png"));
        box->accept();
        poller.stop();
        return;
      }
    }
  });
  poller.start(10);
  drive_modal_dialog(step);
  patchy::ui::MainWindowTestAccess::open_document_path(window, fixture);
  CHECK(*clicked);
  process_events_for(500);
  poller.stop();
  const auto notes = patchy::ui::MainWindowTestAccess::active_session_import_notes(window);
  std::printf("  Import Notes box: %s\n  session notes: %s\n", qPrintable(*notes_box_text),
              qPrintable(notes.join(QStringLiteral(" | "))));
  std::fflush(stdout);
  CHECK(!notes_box_text->contains(QStringLiteral("no Unicode mapping")));
  CHECK(std::none_of(notes.cbegin(), notes.cend(),
                     [](const QString& note) { return note.contains(QStringLiteral("no Unicode mapping")); }));
}

// Issue 778, follow-up 2: editing the small credit lines at the foot of the Stamp page, at
// 100%, 150% and 50%. A click with the Type tool opens each line, Escape leaves it, and a click
// goes from one line straight into the next, then the view zooms with the line open. Leaving a
// line rebuilds only its own row of the page's 375 (a full rebuild took 0.6 to 0.8 s on each
// Escape). Prints how long each step takes and what the canvas repainted.
void ui_pdf_local_stamp_footer_text_edit_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  const auto fixture = QString::fromStdString(fixture_path.string());
  SettingsValueRestorer escape_setting(QStringLiteral("input/escapeCommitsText"));
  patchy::ui::app_settings().setValue(QStringLiteral("input/escapeCommitsText"), true);

  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1400, 1000);
  QApplication::processEvents();
  {
    auto clicked = std::make_shared<bool>(false);
    auto step = std::make_shared<std::function<bool()>>();
    *step = [clicked] {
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
      target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
      mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
      resolution->setCurrentText(QStringLiteral("144"));
      import_button->click();
      *clicked = true;
      return true;
    };
    drive_modal_dialog(step);
    patchy::ui::MainWindowTestAccess::open_document_path(window, fixture);
    CHECK(*clicked);
  }
  auto* canvas = require_canvas(window);
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  std::vector<std::pair<std::string, patchy::Rect>> footer;
  for (const auto& layer : document.layers()) {
    if (!patchy::layer_is_text(layer)) {
      continue;
    }
    const auto bounds = layer.bounds();
    if (bounds.y > document.height() * 7 / 10 && bounds.height < 40) {
      footer.emplace_back(layer.metadata().at(patchy::kLayerMetadataText).substr(0, 24), bounds);
    }
  }
  std::printf("  footer text layers: %zu of document %dx%d\n", footer.size(), document.width(), document.height());
  CHECK(footer.size() >= 2);
  if (footer.size() < 2) {
    return;
  }
  canvas->set_zoom(1.0);
  QApplication::processEvents();

  struct PaintCounter : QObject {
    int paints{0};
    QRegion region;
    bool eventFilter(QObject* watched, QEvent* event) override {
      if (event->type() == QEvent::Paint) {
        ++paints;
        region += static_cast<QPaintEvent*>(event)->region();
      }
      return QObject::eventFilter(watched, event);
    }
  };
  PaintCounter counter;
  canvas->installEventFilter(&counter);
  const auto report = [&](const char* step, const std::string& text, qint64 handler_ms, qint64 settle_ms) {
    const auto box = counter.region.boundingRect();
    std::printf("  %-12s %-26s handler %4lld ms, settle %4lld ms, %3d paints, painted %d,%d %dx%d (%lld rects)\n", step,
                text.c_str(), static_cast<long long>(handler_ms), static_cast<long long>(settle_ms), counter.paints,
                box.x(), box.y(), box.width(), box.height(), static_cast<long long>(counter.region.rectCount()));
    std::fflush(stdout);
    counter.paints = 0;
    counter.region = QRegion();
  };
  const auto widget_point = [&](const patchy::Rect& bounds) {
    return canvas->widget_position_for_document_point(QPoint(bounds.x + 4, bounds.y + bounds.height / 2));
  };
  const auto settle = [] {
    QElapsedTimer timer;
    timer.start();
    process_events_for(600);
    return timer.elapsed() - 600;
  };

  // The Type tool's own action (the Layers panel filter menu has a "Type" entry too).
  const auto select_type_tool = [&window] {
    for (auto* action : window.findChildren<QAction*>()) {
      if (action->text().remove(QLatin1Char('&')) == QStringLiteral("Type") && action->isCheckable() &&
          action->shortcut() == QKeySequence(Qt::Key_T)) {
        action->trigger();
        break;
      }
    }
    QApplication::processEvents();
  };
  select_type_tool();
  for (int pass = 0; pass < 6; ++pass) {
    const double zoom = pass < 3 ? 1.0 : (pass < 5 ? 1.5 : 0.5);
    const auto index = static_cast<std::size_t>(pass % 3);
    const auto& [text, bounds] = footer[index];
    {
      // The zoom change alone, no session open: what the view costs at this zoom.
      QElapsedTimer zoom_timer;
      zoom_timer.start();
      canvas->set_zoom(zoom);
      QApplication::processEvents();
      std::printf("  zoom %.2f without a session: %lld ms\n", zoom, static_cast<long long>(zoom_timer.elapsed()));
    }
    canvas->set_zoom(zoom);
    canvas->center_view_on_document_point(QPointF(bounds.x + bounds.width / 2.0, bounds.y + bounds.height / 2.0));
    QApplication::processEvents();
    process_events_for(300);
    counter.paints = 0;
    counter.region = QRegion();
    std::printf("  line %zu at %d,%d %dx%d (widget %d,%d)\n", index, bounds.x, bounds.y, bounds.width, bounds.height,
                widget_point(bounds).x(), widget_point(bounds).y());
    if (canvas->tool() != patchy::ui::CanvasTool::Text) {
      select_type_tool();
    }
    std::printf("  tool before the click: %d (Text is %d)\n", static_cast<int>(canvas->tool()),
                static_cast<int>(patchy::ui::CanvasTool::Text));
    QElapsedTimer timer;
    timer.start();
    click_widget_like_a_user(*canvas, widget_point(bounds));
    auto handler = timer.elapsed();
    report("enter", text, handler, settle());
    QPointer<QTextEdit> editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    if (editor == nullptr) {
      std::printf("  no editor after the click: tool %d, canvas %dx%d visible %d, text edits in window %lld\n",
                  static_cast<int>(canvas->tool()), canvas->width(), canvas->height(), canvas->isVisible() ? 1 : 0,
                  static_cast<long long>(window.findChildren<QTextEdit*>().size()));
      timer.restart();
      send_mouse(*canvas, QEvent::MouseButtonPress, widget_point(bounds), Qt::LeftButton, Qt::LeftButton);
      send_mouse(*canvas, QEvent::MouseButtonRelease, widget_point(bounds), Qt::LeftButton, Qt::NoButton);
      handler = timer.elapsed();
      report("enter(send)", text, handler, settle());
      editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    }
    CHECK(editor != nullptr);
    if (editor == nullptr) {
      return;
    }
    timer.restart();
    QTest::keyClick(editor.data(), Qt::Key_X);
    handler = timer.elapsed();
    report("type", text, handler, settle());
    timer.restart();
    QTest::keyClick(editor.data(), Qt::Key_Backspace);
    handler = timer.elapsed();
    report("backspace", text, handler, settle());
    const auto rebuilds_before = patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(window);
    timer.restart();
    QTest::keyClick(editor.data(), Qt::Key_Escape);
    handler = timer.elapsed();
    report("escape", text, handler, settle());
    // Leaving the line rebuilt only its own row, not the panel's 375.
    CHECK(patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(window) == rebuilds_before);
  }
  // From one line straight into the next.
  {
    const auto& [first_text, first] = footer[0];
    const auto& [second_text, second] = footer[1];
    canvas->set_zoom(1.0);
    canvas->center_view_on_document_point(QPointF(first.x + first.width / 2.0, first.y + first.height / 2.0));
    QApplication::processEvents();
    std::printf("  next: line 0 at widget %d,%d, line 1 at widget %d,%d\n", widget_point(first).x(),
                widget_point(first).y(), widget_point(second).x(), widget_point(second).y());
    click_widget_like_a_user(*canvas, widget_point(first));
    settle();
    counter.paints = 0;
    counter.region = QRegion();
    QElapsedTimer timer;
    timer.start();
    click_widget_like_a_user(*canvas, widget_point(second));
    const auto handler = timer.elapsed();
    report("click-next", second_text, handler, settle());
    // The zoom changing while the session is open.
    timer.restart();
    canvas->set_zoom(1.5);
    QApplication::processEvents();
    const auto zoom_ms = timer.elapsed();
    report("zoom", second_text, zoom_ms, settle());
    if (auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); editor != nullptr) {
      const auto rebuilds_before = patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(window);
      timer.restart();
      QTest::keyClick(editor, Qt::Key_Escape);
      const auto escape_ms = timer.elapsed();
      report("escape", second_text, escape_ms, settle());
      CHECK(patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(window) == rebuilds_before);
    }
  }
  canvas->removeEventFilter(&counter);
}

// Issue 778, follow-up 3: what one pointer move, one step of a selection drag, one key and one
// caret blink cost while a footer line of the Stamp page (375 layers) is open. Wayland delivers
// every pointer motion, so a move that takes longer than the mouse's report interval piles up
// behind the paint: his 1.50 videos show no repaint for 2 to 5 s at a time and a dragged
// selection appearing up to 10 s late. Prints the timings; PATCHY_STAMP_PROBE_ZOOM sets the zoom.
void ui_pdf_local_stamp_footer_session_event_costs_if_available() {
  const auto fixture_path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(fixture_path);
  const auto fixture = QString::fromStdString(fixture_path.string());
  SettingsValueRestorer escape_setting(QStringLiteral("input/escapeCommitsText"));
  patchy::ui::app_settings().setValue(QStringLiteral("input/escapeCommitsText"), true);

  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1400, 1000);
  QApplication::processEvents();
  {
    auto clicked = std::make_shared<bool>(false);
    auto step = std::make_shared<std::function<bool()>>();
    *step = [clicked] {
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
      target->setCurrentIndex(std::max(0, target->findData(QStringLiteral("documents"))));
      mode->setCurrentIndex(std::max(0, mode->findData(QStringLiteral("editable"))));
      resolution->setCurrentText(QStringLiteral("144"));
      import_button->click();
      *clicked = true;
      return true;
    };
    drive_modal_dialog(step);
    patchy::ui::MainWindowTestAccess::open_document_path(window, fixture);
    CHECK(*clicked);
  }
  auto* canvas = require_canvas(window);
  const auto& document = std::as_const(patchy::ui::MainWindowTestAccess::document(window));
  // The longest credit line: the one with room for a selection drag.
  std::optional<patchy::Rect> line;
  std::size_t layer_count = 0;
  const std::function<void(const std::vector<patchy::Layer>&)> walk = [&](const std::vector<patchy::Layer>& layers) {
    for (const auto& layer : layers) {
      ++layer_count;
      walk(layer.children());
      if (!patchy::layer_is_text(layer)) {
        continue;
      }
      const auto bounds = layer.bounds();
      if (bounds.y > document.height() * 7 / 10 && bounds.height < 40 &&
          (!line.has_value() || bounds.width > line->width)) {
        line = bounds;
      }
    }
  };
  walk(document.layers());
  CHECK(line.has_value());
  if (!line.has_value()) {
    return;
  }
  for (auto* action : window.findChildren<QAction*>()) {
    if (action->text().remove(QLatin1Char('&')) == QStringLiteral("Type") && action->isCheckable() &&
        action->shortcut() == QKeySequence(Qt::Key_T)) {
      action->trigger();
      break;
    }
  }
  QApplication::processEvents();
  bool zoom_ok = false;
  const double requested_zoom = qEnvironmentVariable("PATCHY_STAMP_PROBE_ZOOM").toDouble(&zoom_ok);
  const double zoom = zoom_ok && requested_zoom > 0.0 ? requested_zoom : 2.0;
  canvas->set_zoom(zoom);
  canvas->center_view_on_document_point(QPointF(line->x + line->width / 2.0, line->y + line->height / 2.0));
  QApplication::processEvents();
  process_events_for(400);
  std::printf("  document %dx%d, %zu layers, zoom %.2f, line at %d,%d %dx%d\n", document.width(), document.height(),
              layer_count, zoom, line->x, line->y, line->width, line->height);

  click_widget_like_a_user(
      *canvas, canvas->widget_position_for_document_point(QPoint(line->x + 4, line->y + line->height / 2)));
  process_events_for(400);
  QPointer<QTextEdit> editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  auto* viewport = editor->viewport();
  std::printf("  editor at %d,%d %dx%d of canvas %dx%d\n", editor->x(), editor->y(), editor->width(), editor->height(),
              canvas->width(), canvas->height());

  struct PaintCounter : QObject {
    int paints{0};
    bool eventFilter(QObject* watched, QEvent* event) override {
      if (event->type() == QEvent::Paint) {
        ++paints;
      }
      return QObject::eventFilter(watched, event);
    }
  };
  PaintCounter counter;
  canvas->installEventFilter(&counter);
  const auto rebuilds_before = patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(window);
  const auto replaced_before = patchy::ui::MainWindowTestAccess::layer_row_replace_count(window);
  // `count` events sent back to back, as a queue of pending motions is delivered, then the
  // paint they leave behind.
  const auto timed = [&](const char* label, int count, const std::function<void(int)>& send) {
    counter.paints = 0;
    QElapsedTimer timer;
    timer.start();
    for (int index = 0; index < count; ++index) {
      send(index);
    }
    const auto handlers = timer.nsecsElapsed();
    timer.restart();
    QApplication::processEvents();
    const auto paint = timer.nsecsElapsed();
    std::printf("  %-44s %4d events in %8.2f ms (%7.3f ms each), then %7.2f ms to paint (%d canvas paints)\n", label,
                count, static_cast<double>(handlers) / 1.0e6,
                static_cast<double>(handlers) / 1.0e6 / std::max(1, count), static_cast<double>(paint) / 1.0e6,
                counter.paints);
    std::fflush(stdout);
    process_events_for(150);
  };
  const auto move = [](QWidget& widget, QPoint position, Qt::MouseButtons buttons) {
    QMouseEvent event(QEvent::MouseMove, QPointF(position), widget.mapToGlobal(QPointF(position)), Qt::NoButton,
                      buttons, Qt::NoModifier);
    QApplication::sendEvent(&widget, &event);
  };

  // Where the open line is on screen, and the widget a real pointer hits there: the session's
  // overlay when the text edits through one (this page's lines do), else the editor's viewport.
  // A drag keeps going to the widget that took its press, as the window system delivers it.
  const auto view = canvas->view_content_rect().toAlignedRect();
  const auto line_point = [&](int document_x) {
    auto point = canvas->widget_position_for_document_point(QPoint(document_x, line->y + line->height / 2));
    point.setX(std::clamp(point.x(), view.left() + 6, view.right() - 6));
    return point;
  };
  const QPoint line_left = line_point(line->x + 3) + QPoint(14, 0);
  const QPoint line_right = line_point(line->x + line->width - 3) - QPoint(14, 0);
  const auto widget_at = [&](QPoint canvas_point) -> QWidget& {
    auto* child = canvas->childAt(canvas_point);
    return child != nullptr ? *child : *canvas;
  };
  const auto send_to = [&](QWidget& target, QEvent::Type type, QPoint canvas_point, Qt::MouseButton button,
                           Qt::MouseButtons buttons) {
    const QPointF local(target.mapFrom(canvas, canvas_point));
    QMouseEvent event(type, local, target.mapToGlobal(local), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(&target, &event);
  };
  std::printf("  the line on screen: %d,%d to %d,%d; the pointer there is over '%s'\n", line_left.x(), line_left.y(),
              line_right.x(), line_right.y(),
              qPrintable(widget_at((line_left + line_right) / 2).objectName()));
  // Each kind of move twice: sent one by one, every move handled (what a queue of Wayland
  // motions costs where moves do not coalesce), then as one queued burst, where a coalescing
  // drag handles only the first and the newest of the pass.
  for (const bool queued : {false, true}) {
    canvas->set_drag_move_coalescing_for_testing(queued ? patchy::ui::CanvasWidget::DragMoveCoalescing::AllMoves
                                                        : patchy::ui::CanvasWidget::DragMoveCoalescing::Default);
    patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(queued);
    const auto label = [queued](const char* what) {
      return std::string(what) + (queued ? ", queued" : ", one by one");
    };
    // The pointer over the page, away from the line (the stamps above it).
    const QPoint page_from(canvas->width() / 5, canvas->height() / 5);
    const QPoint page_to(canvas->width() * 4 / 5, canvas->height() / 2);
    timed(label("pointer over the page").c_str(), 300, [&](int index) {
      move(*canvas, page_from + (page_to - page_from) * index / 300, Qt::NoButton);
    });
    // The pointer inside the open line.
    timed(label("pointer inside the line").c_str(), 300, [&](int index) {
      const auto at = line_left + (line_right - line_left) * index / 300;
      send_to(widget_at(at), QEvent::MouseMove, at, Qt::NoButton, Qt::NoButton);
    });
    // A selection dragged left to right, then right to left.
    for (const bool left_to_right : {true, false}) {
      const auto from = left_to_right ? line_left : line_right;
      const auto to = left_to_right ? line_right : line_left;
      auto& target = widget_at(from);
      const auto target_name = target.objectName();
      send_to(target, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
      timed(label(left_to_right ? "selection drag, left to right" : "selection drag, right to left").c_str(), 200,
            [&](int index) {
              send_to(target, QEvent::MouseMove, from + (to - from) * (index + 1) / 200, Qt::NoButton, Qt::LeftButton);
            });
      send_to(target, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
      QApplication::processEvents();
      if (editor == nullptr) {
        break;
      }
      std::printf("    selected %lld characters (the press went to '%s')\n",
                  static_cast<long long>(
                      std::abs(editor->textCursor().selectionEnd() - editor->textCursor().selectionStart())),
                  qPrintable(target_name));
      // Not the start of a triple click for the next press.
      process_events_for(QApplication::doubleClickInterval() + 100);
    }
    if (editor == nullptr) {
      break;
    }
  }
  canvas->set_drag_move_coalescing_for_testing(patchy::ui::CanvasWidget::DragMoveCoalescing::Default);
  patchy::ui::set_slider_drag_coalescing_all_moves_for_testing(false);
  CHECK(editor != nullptr);
  if (editor == nullptr) {
    return;
  }
  // Typing: each key, then the preview it schedules.
  {
    auto cursor = editor->textCursor();
    cursor.movePosition(QTextCursor::End);
    editor->setTextCursor(cursor);
    QApplication::processEvents();
    qint64 handler_total = 0;
    qint64 settle_total = 0;
    const int keys = 8;
    for (int index = 0; index < keys; ++index) {
      QElapsedTimer timer;
      timer.start();
      QTest::keyClick(editor.data(), index % 2 == 0 ? Qt::Key_X : Qt::Key_Backspace);
      handler_total += timer.nsecsElapsed();
      timer.restart();
      (void)process_events_until(
          [&] { return editor == nullptr || !editor->property("patchy.textPreviewPending").toBool(); }, 3000);
      QApplication::processEvents();
      settle_total += timer.nsecsElapsed();
    }
    std::printf("  %-34s %4d events, %8.3f ms each, then %7.2f ms until the preview is drawn\n", "typing", keys,
                static_cast<double>(handler_total) / 1.0e6 / keys, static_cast<double>(settle_total) / 1.0e6 / keys);
  }
  // The caret blink: the repaint its timer asks for.
  timed("caret blink repaint", 20, [&](int) {
    viewport->update();
    widget_at((line_left + line_right) / 2).update();
    QApplication::processEvents();
  });
  // An arrow key (the caret moves, nothing is typed).
  timed("arrow key", 20, [&](int index) {
    QTest::keyClick(editor.data(), index < 10 ? Qt::Key_Left : Qt::Key_Right);
  });
  const auto rebuilt = patchy::ui::MainWindowTestAccess::layer_list_rebuild_count(window) - rebuilds_before;
  const auto replaced = patchy::ui::MainWindowTestAccess::layer_row_replace_count(window) - replaced_before;
  std::printf("  during all of it: Layers panel rebuilds %llu, rows replaced %llu\n",
              static_cast<unsigned long long>(rebuilt), static_cast<unsigned long long>(replaced));
  CHECK(rebuilt == 0U);
  if (editor != nullptr) {
    QTest::keyClick(editor.data(), Qt::Key_Escape);
    process_events_for(600);
  }
  // His gesture: a press on a closed line opens it, and the drag that follows selects in the
  // same gesture. Those moves go to the canvas, while the page recomposites behind the session.
  for (const bool left_to_right : {true, false}) {
    const auto row_point = [&](int x) {
      return canvas->widget_position_for_document_point(QPoint(x, line->y + line->height / 2));
    };
    const int from_x = left_to_right ? line->x + 4 : line->x + line->width - 4;
    const int to_x = left_to_right ? line->x + line->width - 4 : line->x + 4;
    auto from = row_point(from_x);
    auto to = row_point(to_x);
    from.setX(std::clamp(from.x(), view.left() + 4, view.right() - 4));
    to.setX(std::clamp(to.x(), view.left() + 4, view.right() - 4));
    canvas->setFocus(Qt::MouseFocusReason);
    QApplication::processEvents();
    QElapsedTimer press_timer;
    press_timer.start();
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(from), canvas->mapToGlobal(QPointF(from)), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(canvas, &press);
    const auto press_ms = static_cast<double>(press_timer.nsecsElapsed()) / 1.0e6;
    timed(left_to_right ? "press and drag, left to right" : "press and drag, right to left", 200, [&](int index) {
      move(*canvas, from + (to - from) * (index + 1) / 200, Qt::LeftButton);
    });
    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(to), canvas->mapToGlobal(QPointF(to)), Qt::LeftButton,
                        Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(canvas, &release);
    QApplication::processEvents();
    auto* opened = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
    std::printf("    the press took %.2f ms; session open %d, selected %lld characters\n", press_ms,
                opened != nullptr ? 1 : 0,
                opened == nullptr ? 0LL
                                  : static_cast<long long>(std::abs(opened->textCursor().selectionEnd() -
                                                                    opened->textCursor().selectionStart())));
    process_events_for(600);
    if (opened != nullptr) {
      QTest::keyClick(opened, Qt::Key_Escape);
      process_events_for(600);
    }
  }
  canvas->removeEventFilter(&counter);
}
#endif

void ui_print_dialog_exposes_printer_and_visible_checkboxes() {
  patchy::ui::MainWindow window;
  show_window(window);
  // The dialog's opening state depends on the print size: pin the startup document
  // (72 ppi since the New Document redesign) to 300 ppi so 1024x768 px is
  // 3.41 x 2.56 in, which fits Letter at actual size.
  {
    auto& document = patchy::ui::MainWindowTestAccess::document(window);
    document.print_settings().horizontal_ppi = 300.0;
    document.print_settings().vertical_ppi = 300.0;
  }

  QTimer::singleShot(0, guarded([&window] {
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (widget->objectName() != QStringLiteral("patchyPrintDialog")) {
        continue;
      }
      auto* dialog = qobject_cast<QDialog*>(widget);
      auto* printer = dialog->findChild<QComboBox*>(QStringLiteral("printPrinterCombo"));
      auto* print_button = dialog->findChild<QPushButton*>(QStringLiteral("printDialogPrintButton"));
      auto* copies = dialog->findChild<QSpinBox*>(QStringLiteral("printCopiesSpin"));
      auto* scale_to_fit = dialog->findChild<QCheckBox*>(QStringLiteral("printScaleToFitCheck"));
      auto* scale = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("printScalePercentSpin"));
      auto* resolution = dialog->findChild<QLabel*>(QStringLiteral("printResolutionValueLabel"));
      auto* units = dialog->findChild<QComboBox*>(QStringLiteral("printUnitsCombo"));
      auto* scale_size = dialog->findChild<QLabel*>(QStringLiteral("printScaleSizeLabel"));
      auto* image_size = dialog->findChild<QLabel*>(QStringLiteral("printImageSizeLabel"));
      auto* center = dialog->findChild<QCheckBox*>(QStringLiteral("printCenterCheck"));
      auto* crop_marks = dialog->findChild<QCheckBox*>(QStringLiteral("printCropMarksCheck"));
      auto* system_dialog = dialog->findChild<QPushButton*>(QStringLiteral("printSystemDialogButton"));
      CHECK(printer != nullptr);
      CHECK(print_button != nullptr);
      // Present and gated like Print; never clicked here, it would park a nested
      // modal loop inside this driver lambda.
      CHECK(system_dialog != nullptr);
      CHECK(system_dialog->isEnabled() == printer->isEnabled());
      CHECK(copies != nullptr);
      CHECK(scale_to_fit != nullptr);
      CHECK(scale != nullptr);
      CHECK(resolution != nullptr);
      CHECK(units != nullptr);
      CHECK(scale_size != nullptr);
      CHECK(image_size != nullptr);
      CHECK(center != nullptr);
      CHECK(crop_marks != nullptr);
      CHECK(printer->count() >= 1);
      CHECK(!printer->currentText().isEmpty());
      CHECK(print_button->isEnabled() == printer->isEnabled());
      // Copies opens at one and never goes below it, matching Photoshop's Print dialog.
      CHECK(copies->value() == 1);
      CHECK(copies->minimum() == 1);
      CHECK(copies->maximum() >= 99);
      copies->setValue(0);
      CHECK(copies->value() == 1);
      copies->setValue(12);
      CHECK(copies->value() == 12);
      copies->setValue(1);
      // The 1024x768 document pinned to 300 ppi fits Letter at actual size, so the
      // dialog opens at 100% (Photoshop's default) with fit-to-media unchecked and
      // the derived print resolution equal to the document resolution.
      CHECK(!scale_to_fit->isChecked());
      CHECK(scale->isEnabled());
      CHECK(std::abs(scale->value() - 100.0) < 0.01);
      CHECK(resolution->text().contains(QStringLiteral("300")));
      CHECK(units->currentData().toString() == QStringLiteral("in"));
      CHECK(scale_size->text().contains(QStringLiteral("in")));
      CHECK(image_size->text().contains(QStringLiteral("in")));
      scale_to_fit->setChecked(true);
      QApplication::processEvents();
      CHECK(!scale->isEnabled());
      // Fit-to-media on Letter enlarges the 3.41 x 2.56 in document, and the derived
      // print resolution drops below the stored 300 accordingly.
      CHECK(scale->value() > 100.0);
      CHECK(!resolution->text().startsWith(QStringLiteral("300")));
      scale_to_fit->setChecked(false);
      QApplication::processEvents();
      CHECK(scale->isEnabled());
      CHECK(std::abs(scale->value() - 100.0) < 0.01);
      // Paper controls: Letter portrait to start, the custom size spins locked until
      // Custom is chosen, then editable and pre-filled with the sheet on screen.
      auto* page_size = dialog->findChild<QComboBox*>(QStringLiteral("printPageSizeCombo"));
      auto* orientation = dialog->findChild<QComboBox*>(QStringLiteral("printOrientationCombo"));
      auto* page_width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("printPageWidthSpin"));
      auto* page_height = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("printPageHeightSpin"));
      CHECK(page_size != nullptr && orientation != nullptr && page_width != nullptr && page_height != nullptr);
      if (page_size != nullptr && orientation != nullptr && page_width != nullptr && page_height != nullptr) {
        CHECK(page_size->currentData().toInt() == static_cast<int>(QPageSize::Letter));
        CHECK(orientation->currentData().toInt() == static_cast<int>(QPageLayout::Portrait));
        CHECK(!page_width->isEnabled());
        // The length fields hold points and show the Units choice.
        CHECK(std::abs(page_width->value() - 8.5 * 72.0) < 0.01);
        CHECK(std::abs(page_height->value() - 11.0 * 72.0) < 0.01);
        CHECK(page_width->text() == QStringLiteral("8.5 in"));
        page_size->setCurrentIndex(page_size->findData(static_cast<int>(QPageSize::Custom)));
        QApplication::processEvents();
        CHECK(page_width->isEnabled());
        CHECK(std::abs(page_width->value() - 8.5 * 72.0) < 0.01);
        page_width->setValue(4.0 * 72.0);
        page_height->setValue(3.25 * 72.0);
        QApplication::processEvents();
        CHECK(page_size->currentData().toInt() == static_cast<int>(QPageSize::Custom));
        CHECK(std::abs(page_width->value() - 4.0 * 72.0) < 0.01);
        // The 3.41 x 2.56 in document no longer fits a 4 x 3.25 in sheet inside its
        // margins at actual size; the placement math sees the new sheet at once.
        scale_to_fit->setChecked(true);
        QApplication::processEvents();
        CHECK(scale->value() < 100.0);
        scale_to_fit->setChecked(false);
        // Units switch the custom spins' unit; the sheet itself is unchanged.
        units->setCurrentIndex(units->findData(QStringLiteral("mm")));
        QApplication::processEvents();
        CHECK(std::abs(page_width->value() - 4.0 * 72.0) < 0.01);
        CHECK(page_width->text() == QStringLiteral("101.6 mm"));
        units->setCurrentIndex(units->findData(QStringLiteral("in")));
        orientation->setCurrentIndex(orientation->findData(static_cast<int>(QPageLayout::Landscape)));
        QApplication::processEvents();
        CHECK(orientation->currentData().toInt() == static_cast<int>(QPageLayout::Landscape));
        // Back to Letter portrait so nothing leaks into the next test.
        orientation->setCurrentIndex(orientation->findData(static_cast<int>(QPageLayout::Portrait)));
        page_size->setCurrentIndex(page_size->findData(static_cast<int>(QPageSize::Letter)));
        QApplication::processEvents();
        CHECK(!page_width->isEnabled());
        CHECK(std::abs(page_width->value() - 8.5 * 72.0) < 0.01);
      }
      CHECK(window.styleSheet().contains(QStringLiteral("QCheckBox::indicator:checked")));
      CHECK(window.styleSheet().contains(QStringLiteral("checkmark.svg")));
      CHECK(window.styleSheet().contains(QStringLiteral("border-color: #9ccfff")));
      dialog->reject();
      return;
    }
    CHECK(false);
  }));

  require_action(window, "filePrintAction")->trigger();
  QApplication::processEvents();
}


// local-038: number fields in the Print dialog take typing character by character.
// Every keystroke used to rerun the layout and write the value back into the field
// being typed in ("2." became "2.00 in" with the caret moved), so 2.25 could not be
// typed. Units sit in the Paper group and switch every length field.
void ui_print_dialog_number_fields_take_typing() {
  patchy::ui::MainWindow window;
  show_window(window);
  {
    auto& document = patchy::ui::MainWindowTestAccess::document(window);
    document.print_settings().horizontal_ppi = 300.0;
    document.print_settings().vertical_ppi = 300.0;
  }

  QTimer::singleShot(0, guarded([] {
    QDialog* dialog = nullptr;
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (widget->objectName() == QStringLiteral("patchyPrintDialog")) {
        dialog = qobject_cast<QDialog*>(widget);
      }
    }
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* page_size = dialog->findChild<QComboBox*>(QStringLiteral("printPageSizeCombo"));
    auto* units = dialog->findChild<QComboBox*>(QStringLiteral("printUnitsCombo"));
    auto* page_width = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("printPageWidthSpin"));
    auto* page_height = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("printPageHeightSpin"));
    auto* scale_to_fit = dialog->findChild<QCheckBox*>(QStringLiteral("printScaleToFitCheck"));
    auto* scale = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("printScalePercentSpin"));
    auto* center = dialog->findChild<QCheckBox*>(QStringLiteral("printCenterCheck"));
    auto* offset_x = dialog->findChild<QDoubleSpinBox*>(QStringLiteral("printOffsetXSpin"));
    auto* paper_group = page_size != nullptr ? page_size->parentWidget() : nullptr;
    CHECK(page_size != nullptr && units != nullptr && page_width != nullptr && page_height != nullptr &&
          scale_to_fit != nullptr && scale != nullptr && center != nullptr && offset_x != nullptr);
    if (page_size == nullptr || units == nullptr || page_width == nullptr || page_height == nullptr ||
        scale_to_fit == nullptr || scale == nullptr || center == nullptr || offset_x == nullptr) {
      dialog->reject();
      return;
    }
    dialog->activateWindow();
    (void)QTest::qWaitForWindowActive(dialog, 2000);
    ensure_artifact_dir();

    // Types `keys` one character at a time into `spin` after selecting all of it, and
    // returns the field text after each character (without the suffix, which Qt keeps
    // after the caret).
    const auto type_into = [](QDoubleSpinBox* spin, const QString& keys) {
      QStringList texts;
      auto* edit = spin->findChild<QLineEdit*>();
      CHECK(edit != nullptr);
      if (edit == nullptr) {
        return texts;
      }
      spin->setFocus(Qt::OtherFocusReason);
      QApplication::processEvents();
      CHECK(spin->hasFocus());
      edit->selectAll();
      for (const auto key : keys) {
        if (key == QLatin1Char('\b')) {
          QTest::keyClick(edit, Qt::Key_Backspace);
        } else {
          QTest::keyClicks(edit, QString(key));
        }
        QApplication::processEvents();
        texts.push_back(spin->cleanText());
      }
      return texts;
    };
    // Leaving the field commits it, as Tab or a click elsewhere does.
    const auto leave = [](QWidget* next) {
      next->setFocus(Qt::TabFocusReason);
      QApplication::processEvents();
    };

    page_size->setCurrentIndex(page_size->findData(static_cast<int>(QPageSize::Custom)));
    QApplication::processEvents();
    CHECK(page_width->isEnabled());

    // 2.25: every character stays as typed; "2." is never rewritten to "2.00 in".
    const auto width_texts = type_into(page_width, QStringLiteral("2.25"));
    if (paper_group != nullptr) {
      (void)paper_group->grab().toImage().save(QStringLiteral("test-artifacts/ui_print_dialog_typing_width.png"));
    }
    std::cout << "[INFO] Width text after each key: " << width_texts.join(QStringLiteral(" | ")).toStdString() << '\n';
    CHECK(width_texts == QStringList({QStringLiteral("2"), QStringLiteral("2."), QStringLiteral("2.2"),
                                      QStringLiteral("2.25")}));
    CHECK(std::abs(page_width->value() - 2.25 * 72.0) < 0.01);
    // The Units choice lives in the Paper group, beside the sizes it changes.
    CHECK(units->parentWidget() == paper_group);
    // Delete and retype: 2.25 -> 2.2 -> 2. -> 2.5.
    auto* width_edit = page_width->findChild<QLineEdit*>();
    if (width_edit != nullptr) {
      // The caret sits before the suffix, as after typing.
      width_edit->setCursorPosition(static_cast<int>(width_edit->text().size() - page_width->suffix().size()));
      QTest::keyClick(width_edit, Qt::Key_Backspace);
      QTest::keyClick(width_edit, Qt::Key_Backspace);
      CHECK(page_width->cleanText() == QStringLiteral("2."));
      QTest::keyClicks(width_edit, QStringLiteral("5"));
      CHECK(page_width->cleanText() == QStringLiteral("2.5"));
    }
    leave(page_height);
    CHECK(std::abs(page_width->value() - 2.5 * 72.0) < 0.01);
    CHECK(page_width->text() == QStringLiteral("2.5 in"));

    // Height: 0.75, through the "0" that is below the minimum on the way.
    const auto height_texts = type_into(page_height, QStringLiteral("0.75"));
    CHECK(height_texts.value(3) == QStringLiteral("0.75"));
    leave(page_width);
    CHECK(std::abs(page_height->value() - 0.75 * 72.0) < 0.01);
    CHECK(page_height->text() == QStringLiteral("0.75 in"));

    // A typed unit converts: 21.5 cm into the inch field.
    const auto unit_texts = type_into(page_width, QStringLiteral("21.5 cm"));
    CHECK(unit_texts.value(unit_texts.size() - 1) == QStringLiteral("21.5 cm"));
    leave(page_height);
    CHECK(std::abs(page_width->value() - 21.5 / 2.54 * 72.0) < 0.01);

    // Switching Units keeps the sheet and re-shows every length field.
    units->setCurrentIndex(units->findData(QStringLiteral("cm")));
    QApplication::processEvents();
    CHECK(std::abs(page_width->value() - 21.5 / 2.54 * 72.0) < 0.01);
    CHECK(page_width->text() == QStringLiteral("21.5 cm"));
    CHECK(page_height->text() == QStringLiteral("1.905 cm"));
    CHECK(offset_x->text().endsWith(QStringLiteral(" cm")));
    // Typed in cm now: 29.7.
    const auto cm_texts = type_into(page_height, QStringLiteral("29.7"));
    CHECK(cm_texts.value(2) == QStringLiteral("29."));
    leave(page_width);
    CHECK(page_height->text() == QStringLiteral("29.7 cm"));
    CHECK(std::abs(page_height->value() - 29.7 / 2.54 * 72.0) < 0.01);

    // Scale: 75.5 with fit-to-media off.
    scale_to_fit->setChecked(false);
    QApplication::processEvents();
    CHECK(scale->isEnabled());
    const auto scale_texts = type_into(scale, QStringLiteral("75.5"));
    CHECK(scale_texts == QStringList({QStringLiteral("7"), QStringLiteral("75"), QStringLiteral("75."),
                                      QStringLiteral("75.5")}));
    leave(page_width);
    CHECK(std::abs(scale->value() - 75.5) < 0.01);

    // X offset: -1.5 (a bare "-" first) once Center Image is off.
    center->setChecked(false);
    QApplication::processEvents();
    CHECK(offset_x->isEnabled());
    const auto x_texts = type_into(offset_x, QStringLiteral("-1.5"));
    CHECK(x_texts == QStringList({QStringLiteral("-"), QStringLiteral("-1"), QStringLiteral("-1."),
                                  QStringLiteral("-1.5")}));
    leave(page_width);
    CHECK(std::abs(offset_x->value() - (-1.5 / 2.54 * 72.0)) < 0.01);
    CHECK(offset_x->text() == QStringLiteral("-1.5 cm"));

    // Arrow keys still step (one tenth of a centimeter here).
    page_height->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    const auto before_step = page_height->value();
    QTest::keyClick(page_height, Qt::Key_Up);
    QApplication::processEvents();
    CHECK(std::abs(page_height->value() - (before_step + 0.1 / 2.54 * 72.0)) < 0.01);
    CHECK(page_height->text() == QStringLiteral("29.8 cm"));

    leave(page_width);
    if (paper_group != nullptr) {
      CHECK(paper_group->grab().toImage().save(QStringLiteral("test-artifacts/ui_print_dialog_paper_units.png")));
    }
    CHECK(dialog->grab().toImage().save(QStringLiteral("test-artifacts/ui_print_dialog_number_fields.png")));
    // Back to Letter and inches so nothing leaks into the next test.
    units->setCurrentIndex(units->findData(QStringLiteral("in")));
    page_size->setCurrentIndex(page_size->findData(static_cast<int>(QPageSize::Letter)));
    center->setChecked(true);
    QApplication::processEvents();
    dialog->reject();
  }));

  require_action(window, "filePrintAction")->trigger();
  QApplication::processEvents();
}

}  // namespace

std::vector<patchy::test::TestCase> import_print_resolution_tests_part2() {
  return {
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_export_editable_keeps_psd_preview_text_and_substitutes_missing_fonts", ui_pdf_export_editable_keeps_psd_preview_text_and_substitutes_missing_fonts},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_export_editable_gradients_clips_and_opacity_render_like_canvas", ui_pdf_export_editable_gradients_clips_and_opacity_render_like_canvas},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_export_editable_pattern_fill_rotates_like_canvas", ui_pdf_export_editable_pattern_fill_rotates_like_canvas},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_export_editable_flattens_blend_modes_with_notice", ui_pdf_export_editable_flattens_blend_modes_with_notice},
      {"ui_pdf_export_editable_keeps_blends_opacity_and_masks_as_objects",
       ui_pdf_export_editable_keeps_blends_opacity_and_masks_as_objects},
      {"ui_pdf_export_multipage_editable_groups_follow_their_page",
       ui_pdf_export_multipage_editable_groups_follow_their_page},
      {"ui_pdf_export_editable_vector_masks_combine_like_canvas",
       ui_pdf_export_editable_vector_masks_combine_like_canvas},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_font_bootstrap_never_registers_installed_families", ui_font_bootstrap_never_registers_installed_families},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_export_image_pages_pick_codec_and_channels", ui_pdf_export_image_pages_pick_codec_and_channels},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_export_editable_routes_single_raster_pages_to_image_writer", ui_pdf_export_editable_routes_single_raster_pages_to_image_writer},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_export_image_pages_keep_order_and_cancel_cleanly", ui_pdf_export_image_pages_keep_order_and_cancel_cleanly},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_export_failure_keeps_existing_file", ui_pdf_export_failure_keeps_existing_file},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_export_writes_unicode_paths", ui_pdf_export_writes_unicode_paths},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_image_quality_presets_and_settings", ui_pdf_image_quality_presets_and_settings},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_options_dialog_offers_image_quality_presets", ui_pdf_options_dialog_offers_image_quality_presets},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_pass_through_keeps_original_image_bytes", ui_pdf_pass_through_keeps_original_image_bytes},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_pass_through_is_not_captured_for_trimmed_or_stacked_pages", ui_pdf_pass_through_is_not_captured_for_trimmed_or_stacked_pages},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_import_dialog_fills_thumbnails_lazily_and_estimates_memory", ui_pdf_import_dialog_fills_thumbnails_lazily_and_estimates_memory},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_options_dialog_offers_keep_original_only_with_source_data", ui_pdf_options_dialog_offers_keep_original_only_with_source_data},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_options_dialog_shows_editable_warning", ui_pdf_options_dialog_shows_editable_warning},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_layer_choice_dialog_and_preference", ui_pdf_layer_choice_dialog_and_preference},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_save_follows_layer_policy", ui_pdf_save_follows_layer_policy},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_import_builds_one_layer_per_page", ui_pdf_import_builds_one_layer_per_page},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_import_dialog_starts_with_all_pages_selected", ui_pdf_import_dialog_starts_with_all_pages_selected},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_import_dialog_opens_selected_pages", ui_pdf_import_dialog_opens_selected_pages},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_import_dialog_opens_pages_as_documents", ui_pdf_import_dialog_opens_pages_as_documents},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_import_editable_opens_every_selected_page", ui_pdf_import_editable_opens_every_selected_page},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_import_editable_mode_builds_vector_and_text_layers", ui_pdf_import_editable_mode_builds_vector_and_text_layers},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_local_brochure_editable_import_composites_if_available", ui_pdf_local_brochure_editable_import_composites_if_available},
#endif
#if defined(PATCHY_HAVE_QT_PDF)
      {"ui_pdf_local_stamp_editable_import_matches_flattened_if_available", ui_pdf_local_stamp_editable_import_matches_flattened_if_available},
      {"ui_pdf_local_stamp_import_has_no_unmapped_font_note_if_available", ui_pdf_local_stamp_import_has_no_unmapped_font_note_if_available},
      {"ui_pdf_local_stamp_footer_text_edit_if_available", ui_pdf_local_stamp_footer_text_edit_if_available},
      {"ui_pdf_local_stamp_footer_session_event_costs_if_available",
       ui_pdf_local_stamp_footer_session_event_costs_if_available},
#endif
      {"ui_print_dialog_exposes_printer_and_visible_checkboxes", ui_print_dialog_exposes_printer_and_visible_checkboxes},
      {"ui_print_dialog_number_fields_take_typing", ui_print_dialog_number_fields_take_typing},
  };
}
