// The Character panel's horizontal and vertical scale reshape the letters, whatever lays them out
// (GitHub issue 901). On Windows the DirectWrite engine stretched the advances of a letter larger than
// 64 px and not its outline, which the offscreen platform's FreeType engine never shows. So the checks
// run in a child process (--text-glyph-scale-probe): on the suite's platform, and on Windows again on
// the real one. The child also keeps the made-up condensed faces out of the suite's font database.
#include "test_harness.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/text_document.hpp"
#include "ui/text_render.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QByteArray>
#include <QCoreApplication>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QImage>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Scales {
  double horizontal{1.0};
  double vertical{1.0};
};

// How a text is laid out and drawn.
struct Layout {
  const char* name;
  bool boxed{false};
  bool photoshop{false};
  bool vertical{false};
  QTransform transform{};
  int tracking{0};
};

struct Sample {
  QString family;
  int size{100};
  Layout layout;
  std::vector<Scales> letters;  // one "H" each
};

QString runs_text(const Sample& sample) {
  auto text = QStringLiteral("v8");
  for (std::size_t index = 0; index < sample.letters.size(); ++index) {
    const auto& scales = sample.letters[index];
    text += QStringLiteral("\n%1\t1\t%2\t0\t0\t#000000\t%3\tauto\t%4\t%5\t%6\t0\t\t0\t0\t0")
                .arg(static_cast<int>(index))
                .arg(sample.size)
                .arg(QString::fromLatin1(sample.family.toUtf8().toPercentEncoding()))
                .arg(sample.layout.tracking)
                .arg(QString::number(scales.horizontal, 'g', 17), QString::number(scales.vertical, 'g', 17));
  }
  return text;
}

patchy::ui::TextToolSettings settings_of(const Sample& sample) {
  patchy::ui::TextToolSettings settings;
  settings.text = QString(static_cast<qsizetype>(sample.letters.size()), QLatin1Char('H'));
  settings.family = sample.family;
  settings.size = sample.size;
  settings.boxed = sample.layout.boxed;
  settings.box_width = 1200;
  settings.box_height = 600;
  settings.photoshop_layout = sample.layout.photoshop;
  settings.vertical = sample.layout.vertical;
  return settings;
}

// The letters as drawn, in reading order. An "H" has ink in every one of its columns and rows, so the
// empty ones between two letters part them. A quarter turn is turned back first.
std::vector<QRect> drawn_letters(const Sample& sample) {
  const auto rendered = patchy::ui::render_text_pixels_with_local_rect(
      settings_of(sample), Qt::black, 1200, QString(), runs_text(sample), std::nullopt, 1.0, sample.layout.transform);
  auto image = patchy::ui::qimage_from_pixel_buffer(rendered.pixels).convertToFormat(QImage::Format_RGBA8888);
  if (std::abs(sample.layout.transform.m12()) > 0.5) {
    image = image.transformed(QTransform().rotate(-90.0));
  }
  const auto ink = [&image](int x, int y) { return image.constScanLine(y)[x * 4 + 3] > 127; };
  const bool down = sample.layout.vertical;
  std::vector<QRect> letters;
  bool inside = false;
  for (int along = 0; along < (down ? image.height() : image.width()); ++along) {
    int first = -1;
    int last = -1;
    for (int across = 0; across < (down ? image.width() : image.height()); ++across) {
      if (down ? ink(across, along) : ink(along, across)) {
        first = first < 0 ? across : first;
        last = across;
      }
    }
    if (first < 0) {
      inside = false;
      continue;
    }
    const QRect slice = down ? QRect(first, along, last - first + 1, 1) : QRect(along, first, 1, last - first + 1);
    if (inside) {
      letters.back() = letters.back().united(slice);
    } else {
      letters.push_back(slice);
    }
    inside = true;
  }
  return letters;
}

// Where the caret layout puts the second letter, from the first.
double caret_step(const Sample& sample) {
  const auto plan = patchy::ui::build_text_render_plan(settings_of(sample), Qt::black, 1200, QString(), runs_text(sample),
                                                       std::nullopt, 1.0, sample.layout.transform, 1.0);
  const auto line = plan.built.document->begin().layout()->lineAt(0);
  // The Photoshop layout's transform takes up what a whole percent of stretch leaves over.
  return (line.cursorToX(1) - line.cursorToX(0)) * std::hypot(plan.document_transform.m11(), plan.document_transform.m12());
}

std::string text_of(const QRect& rect) {
  return std::to_string(rect.width()) + "x" + std::to_string(rect.height()) + "+" + std::to_string(rect.left()) + "+" +
         std::to_string(rect.top());
}

// Every letter is its plain shape times its own two scales, and stands where the caret does.
int count_wrong_letters(const QString& family, bool verbose) {
  const std::vector<Layout> layouts = {
      {"point"},
      {"box", true},
      {"tracked point", false, false, false, QTransform(), 200},
      {"Photoshop point", false, true},
      {"Photoshop box", true, true},
      {"turned point", false, false, false, QTransform().rotate(90.0)},
      {"turned box", true, false, false, QTransform().rotate(90.0)},
      {"turned Photoshop point", false, true, false, QTransform().rotate(90.0)},
      {"vertical point", false, false, true},
      {"vertical box", true, false, true},
      {"turned vertical point", false, false, true, QTransform().rotate(90.0)},
  };
  const std::vector<std::vector<Scales>> scales = {
      {{2.0, 1.0}, {2.0, 1.0}}, {{0.5, 1.0}, {0.5, 1.0}}, {{1.0, 2.0}, {1.0, 2.0}}, {{1.0, 0.5}, {1.0, 0.5}},
      {{2.0, 2.0}, {2.0, 2.0}}, {{2.0, 0.5}, {2.0, 0.5}}, {{0.5, 2.0}, {0.5, 2.0}}, {{1.0, 1.0}, {2.0, 1.0}},
      {{1.0, 2.0}, {1.0, 1.0}}, {{1.02, 1.0}, {1.02, 1.0}}, {{1.33, 1.0}, {1.33, 1.0}}, {{1.0, 0.2}, {1.0, 0.2}},
  };
  int wrong = 0;
  for (const int size : {40, 100}) {
    for (const auto& layout : layouts) {
      const auto plain = drawn_letters({family, size, layout, {{}, {}}});
      if (plain.size() != 2U) {
        std::printf("  %s %d %s: %zu plain letters\n", qPrintable(family), size, layout.name, plain.size());
        ++wrong;
        continue;
      }
      for (const auto& pair : scales) {
        if (size * pair[0].vertical < 16.0) {
          continue;  // too low for a crossbar that counts as ink
        }
        const Sample sample{family, size, layout, pair};
        const auto letters = drawn_letters(sample);
        bool right = letters.size() == 2U;
        for (std::size_t index = 0; right && index < 2U; ++index) {
          right = std::abs(letters[index].width() - plain[index].width() * pair[index].horizontal) <= 2.5 &&
                  std::abs(letters[index].height() - plain[index].height() * pair[index].vertical) <= 2.5;
        }
        const bool alike = pair[0].horizontal == pair[1].horizontal;
        const auto step = alike && !layout.vertical ? caret_step(sample) : 0.0;
        if (right && alike && !layout.vertical) {
          right = std::abs(letters[1].left() - letters[0].left() - step) <= 1.5;
        }
        if (!right || verbose) {
          std::printf("  %s %s %d %s, H %g %g V %g %g: plain %s, drawn", right ? "ok" : "WRONG", qPrintable(family), size,
                      layout.name, pair[0].horizontal, pair[1].horizontal, pair[0].vertical, pair[1].vertical,
                      text_of(plain[0]).c_str());
          for (const auto& letter : letters) {
            std::printf(" %s", text_of(letter).c_str());
          }
          std::printf(", caret step %g\n", step);
        }
        wrong += right ? 0 : 1;
      }
    }
  }
  std::fflush(stdout);
  return wrong;
}

void register_as(const QString& family, const QByteArray& font) {
  // Windows lists the Condensed face of a family under a name of its own as well.
  CHECK(QFontDatabase::applicationFontFamilies(QFontDatabase::addApplicationFontFromData(font)).contains(family));
}

// Liberation Sans under another family, PostScript and style name, each as long as the one it
// replaces, and with another OS/2 width class (3 is Condensed). The letters stay the same.
QByteArray renamed(QByteArray font, const char* family, const char* postscript, const char* style, char width_class) {
  const auto number = [&font](qsizetype at, int bytes) {
    std::uint32_t value = 0;
    for (int index = 0; index < bytes; ++index) {
      value = value << 8U | static_cast<unsigned char>(font.at(at + index));
    }
    return static_cast<qsizetype>(value);
  };
  for (qsizetype table = 0; table < number(4, 2); ++table) {
    const auto entry = 12 + table * 16;
    if (font.mid(entry, 4) == "OS/2") {
      font[number(entry + 8, 4) + 7] = width_class;
    }
  }
  const auto wide = [](const char* text) {
    QByteArray bytes;
    for (; *text != 0; ++text) {
      bytes.append('\0').append(*text);
    }
    return bytes;
  };
  for (const auto& [from, to] : {std::pair{"Liberation Sans", family}, std::pair{"LiberationSans", postscript},
                                 std::pair{"Regular", style}}) {
    font.replace(QByteArray(from), QByteArray(to));
    font.replace(wide(from), wide(to));
  }
  return font;
}

void run_probe(const QByteArray& platform) {
  QProcess probe;
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert(QStringLiteral("PATCHY_UI_TEST_PLATFORM"), QString::fromLatin1(platform));
  probe.setProcessEnvironment(environment);
  probe.setProcessChannelMode(QProcess::MergedChannels);
  probe.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--text-glyph-scale-probe")});
  CHECK(probe.waitForStarted(30000));
  CHECK(probe.waitForFinished(180000));
  const auto output = probe.readAll().replace("\r\n", "\n");
  std::printf("%s", output.constData());
  std::fflush(stdout);
  CHECK(output.contains("platform: " + platform));
  CHECK(probe.exitStatus() == QProcess::NormalExit && probe.exitCode() == 0);
}

void ui_text_glyph_scales_reshape_letters() {
  run_probe(QGuiApplication::platformName().toLatin1());
}

// The same on the Windows platform, whose font engine is the one people see.
void ui_text_glyph_scales_reshape_letters_on_the_windows_engine() {
#ifndef Q_OS_WIN
  patchy::test::skip("Windows platform only");
#else
  run_probe("windows");
#endif
}

}  // namespace

int patchy::test::ui::run_text_glyph_scale_probe(const QStringList& families) {
  std::printf("  platform: %s\n", qPrintable(QGuiApplication::platformName()));
  int wrong = 0;
  if (families.isEmpty()) {
    QFile file(QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/liberation/LiberationSans-Regular.ttf"));
    CHECK(file.open(QIODevice::ReadOnly));
    const auto font = file.readAll();
    const auto sans = QStringLiteral("Liberation Sans");
    register_as(sans, font);
    wrong += count_wrong_letters(sans, false);
    // Qt divides every stretch asked of a Condensed face by 75%, as it does for Impact.
    const auto slim = QStringLiteral("Liberation Slim");
    register_as(slim, renamed(font, "Liberation Slim", "LiberationSlim", "Regular", 3));
    wrong += count_wrong_letters(slim, false);
    // A family with a Condensed face beside the normal one, as Arial has Arial Narrow: Qt goes over to
    // it when the normal one is asked to be narrower.
    const auto pair = QStringLiteral("Liberation Pair");
    register_as(pair, renamed(font, "Liberation Pair", "LiberationPair", "Regular", 5));
    register_as(pair, renamed(font, "Liberation Pair", "LiberationThin", "Slimmer", 3));
    wrong += count_wrong_letters(pair, false);
  }
  for (const auto& family : families) {
    wrong += count_wrong_letters(family, true);
  }
  return wrong == 0 ? 0 : 1;
}

std::vector<patchy::test::TestCase> text_glyph_scale_tests() {
  return {
      {"ui_text_glyph_scales_reshape_letters", ui_text_glyph_scales_reshape_letters},
      {"ui_text_glyph_scales_reshape_letters_on_the_windows_engine",
       ui_text_glyph_scales_reshape_letters_on_the_windows_engine},
  };
}
