// Emoji in ordinary text (docs/text-emoji.md): whole, in their own colours and beside each other at any
// size, and in colour in a PDF with editable layers. DirectWrite leaves large ones out and cuts others,
// which the offscreen platform's FreeType engine never shows. So the checks run in a child process
// (--text-emoji-probe): on the suite's platform, and on Windows again on the real one. The child also
// keeps the made-up emoji face out of the suite's font database.
#include "core/document.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_warp.hpp"
#include "formats/pdf_document_io.hpp"
#include "layered_emoji_font.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/pdf_export.hpp"
#include "ui/text_document.hpp"
#include "ui/text_picture_glyphs.hpp"
#include "ui/text_render.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QMarginsF>
#include <QPainter>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRawFont>
#include <QTemporaryDir>
#include <QTextCursor>
#include <QTextEdit>
#include <QTransform>

#if defined(PATCHY_HAVE_QT_PDF)
#include <QPageSize>
#include <QPdfDocument>
#include <QPdfWriter>
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;

const QString kCard = QString::fromUtf8("\xF0\x9F\x98\x80");
const QString kKite = QString::fromUtf8("\xE2\x9D\xA4");
const QColor kLetters(0, 0, 255);  // no picture of the made-up face has blue in it

QString letter_family() { return QStringLiteral("Liberation Sans"); }
QString emoji_family() { return QString::fromLatin1(patchy::test::kLayeredEmojiFamily); }

// How a text is laid out and drawn.
struct Way {
  const char* name;
  bool boxed{false};
  bool photoshop{false};
  bool vertical{false};
  bool path{false};
  bool strong{false};
  bool faux_bold{false};
  QTransform transform{};
  double stretch{1.0};
};

const std::vector<Way>& ways() {
  static const std::vector<Way> all = {
      {"point text"},
      {"box text", true},
      {"Photoshop point", false, true},
      {"Photoshop box", true, true},
      {"vertical text", false, false, true},
      {"path text", false, false, false, true},
      {"strong text", false, false, false, false, true},
      {"faux bold text", false, false, false, false, false, true},
      {"turned text", false, false, false, false, false, false, QTransform().rotate(20.0)},
      {"scaled text", false, false, false, false, false, false, QTransform::fromScale(1.5, 1.5)},
      {"wide text", false, false, false, false, false, false, QTransform(), 1.5},
  };
  return all;
}

// `text` in `size`, its emoji and "#" (and all of it for an empty `letters`) in `emoji`.
QString runs_text(const QString& text, int size, const QString& letters, const QString& emoji, bool faux_bold,
                  double stretch = 1.0) {
  auto runs = QStringLiteral("v8");
  for (qsizetype start = 0; start < text.size();) {
    const auto picture = [&](qsizetype at) { return letters.isEmpty() || text[at].unicode() >= 0x2000 || text[at] == QLatin1Char('#'); };
    auto end = start + 1;
    while (end < text.size() && picture(end) == picture(start)) {
      ++end;
    }
    runs += QStringLiteral("\n%1\t%2\t%3\t0\t0\t%4\t%5\tauto\t0\t%7\t1\t%6\t\t0\t0\t0")
                .arg(start)
                .arg(end - start)
                .arg(size)
                .arg(kLetters.name(), QString::fromLatin1((picture(start) ? emoji : letters).toUtf8().toPercentEncoding()))
                .arg(faux_bold ? 1 : 0)
                .arg(stretch);
    start = end;
  }
  return runs;
}

QImage drawn(const QString& text, int size, const Way& way, const QString& letters, const QString& emoji) {
  patchy::ui::TextToolSettings settings;
  settings.text = text;
  settings.family = letters.isEmpty() ? emoji : letters;
  settings.size = size;
  settings.boxed = way.boxed;
  settings.box_width = 12 * size;
  settings.box_height = 3 * size;
  settings.photoshop_layout = way.photoshop;
  settings.vertical = way.vertical;
  settings.anti_alias = way.strong ? patchy::kTextAntiAliasStrong : patchy::kTextAntiAliasSmooth;
  if (way.path) {
    patchy::PathSubpath line;
    line.closed = false;
    for (const double x : {0.0, 12.0 * size}) {
      const double y = 2.0 * size;
      line.anchors.push_back({x, y, x, y, x, y, false});
    }
    settings.path = patchy::VectorPath{{line}};
    settings.path_range = {0.0, 12.0 * size};
  }
  const auto rendered = patchy::ui::render_text_pixels_with_local_rect(
      settings, kLetters, 12 * size, QString(), runs_text(text, size, letters, emoji, way.faux_bold, way.stretch), std::nullopt, 1.0,
      way.transform);
  return patchy::ui::qimage_from_pixel_buffer(rendered.pixels).convertToFormat(QImage::Format_ARGB32);
}

// The ink of an image: how much there is of it, in pixels, and where.
struct Ink {
  double pictures{0.0};
  double letters{0.0};
  QRect box;
};

Ink ink_of(const QImage& image) {
  Ink ink;
  for (int y = 0; y < image.height(); ++y) {
    const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
    for (int x = 0; x < image.width(); ++x) {
      const auto alpha = qAlpha(row[x]);
      if (alpha == 0) {
        continue;
      }
      (qBlue(row[x]) > 140 && qRed(row[x]) < 100 ? ink.letters : ink.pictures) += alpha / 255.0;
      if (alpha > 127) {
        ink.box |= QRect(x, y, 1, 1);
      }
    }
  }
  return ink;
}

// Says what is wrong, and counts it.
struct Findings {
  int wrong{0};

  void expect(bool held, const std::string& what) {
    if (!held) {
      std::printf("  WRONG %s\n", what.c_str());
      ++wrong;
    }
  }
  void expect_near(double found, double wanted, double tolerance, const std::string& what) {
    expect(std::abs(found - wanted) <= tolerance,
           what + ": " + std::to_string(found) + ", not " + std::to_string(wanted));
  }
};

// CoreText keeps to the plain outline as DirectWrite does, and gives Patchy no outline of a face with
// pictures to draw a whole one from. No emoji that comes with macOS is cut that way.
#ifdef Q_OS_MACOS
constexpr double kLeastKite = 0.86;
#else
constexpr double kLeastKite = 0.98;
#endif

// Every picture is all there, once, in its own colours, whatever lays it out.
void check_pictures(Findings& findings) {
  for (const auto& way : ways()) {
    for (const int size : {60, 110, 480, 700}) {
      for (const auto& text : {kCard, kKite, kCard + kCard}) {
        const auto what = std::string(way.name) + " " + std::to_string(size) + " px, " +
                          (text == kKite ? "kite" : text == kCard ? "card" : "two cards");
        const auto image = drawn(text, size, way, QString(), emoji_family());
        const auto ink = ink_of(image);
        const auto area = (text == kKite ? patchy::test::kLayeredKiteArea : patchy::test::kLayeredCardArea) *
                          (text.size() > 2 ? 2.0 : 1.0) * size * size * way.transform.determinant() * way.stretch;
        findings.expect(ink.pictures <= 1.02 * area && ink.pictures >= (text == kKite ? kLeastKite : 0.98) * area,
                        what + " covers " + std::to_string(ink.pictures / area) + " of what it should");
        findings.expect(ink.letters < 0.002 * area, what + " has " + std::to_string(ink.letters) + " pixels of text colour");
        if (text.size() > 2 && !way.vertical && way.transform.type() <= QTransform::TxScale) {
          findings.expect_near(ink.box.width() / (size * way.transform.m11() * way.stretch), patchy::test::kLayeredEmojiAdvance + 1.1,
                               std::max(0.03, 2.5 / size),  // Qt 6.12 moves each letter it makes bold a pixel on
                               what + ", their width");
        }
      }
    }
  }
}

// A picture beside them moves no letter and changes none.
void check_letters(Findings& findings) {
  const auto prefix = QStringLiteral("Hamburg AVA ");
  for (const auto& way : ways()) {
    if (way.path || way.vertical || way.transform.type() > QTransform::TxScale) {
      continue;  // the letters have no columns of their own there
    }
    for (const int size : {24, 60, 110}) {
      const auto with = drawn(prefix + kKite, size, way, letter_family(), emoji_family());
      const auto ink = ink_of(with);
      const auto what = std::string("letters, ") + way.name + " " + std::to_string(size) + " px";
      // The same line with a letter of the same face in the place of the picture.
      const auto alone = drawn(prefix + QLatin1Char('#'), size, way, letter_family(), emoji_family());
      int end = 0;  // the first column of the picture
      for (int x = 0; x < with.width() && end == 0; ++x) {
        for (int y = 0; y < with.height(); ++y) {
          const auto pixel = with.pixel(x, y);
          if (qAlpha(pixel) > 0 && qRed(pixel) > 60) {
            end = x;
            break;
          }
        }
      }
      findings.expect(end > 4 * size && ink.letters > 0.0, what + " end at " + std::to_string(end));
      const int letters_end = end - size / 5;  // well before the "#", and behind the last letter
      int different = 0;
      QRect where;
      for (int y = 0; y < std::min(with.height(), alone.height()); ++y) {
        for (int x = 0; x < std::min({letters_end, with.width(), alone.width()}); ++x) {
          if (with.pixel(x, y) != alone.pixel(x, y)) {
            ++different;
            where |= QRect(x, y, 1, 1);
          }
        }
      }
      findings.expect(different == 0, what + " differ in " + std::to_string(different) + " pixels from " +
                                          std::to_string(where.left()) + "," + std::to_string(where.top()) + " to " +
                                          std::to_string(where.right()) + "," + std::to_string(where.bottom()) +
                                          ", the picture starts at " + std::to_string(end) + ", images " +
                                          std::to_string(with.width()) + "x" + std::to_string(with.height()) + " and " +
                                          std::to_string(alone.width()) + "x" + std::to_string(alone.height()));
    }
  }
}

// The emoji of this machine: as large as their size says, whole and in colour.
void check_system_emoji(Findings& findings) {
  const auto files = patchy::test::test_font_candidates(patchy::test::TestFontRole::ColorEmoji);
  QString family;
  for (const auto& path : files) {
    if (family.isEmpty() && QFile::exists(path)) {
      family = QFontDatabase::applicationFontFamilies(QFontDatabase::addApplicationFont(path)).value(0);
    }
  }
  if (family.isEmpty()) {
    std::printf("  no emoji font on this machine\n");
    return;
  }
  for (const auto& [name, text] : {std::pair{"the smiley", kCard}, std::pair{"the heart", kKite}}) {
    double cover = 0.0;
    double high = 0.0;
    for (const int size : {110, 60, 480, 700}) {
      const auto image = drawn(text, size, ways().front(), QString(), family);
      const auto ink = ink_of(image);
      const auto what = std::string(name) + " " + std::to_string(size) + " px";
      const double covered = ink.pictures / (size * size);
      const double height = static_cast<double>(ink.box.height()) / size;
      int top = 0;
      for (int x = 0; x < image.width() && !ink.box.isEmpty(); ++x) {
        top += qAlpha(image.pixel(x, ink.box.top())) > 127 ? 1 : 0;
      }
      std::printf("  %s: covers %.3f, %.3f high, %.3f of its top row\n", what.c_str(), covered, height,
                  ink.box.isEmpty() ? 0.0 : static_cast<double>(top) / ink.box.width());
      findings.expect(ink.letters < 0.01 * size * size, what + " has the text's colour");
      if (size == 110) {
        cover = covered;
        high = height;
        findings.expect(cover > 0.3 && high > 0.6, what + " is not there");
      } else {
        findings.expect_near(covered, cover, 0.04, what + ", what it covers");
        findings.expect_near(height, high, 0.04, what + ", its height");
      }
      // A flat top is a cut one: the two bows of a heart meet their top row in a few pixels.
      findings.expect(ink.box.isEmpty() || top < 0.38 * ink.box.width(),
                      what + " has " + std::to_string(top) + " pixels in its top row");
    }
  }
}

// An emoji typed in a face that has none comes from another one, and keeps its colours stretched too.
void check_borrowed_emoji(Findings& findings) {
  const Way plain{"plain text"};
  Way wide{"wide text"};
  wide.stretch = 1.5;
  const auto one = ink_of(drawn(kCard, 110, plain, letter_family(), letter_family()));
  if (one.pictures < 0.3 * 110 * 110) {
    std::printf("  no emoji for a face without them\n");
    return;
  }
  const auto other = ink_of(drawn(kCard, 110, wide, letter_family(), letter_family()));
  findings.expect_near(other.pictures / one.pictures, 1.5, 0.05, "a borrowed emoji, stretched");
  findings.expect(other.letters < 0.01 * other.pictures, "a borrowed emoji, stretched, has the text's colour");
}

#if defined(PATCHY_HAVE_QT_PDF)
// An editable PDF: the letters are text, the pictures between them stand where the letters leave room.
void check_pdf(Findings& findings) {
  // Qt embeds no font in a PDF that a program brought along itself, when DirectWrite draws it.
  const auto letters_from =
      QGuiApplication::platformName() == QLatin1String("windows") ? QStringLiteral("Arial") : letter_family();
  const QTemporaryDir folder;
  for (const bool photoshop : {false, true}) {
    for (const int size : {60, 300}) {
      const auto what = std::string("PDF, ") + (photoshop ? "Photoshop " : "point ") + std::to_string(size) + " px";
      const QSize page(10 * size, 2 * size);
      patchy::Document document(page.width(), page.height(), patchy::PixelFormat::rgba8());
      document.print_settings().horizontal_ppi = 72.0;
      document.print_settings().vertical_ppi = 72.0;
      const auto text = QStringLiteral("Hi ") + kCard + kKite + QStringLiteral(" you");
      Way way{"point text"};
      way.photoshop = photoshop;
      const auto pixels = drawn(text, size, way, letters_from, emoji_family());
      patchy::Layer layer(document.allocate_layer_id(), "Text", patchy::ui::pixels_from_image_rgba(pixels));
      layer.set_bounds(patchy::Rect{10, 10, pixels.width(), pixels.height()});
      auto& metadata = layer.metadata();
      metadata[patchy::kLayerMetadataText] = text.toStdString();
      metadata[patchy::kLayerMetadataTextFont] = letters_from.toStdString();
      metadata[patchy::kLayerMetadataTextSize] = std::to_string(size);
      metadata[patchy::kLayerMetadataTextColor] = kLetters.name().toStdString();
      metadata[patchy::kLayerMetadataTextRuns] =
          runs_text(text, size, letters_from, emoji_family(), false).toStdString();
      if (photoshop) {
        metadata[patchy::kLayerMetadataTextLayoutMode] = patchy::kTextLayoutModePhotoshop;
      }
      document.add_layer(std::move(layer));

      const auto path = folder.filePath(QStringLiteral("emoji.pdf"));
      std::vector<std::string> notices;
      patchy::ui::write_pdf_document_file(document, path, patchy::ui::PdfExportOptions{true, true}, &notices);
      for (const auto& notice : notices) {
        std::printf("  [pdf] %s\n", notice.c_str());
      }
      findings.expect(notices.empty(), what + " has notices");
      QPdfDocument reader;
      findings.expect(reader.load(path) == QPdfDocument::Error::None, what + " does not open");
      const auto shown = reader.render(0, page).convertToFormat(QImage::Format_ARGB32);
      const auto found = ink_of(shown);
      const auto wanted = ink_of(pixels);
      findings.expect_near(found.pictures / wanted.pictures, 1.0, 0.04, what + ", its pictures");
      findings.expect_near(found.letters / wanted.letters, 1.0, 0.1, what + ", its letters");
      for (const auto& [found_edge, wanted_edge, edge] :
           {std::tuple{found.box.left(), wanted.box.left() + 10, ", left"}, {found.box.right(), wanted.box.right() + 10, ", right"},
            {found.box.top(), wanted.box.top() + 10, ", top"}, {found.box.bottom(), wanted.box.bottom() + 10, ", bottom"}}) {
        findings.expect_near(found_edge, wanted_edge, 2.0, what + edge);
      }
      // Where the two pictures are, by their own colours.
      const auto red = [](const QImage& image) {
        QRect box;
        for (int y = 0; y < image.height(); ++y) {
          for (int x = 0; x < image.width(); ++x) {
            const auto pixel = image.pixel(x, y);
            if (qAlpha(pixel) > 200 && qRed(pixel) > 200 && qGreen(pixel) < 80) {
              box |= QRect(x, y, 1, 1);
            }
          }
        }
        return box;
      };
      const auto kite = red(shown);
      const auto kite_wanted = red(pixels).translated(10, 10);
      findings.expect(!kite_wanted.isEmpty(), what + ", the layer has no kite");
      findings.expect_near(kite.left(), kite_wanted.left(), 2.0, what + ", the kite's left");
      findings.expect_near(kite.right(), kite_wanted.right(), 2.0, what + ", the kite's right");
      findings.expect_near(kite.top(), kite_wanted.top(), 2.0, what + ", the kite's top");

      QFile file(path);
      CHECK(file.open(QIODevice::ReadOnly));
      const auto bytes = file.readAll();
      patchy::pdf::VectorReadOptions options;
      options.pixels_per_point = 1.0;
      const auto read = patchy::pdf::read_page_as_vectors(
          std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                        static_cast<std::size_t>(bytes.size())),
          options);
      QString letters;
      const std::function<void(const std::vector<patchy::Layer>&)> visit = [&](const std::vector<patchy::Layer>& layers) {
        for (const auto& one : layers) {
          if (const auto entry = one.metadata().find(patchy::kLayerMetadataText); entry != one.metadata().end()) {
            letters += QString::fromStdString(entry->second);
          }
          visit(one.children());
        }
      };
      visit(std::as_const(read.document).layers());
      for (const auto& word : {QStringLiteral("Hi"), QStringLiteral("you")}) {
        findings.expect(letters.contains(word), what + " keeps the text \"" + letters.toStdString() + "\"");
      }
    }
  }
}

// A picture that goes into a PDF as an image (every one on macOS, one with gradients anywhere) has no dark
// line around it when a reader scales the page. The card is yellow, so nothing of it on white paper is
// less red than the paper.
void check_pdf_rim(Findings& findings) {
  const QTemporaryDir folder;
  const auto path = folder.filePath(QStringLiteral("rim.pdf"));
  QFont font(emoji_family());
  font.setPixelSize(100);
  const auto raw = QRawFont::fromFont(font);
  const auto glyphs = raw.glyphIndexesForString(kCard);
  CHECK(!glyphs.isEmpty());
  {
    QPdfWriter writer(path);
    writer.setResolution(72);
    writer.setPageSize(QPageSize(QSizeF(200.0, 200.0), QPageSize::Point));
    writer.setPageMargins(QMarginsF());
    QPainter painter(&writer);
    painter.setRenderHint(QPainter::LosslessImageRendering);
    painter.setOpacity(0.98);  // layers that cover each other cannot be seen through, so this is an image
    patchy::ui::draw_picture_glyph(painter, QPointF(30.0, 140.0), raw, glyphs.front(), kLetters);
  }
  QPdfDocument reader;
  findings.expect(reader.load(path) == QPdfDocument::Error::None, "the PDF with an image does not open");
  for (const int size : {110, 200, 370}) {
    QImage page(size, size, QImage::Format_RGB32);
    page.fill(Qt::white);
    {
      QPainter painter(&page);
      painter.drawImage(0, 0, reader.render(0, page.size()));
    }
    int covered = 0;
    int darkest = 255;
    for (int y = 0; y < size; ++y) {
      // From both sides up to the full colour of the card, whose inside has other colours.
      for (const int step : {1, -1}) {
        for (int x = step > 0 ? 0 : size - 1; x >= 0 && x < size; x += step) {
          const auto pixel = page.pixel(x, y);
          darkest = std::min(darkest, qRed(pixel));
          if (qBlue(pixel) < 40) {
            ++covered;
            break;
          }
        }
      }
    }
    const auto what = "the image in a PDF at " + std::to_string(size) + " px";
    findings.expect(covered > size * 2 / 5, what + " is not there");
    std::printf("  %s: its rim is no less red than %d\n", what.c_str(), darkest);
    findings.expect(darkest >= 240, what + " has a dark rim");
  }
}
#endif

void run_probe(const QByteArray& platform) {
  QProcess probe;
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert(QStringLiteral("PATCHY_UI_TEST_PLATFORM"), QString::fromLatin1(platform));
  probe.setProcessEnvironment(environment);
  probe.setProcessChannelMode(QProcess::MergedChannels);
  probe.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--text-emoji-probe")});
  CHECK(probe.waitForStarted(30000));
  CHECK(probe.waitForFinished(180000));
  const auto output = probe.readAll().replace("\r\n", "\n");
  std::printf("%s", output.constData());
  std::fflush(stdout);
  CHECK(output.contains("platform: " + platform));
  CHECK(probe.exitStatus() == QProcess::NormalExit && probe.exitCode() == 0);
}

void ui_text_emoji_are_whole_at_every_size() { run_probe(QGuiApplication::platformName().toLatin1()); }

// The same on the Windows platform, whose font engine is the one people see.
void ui_text_emoji_are_whole_at_every_size_on_the_windows_engine() {
#ifndef Q_OS_WIN
  patchy::test::skip("Windows platform only");
#else
  run_probe("windows");
#endif
}

// What a text session shows of a large emoji is what the layer holds before it and after it.
void ui_text_emoji_preview_matches_the_layer() {
  const auto files = patchy::test::test_font_candidates(patchy::test::TestFontRole::ColorEmoji);
  const auto file = std::find_if(files.begin(), files.end(), [](const QString& path) { return QFile::exists(path); });
  if (file == files.end()) {
    patchy::test::skip(patchy::test::SkipKind::platform, "no emoji font on this machine");
  }
  const auto family = QFontDatabase::applicationFontFamilies(QFontDatabase::addApplicationFont(*file)).value(0);
  patchy::ui::MainWindow window;
  show_window(window);
  window.resize(1400, 1000);
  CHECK(scripting_support::run_script(
      window, QStringLiteral("const d = app.newDocument(2400, 1200, {name: 'Emoji'});\n"
                             "d.addTextLayer('%1', {x: 100, y: 100, size: 700, font: '%2', color: '#0000ff'}).name = 'Emoji';")
                  .arg(kCard, family)));
  auto* canvas = require_canvas(window);
  canvas->set_zoom(0.25);
  auto& document = patchy::ui::MainWindowTestAccess::document(window);
  const auto settle = [&] {
    QApplication::processEvents();
    (void)wait_for_text_editor_settled(*canvas, 3000);
    CHECK(process_events_until([&] { return canvas->render_settled(); }, 20000));
    QApplication::processEvents();
  };
  const auto layer = [&] {
    const auto* found = scripting_support::layer_named(std::as_const(document), "Emoji");
    CHECK(found != nullptr);
    return found;
  };
  settle();
  const auto ink = [](const patchy::PixelBuffer& pixels) {
    return ink_of(patchy::ui::qimage_from_pixel_buffer(pixels).convertToFormat(QImage::Format_ARGB32));
  };
  const auto one = ink(layer()->pixels());
  CHECK(one.box.width() > 500);
  CHECK(one.letters < 0.01 * one.pictures);

  const auto editor = [&] { return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); };
  const auto preview = [&] {
    CHECK(editor() != nullptr);
    const auto* found = preview_layer_for_editor(document, *editor());
    CHECK(found != nullptr);
    return std::pair{found->bounds(), found->pixels()};
  };
  const auto open = [&] {
    patchy::ui::MainWindowTestAccess::edit_text_layer(window, layer()->id());
    settle();
  };
  const auto expect_layer = [&](const std::pair<patchy::Rect, patchy::PixelBuffer>& shown) {
    const auto& bounds = layer()->bounds();
    std::printf("  shown at %d,%d %dx%d, the layer at %d,%d %dx%d\n", shown.first.x, shown.first.y, shown.first.width,
                shown.first.height, bounds.x, bounds.y, bounds.width, bounds.height);
    CHECK(bounds.x == shown.first.x && bounds.y == shown.first.y);
    CHECK(patchy::ui::pixel_buffers_equal(layer()->pixels(), shown.second));
  };
  open();
  editor()->moveCursor(QTextCursor::End);
  editor()->insertPlainText(kCard);
  settle();
  const auto typed = preview();
  CHECK(std::abs(ink(typed.second).pictures / one.pictures - 2.0) < 0.02);
  send_key_press(*editor(), Qt::Key_Return, Qt::ControlModifier);
  (void)wait_for_text_editor_closed(*canvas, 3000);
  settle();
  expect_layer(typed);
  open();
  expect_layer(preview());
  send_key(*editor(), Qt::Key_Escape);
  settle();

  patchy::TextWarp arc;
  arc.style = "warpArc";
  arc.value = 20.0;
  auto* warped = document.find_layer(layer()->id());
  CHECK(warped != nullptr);
  CHECK(patchy::ui::MainWindowTestAccess::apply_text_warp(window, *warped, arc));
  const auto bent = ink(layer()->pixels());
  std::printf("  warped, they cover %.3f of what they did\n", bent.pictures / ink(typed.second).pictures);
  // The arc spreads what is above the baseline, by a fifth for a text two thirds as high as it is wide.
  CHECK(bent.pictures > 0.95 * ink(typed.second).pictures && bent.pictures < 1.3 * ink(typed.second).pictures);
  CHECK(bent.letters < 0.01 * bent.pictures);
}

}  // namespace

int patchy::test::ui::run_text_emoji_probe() {
  std::printf("  platform: %s\n", qPrintable(QGuiApplication::platformName()));
  const auto added = [](int id, const QString& family) {
    CHECK(QFontDatabase::applicationFontFamilies(id).contains(family));
  };
  added(QFontDatabase::addApplicationFont(
            QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/liberation/LiberationSans-Regular.ttf")),
        letter_family());
  added(QFontDatabase::addApplicationFontFromData(patchy::test::layered_emoji_font()), emoji_family());
  Findings findings;
  check_pictures(findings);
  check_letters(findings);
  check_system_emoji(findings);
  check_borrowed_emoji(findings);
#if defined(PATCHY_HAVE_QT_PDF)
  check_pdf(findings);
  check_pdf_rim(findings);
#else
  std::printf("  built without Qt PDF: no PDF check\n");
#endif
  std::printf("  %d wrong\n", findings.wrong);
  std::fflush(stdout);
  return findings.wrong == 0 ? 0 : 1;
}

std::vector<patchy::test::TestCase> text_emoji_tests() {
  return {
      {"ui_text_emoji_are_whole_at_every_size", ui_text_emoji_are_whole_at_every_size},
      {"ui_text_emoji_are_whole_at_every_size_on_the_windows_engine",
       ui_text_emoji_are_whole_at_every_size_on_the_windows_engine},
      {"ui_text_emoji_preview_matches_the_layer", ui_text_emoji_preview_matches_the_layer},
  };
}
