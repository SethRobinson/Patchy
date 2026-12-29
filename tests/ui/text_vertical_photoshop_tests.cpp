// Five places where vertical text used to differ from Photoshop: what the two scales stretch, where the
// columns of a box stand, the saved place of text with mixed sizes, a column that does not fit its box,
// and a word longer than its area. The numbers are Photoshop 2027 captures
// (docs/text-render-calibration-vertical-rtl.md).
#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/pixel_buffer.hpp"
#include "core/vector_shape.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "scripting_test_support.hpp"
#include "test_fonts.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"
#include "ui/text_document.hpp"
#include "ui/text_layout.hpp"
#include "ui/text_render.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFontDatabase>
#include <QImage>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace patchy::test::ui;
using patchy::test::ui::scripting_support::layer_named;
using patchy::test::ui::scripting_support::run_script;
using patchy::ui::MainWindow;
using patchy::ui::MainWindowTestAccess;

// A bundled face, and in fractions of the em the tops of its "d" and its "H".
struct Face {
  const char* family;
  double d;
  double cap;
  [[nodiscard]] QString name() const { return QString::fromLatin1(family); }
  // From the right side of a box to the axis of its first column.
  [[nodiscard]] double inset(double size) const { return (d - cap / 2.0) * size; }
};
constexpr Face kSans{"Liberation Sans", 0.72461, 0.68799};
constexpr Face kCarlito{"Carlito", 0.69434, 0.6416};
constexpr Face kJapanese{"Noto Sans JP", 0.796, 0.733};
const QString kEast = QString::fromUtf8("\xe6\x9d\xb1");  // a Han letter

void register_families() {
  static const bool registered = [] {
    patchy::test::register_test_fonts(patchy::test::TestFontRole::UiDefault);
    const auto root = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/");
    for (const auto* file :
         {"liberation/LiberationSans-Regular.ttf", "carlito/Carlito-Regular.ttf", "noto_sans_jp/NotoSansJP-Regular.ttf"}) {
      CHECK(QFontDatabase::addApplicationFont(root + QLatin1String(file)) >= 0);
    }
    return true;
  }();
  (void)registered;
}

struct Letters {
  int length{0};
  double size{40.0};
  double horizontal{1.0};
  double vertical{1.0};
  bool on_its_side{false};
  double leading{0.0};  // 0: auto
  Face face{kSans};
};

struct Story {
  QString text;
  std::vector<Letters> runs;

  Story(QString story_text, std::vector<Letters> letters) : text(std::move(story_text)), runs(std::move(letters)) {
    int covered = 0;
    for (const auto& run : runs) {
      covered += run.length;
    }
    if (runs.back().length == 0) {
      runs.back().length = static_cast<int>(text.size()) - covered;
    }
  }
};

QString number(double value) {
  return QString::number(value, 'g', 17);
}

QString runs_text(const Story& story, int red_start = 0, int red_length = 0) {
  auto text = QStringLiteral("v9");
  int start = 0;
  for (const auto& run : story.runs) {
    const int end = start + run.length;
    while (start < end) {
      const bool red = start >= red_start && start < red_start + red_length;
      const int to = std::min(end, red ? red_start + red_length : (start < red_start ? red_start : end));
      text += QStringLiteral("\n%1\t%2\t%3\t0\t0\t%4\t")
                  .arg(start)
                  .arg(to - start)
                  .arg(number(run.size), red ? QStringLiteral("#ff0000") : QStringLiteral("#000000")) +
              QString::fromLatin1(run.face.name().toUtf8().toPercentEncoding()) +
              QStringLiteral("\t%1\t0\t%2\t%3\t0\t\t0\t%4\t0\t")
                  .arg(run.leading > 0.0 ? number(run.leading) : QStringLiteral("auto"), number(run.horizontal),
                       number(run.vertical), run.on_its_side ? QStringLiteral("2") : QStringLiteral("0")) +
              patchy::ui::serialize_text_character_styles(patchy::ui::TextCharacterStyles{});
      start = to;
    }
  }
  return text;
}

struct Frame {
  int width{0};  // 0: point text
  int height{0};
  std::vector<std::pair<double, double>> area;  // a contour in place of the box
};

Frame area_of(std::vector<std::pair<double, double>> corners) {
  Frame frame;
  for (const auto& [x, y] : corners) {
    frame.width = std::max(frame.width, static_cast<int>(std::ceil(x)));
    frame.height = std::max(frame.height, static_cast<int>(std::ceil(y)));
  }
  frame.area = std::move(corners);
  return frame;
}

const Frame kPoint{};
const Frame kBox{300, 400, {}};

patchy::ui::TextToolSettings settings_of(const Story& story, const Frame& frame) {
  register_families();
  patchy::ui::TextToolSettings settings;
  settings.text = story.text;
  settings.family = story.runs.front().face.name();
  settings.size = static_cast<int>(std::lround(story.runs.front().size));
  settings.vertical = true;
  settings.boxed = frame.width > 0;
  settings.box_width = frame.width;
  settings.box_height = frame.height;
  if (!frame.area.empty()) {
    patchy::VectorPath path;
    auto& outline = path.subpaths.emplace_back();
    outline.closed = true;
    for (const auto& [x, y] : frame.area) {
      outline.anchors.push_back({x, y, x, y, x, y, false});
    }
    settings.area = std::move(path);
  }
  return settings;
}

patchy::ui::TextRenderPlan plan_of(const Story& story, const Frame& frame, const QString& paragraphs = {}) {
  return patchy::ui::build_text_render_plan(settings_of(story, frame), Qt::black, std::max(1, frame.width), paragraphs,
                                            runs_text(story), std::nullopt, 1.0, QTransform(), 1.0);
}

template <typename Accept>
QRect ink_rect(const QImage& image, Accept accept) {
  QRect ink;
  for (int y = 0; y < image.height(); ++y) {
    const auto* row = image.constScanLine(y);
    for (int x = 0; x < image.width(); ++x) {
      if (accept(row + x * 4)) {
        ink = ink.isNull() ? QRect(x, y, 1, 1) : ink.united(QRect(x, y, 1, 1));
      }
    }
  }
  return ink;
}

QImage image_of(const patchy::PixelBuffer& pixels) {
  return patchy::ui::qimage_from_pixel_buffer(pixels).convertToFormat(QImage::Format_RGBA8888);
}

bool is_ink(const uchar* pixel) {
  return pixel[3] > 60;
}

// Where letters [start, start + length) are drawn, in text-local pixels.
QRectF drawn(const Story& story, const Frame& frame, int start, int length = 1) {
  const auto rendered = patchy::ui::render_text_pixels_with_local_rect(settings_of(story, frame), Qt::black,
                                                                       std::max(1, frame.width), QString(),
                                                                       runs_text(story, start, length));
  const auto ink = ink_rect(image_of(rendered.pixels), [](const uchar* pixel) { return pixel[0] > 100 && pixel[3] > 60; });
  return ink.isNull() ? QRectF() : QRectF(ink).translated(rendered.local_rect.topLeft());
}

std::string text_of(const QRectF& rect) {
  const auto pixels = rect.toAlignedRect();
  return std::to_string(pixels.left()) + "," + std::to_string(pixels.top()) + " " + std::to_string(pixels.width()) + "x" +
         std::to_string(pixels.height());
}

void check_near(double actual, double wanted, double tolerance, const std::string& what) {
  if (std::abs(actual - wanted) > tolerance) {
    std::cout << "  " << what << ": " << actual << ", expected " << wanted << '\n';
  }
  CHECK(std::abs(actual - wanted) <= tolerance);
}

// The story as its columns show it, with the hung spaces left out.
std::vector<QString> columns_of(const Story& story, const patchy::ui::TextRenderPlan& plan) {
  std::vector<QString> texts;
  for (const auto& column : plan.vertical_plan.columns) {
    texts.push_back(story.text.mid(column.start, column.end - column.start).trimmed());
  }
  return texts;
}

void check_columns(const Story& story, const Frame& frame, const std::vector<std::pair<const char*, double>>& wanted,
                   const std::string& what) {
  const auto plan = plan_of(story, frame);
  const auto texts = columns_of(story, plan);
  bool same = texts.size() == wanted.size();
  for (std::size_t index = 0; same && index < wanted.size(); ++index) {
    same = texts[index] == QString::fromUtf8(wanted[index].first) &&
           std::abs(plan.vertical_plan.columns[index].axis - wanted[index].second) < 0.05;
  }
  if (!same) {
    std::cout << "  " << what << ":";
    for (std::size_t index = 0; index < texts.size(); ++index) {
      std::cout << " \"" << texts[index].toStdString() << "\" at " << plan.vertical_plan.columns[index].axis;
    }
    std::cout << "; expected";
    for (const auto& [text, axis] : wanted) {
      std::cout << " \"" << text << "\" at " << axis;
    }
    std::cout << '\n';
  }
  CHECK(same);
}

// ---- 1. The scales ----

// The Character panel's horizontal scale makes a letter wider across its column and the vertical one
// longer along it, whether it stands or lies on its side; a letter that stands in a run of lying ones too.
void ui_vertical_scales_stretch_across_and_along_the_column() {
  struct Case {
    const char* name;
    QString text;
    bool on_its_side;
    Face face;
  };
  for (const auto& test : {Case{"upright", QStringLiteral("HH"), false, kSans}, Case{"on its side", QStringLiteral("HH"), true, kSans},
                           Case{"Japanese", kEast + kEast, false, kJapanese}, Case{"Japanese in a run on its side", kEast + kEast, true, kJapanese},
                           Case{"on its side beside Japanese", QStringLiteral("H") + kEast, true, kJapanese}}) {
    const auto story_of = [&test](double horizontal, double vertical) {
      return Story{test.text, {{0, 60, horizontal, vertical, test.on_its_side, 0.0, test.face}}};
    };
    for (const auto& frame : {kPoint, kBox, area_of({{0, 0}, {300, 0}, {300, 380}, {40, 380}})}) {
      const auto name = std::string(test.name) + (frame.width == 0 ? " point" : frame.area.empty() ? " box" : " area");
      const auto plain = drawn(story_of(1.0, 1.0), frame, 0);
      const auto plain_plan = plan_of(story_of(1.0, 1.0), frame);
      const auto& plain_column = plain_plan.vertical_plan.columns.front();
      CHECK(!plain.isEmpty());
      for (const auto& [horizontal, vertical] : std::vector<std::pair<double, double>>{{2.0, 1.0}, {1.0, 1.5}, {1.5, 0.75}}) {
        const auto scaled = drawn(story_of(horizontal, vertical), frame, 0);
        const auto what = name + " " + std::to_string(horizontal) + " x " + std::to_string(vertical);
        check_near(scaled.width(), plain.width() * horizontal, 2.5, what + " across");
        check_near(scaled.height(), plain.height() * vertical, 2.5, what + " along");
        const auto plan = plan_of(story_of(horizontal, vertical), frame);
        CHECK(plan.vertical_plan.columns.size() == 1U);
        const auto& column = plan.vertical_plan.columns.front();
        CHECK(column.cells.size() == 2U && plain_column.cells.size() == 2U);
        check_near(column.cells.front().advance, plain_column.cells.front().advance * vertical, 0.75, what + " advance");
        if (frame.width != 0) {
          check_near(column.axis, plain_column.axis, 0.01, what + " column");
          check_near(scaled.center().x(), plain.center().x(), 1.5, what + " middle");
        }
      }
    }
  }
  // A word on its side made half as high again across the column keeps its length to the pixel. A font
  // stretch did not: Arial came out 8% longer.
  for (const auto& face : {kSans, Face{"Arial", 0.7168, 0.716}}) {
    if (!QFontDatabase::hasFamily(face.name())) {
      std::cout << "  no " << face.family << " here\n";
      continue;
    }
    const auto word = [&face](double horizontal, double vertical) {
      return Story{QStringLiteral("SIDE"), {{0, 48, horizontal, vertical, true, 0.0, face}}};
    };
    const auto plain = drawn(word(1.0, 1.0), kPoint, 0);
    for (const auto& [horizontal, vertical] : std::vector<std::pair<double, double>>{{1.5, 1.0}, {2.0, 1.0}, {1.0, 1.5}, {1.3, 0.85}}) {
      const auto scaled = drawn(word(horizontal, vertical), kPoint, 0);
      const auto what = std::string("SIDE in ") + face.family + " " + std::to_string(horizontal) + " x " + std::to_string(vertical);
      check_near(scaled.height(), plain.height() * vertical, 1.5, what + " along");
      check_near(scaled.width(), plain.width() * horizontal, 1.5, what + " across");
    }
  }
  // A space is as long as its width times the scale along the column on its side, across it when upright.
  for (const bool on_its_side : {false, true}) {
    const auto space = [on_its_side](double horizontal, double vertical) {
      const Story story{QStringLiteral("H H"), {{0, 60, horizontal, vertical, on_its_side}}};
      const auto plan = plan_of(story, kPoint);
      const auto& cells = plan.vertical_plan.columns.front().cells;
      CHECK(cells.size() == 3U);
      return cells.size() == 3U ? cells[1].advance : 0.0;
    };
    const auto name = std::string("space ") + (on_its_side ? "on its side" : "upright");
    check_near(space(2.0, 1.0), space(1.0, 1.0) * (on_its_side ? 1.0 : 2.0), 0.5, name + ", wide");
    check_near(space(1.0, 2.0), space(1.0, 1.0) * (on_its_side ? 2.0 : 1.0), 0.5, name + ", tall");
  }
  // Horizontal text: the horizontal scale is the width, the vertical one the height.
  auto settings = settings_of(Story{QStringLiteral("H"), {{0, 60, 1.0, 1.0}}}, kPoint);
  settings.vertical = false;
  const auto flat = [&settings](double horizontal, double vertical) {
    const Story story{QStringLiteral("H"), {{0, 60, horizontal, vertical}}};
    const auto rendered =
        patchy::ui::render_text_pixels_with_local_rect(settings, Qt::black, 1, QString(), runs_text(story));
    return QRectF(ink_rect(image_of(rendered.pixels), is_ink));
  };
  check_near(flat(2.0, 1.0).width(), 2.0 * flat(1.0, 1.0).width(), 2.5, "horizontal text, wide");
  check_near(flat(1.0, 1.5).height(), 1.5 * flat(1.0, 1.0).height(), 2.5, "horizontal text, tall");
}

// Letters on their side are centred by their cap height, whatever their size, their face and their scales.
void ui_vertical_letters_on_their_side_centre_by_the_cap_height() {
  for (const auto& face : {kSans, kCarlito, kJapanese}) {
    for (const auto size : {24.0, 60.0}) {
      for (const auto horizontal : {1.0, 1.5}) {
        const Story story{QStringLiteral("Hg"), {{0, size, horizontal, 1.0, true, 0.0, face}}};
        const auto axis = plan_of(story, kPoint).vertical_plan.columns.front().axis;
        const auto ink = drawn(story, kPoint, 0);
        const auto what = std::string(face.family) + " " + std::to_string(size) + " x" + std::to_string(horizontal);
        check_near(ink.center().x(), axis, 1.0, what + " middle");
        check_near(ink.width(), face.cap * size * horizontal, 2.0, what + " height of the capital");
      }
    }
  }
}

// ---- 2. The columns of a box and an area ----

// The first column stands where the baseline of lying letters is one "d" from the right side: by the
// largest letter of each kind, and by nothing else.
void ui_vertical_box_first_column_stands_where_photoshop_puts_it() {
  const auto rectangle = area_of({{0, 0}, {300, 0}, {300, 400}, {0, 400}});
  const auto check = [&](const Story& story, double inset, const std::string& what) {
    for (const auto& frame : {kBox, rectangle}) {
      const auto plan = plan_of(story, frame);
      CHECK(!plan.vertical_plan.columns.empty());
      if (!plan.vertical_plan.columns.empty()) {
        check_near(plan.vertical_plan.columns.front().axis, 300.0 - inset, 0.05, what + (frame.area.empty() ? " box" : " area"));
      }
    }
  };
  for (const auto& face : {kSans, kCarlito, kJapanese}) {
    for (const auto size : {12.0, 32.0, 61.5, 96.0}) {
      const Story story{QStringLiteral("Hag"), {{0, size, 1.0, 1.0, false, 0.0, face}}};
      check(story, face.inset(size), std::string(face.family) + " " + std::to_string(size));
      const auto ink = drawn(Story{QStringLiteral("H"), {{0, size, 1.0, 1.0, false, 0.0, face}}}, kBox, 0);
      check_near(ink.center().x(), 300.0 - face.inset(size), 1.25, std::string(face.family) + " drawn");
    }
  }
  const auto inset = kSans.inset(60.0);
  check({QStringLiteral("Hag"), {{0, 60, 1.0, 1.0, false, 20.0}}}, inset, "leading 20");
  check({QStringLiteral("Hag"), {{0, 60, 1.0, 1.0, false, 150.0}}}, inset, "leading 150");
  check({QStringLiteral("Hag"), {{0, 60, 2.0, 0.5}}}, inset, "scales");
  check({QStringLiteral("Hag"), {{0, 60, 1.5, 1.0, true}}}, inset, "on its side");
  check({QStringLiteral("Hag"), {{1, 30}, {1, 60}, {0, 20}}}, inset, "mixed sizes");
  check({QStringLiteral("H\nag"), {{2, 30}, {0, 60}}}, kSans.inset(30.0), "a larger second column");
  check({QStringLiteral("\nag"), {{1, 60}, {0, 20}}}, inset, "an empty first paragraph");
  // The highest "d" and the highest "H" need not be the same letter's.
  check({QStringLiteral("Hag"), {{1, 60, 1.0, 1.0, false, 0.0, kCarlito}, {0, 52, 1.0, 1.0, false, 0.0, kJapanese}}},
        kCarlito.d * 60.0 - kCarlito.cap * 30.0, "mixed faces");
}

// From one column to the next: the leading of the column before, between the right sides of their em boxes.
void ui_vertical_columns_follow_the_leading_of_the_column_before() {
  const auto rectangle = area_of({{0, 0}, {300, 0}, {300, 400}, {0, 400}});
  for (const auto& frame : {kPoint, kBox, rectangle}) {
    const auto check = [&frame](const Story& story, const std::vector<double>& steps, const char* what) {
      const auto plan = plan_of(story, frame);
      const auto& columns = plan.vertical_plan.columns;
      CHECK(columns.size() == steps.size() + 1U);
      for (std::size_t index = 0; index < steps.size() && index + 1U < columns.size(); ++index) {
        check_near(columns[index].axis - columns[index + 1U].axis, steps[index], 0.05, what);
      }
    };
    check({QStringLiteral("AB\nCD\nEF"), {{0, 40}}}, {48.0, 48.0}, "one size");
    check({QStringLiteral("AB\nCD\nEF"), {{0, 40, 1.0, 1.0, false, 70.0}}}, {70.0, 70.0}, "one leading");
    check({QStringLiteral("AB\nCD\nEF"), {{3, 40}, {3, 80}, {0, 40}}}, {-20.0 + 48.0 + 40.0, -40.0 + 96.0 + 20.0}, "a large column");
    check({QStringLiteral("AB\nCD\nEF"), {{3, 40, 1.0, 1.0, false, 60.0}, {3, 40, 1.0, 1.0, false, 90.0}, {0, 40}}}, {60.0, 90.0}, "leadings");
    check({QStringLiteral("AB\nCD\nEF"), {{0, 40, 2.0, 0.5}}}, {48.0, 48.0}, "scales");
  }
}

// ---- 4. A column that does not fit ----

// A column whose em box is not whole inside the frame is hidden with all that follow. It stays in the
// story, the layout says so, and nothing answers for it but the end of the last column shown.
void ui_vertical_box_hides_a_column_that_does_not_fit() {
  const Story story{QStringLiteral("ONE\nTWO\nSIX"), {{0, 40}}};
  // The third axis is an inset and two 48 px columns from the side, and its em box reaches 20 further.
  const auto needed = kSans.inset(40.0) + 96.0 + 20.0;
  const int tight = static_cast<int>(std::floor(needed));
  for (const bool area : {false, true}) {
    const auto frame_of = [area](int width) {
      return area ? area_of({{0, 0}, {width, 0}, {width, 200}, {0, 200}}) : Frame{width, 200, {}};
    };
    const auto name = std::string(area ? "area " : "box ");
    for (const int width : {tight - 20, tight, tight + 1, tight + 60}) {
      const auto plan = plan_of(story, frame_of(width));
      const bool fits = width > tight;
      if (plan.vertical_plan.columns.size() != (fits ? 3U : 2U) || plan.hidden_lines != !fits) {
        std::cout << "  " << name << width << " of " << needed << ": " << plan.vertical_plan.columns.size()
                  << " columns, hidden " << plan.hidden_lines << '\n';
      }
      CHECK(plan.vertical_plan.columns.size() == (fits ? 3U : 2U));
      CHECK(plan.hidden_lines == !fits);
      CHECK(drawn(story, frame_of(width), 8, 3).isEmpty() == !fits);
      CHECK(!drawn(story, frame_of(width), 4, 3).isEmpty());
      const auto geometry = patchy::ui::TextLineGeometry::from_vertical_plan(*plan.built.document, plan.vertical_plan);
      const auto end_of_two = geometry.caret_rect(7);
      CHECK((geometry.caret_rect(10) == end_of_two) == !fits);
      CHECK(geometry.selection_rects(8, 11).empty() == !fits);
      CHECK((geometry.position_at(QPointF(1.0, 60.0)) >= 8) == fits);
    }
    // A later column that would fit does not come back, and neither the scales nor the leading decide.
    const Story large{QStringLiteral("ONE\nTWO\nSIX"), {{4, 40}, {4, 80}, {0, 10}}};
    const auto hidden = plan_of(large, frame_of(100));
    CHECK(hidden.vertical_plan.columns.size() == 1U && hidden.hidden_lines);
    const Story wide{QStringLiteral("ONE\nTWO\nSIX"), {{0, 40, 1.8, 0.8}}};
    CHECK(plan_of(wide, frame_of(tight + 1)).vertical_plan.columns.size() == 3U);
    CHECK(plan_of(wide, frame_of(tight)).vertical_plan.columns.size() == 2U);
  }
  // A box narrower than its first column still shows it.
  const auto narrow = plan_of(story, Frame{20, 200, {}});
  CHECK(narrow.vertical_plan.columns.size() == 1U && narrow.hidden_lines);
  CHECK(!drawn(story, Frame{20, 200, {}}, 0, 3).isEmpty());
}

// ---- 5. Long words ----

// Photoshop 2027, Arial 32 (the letters of "H" are one em each along the column): a word too long for a
// column goes on whole to one that holds it, passing by the shorter ones; a word no column that is left
// holds is split, from the first that takes a letter on.
void ui_vertical_area_splits_a_word_longer_than_its_columns() {
  const auto axis = [](int column) { return 500.0 - kSans.inset(32.0) - 38.4 * column; };
  const auto letters = [](const char* text) { return Story{QString::fromUtf8(text), {{0, 32}}}; };
  const auto triangle = area_of({{250, 0}, {500, 300}, {0, 300}});
  check_columns(letters("HHHHHHHHH"), triangle, {{"H", axis(1)}, {"HHHHHHHH", axis(6)}}, "triangle, one long word");
  check_columns(letters("HHHHHHHHH HHHHHH"), triangle, {{"H", axis(1)}, {"HHHHHHHH", axis(6)}, {"HHHHHH", axis(7)}},
                "triangle, a long and a short word");
  check_columns(letters("HHHHHH HH"), triangle, {{"HHHHHH", axis(5)}, {"HH", axis(6)}}, "triangle, words that fit");
  const auto legs = area_of({{0, 0}, {500, 0}, {500, 300}, {400, 300}, {400, 200}, {300, 200}, {300, 300}, {0, 300}});
  check_columns(letters("HH HHHHHHHHHH HHHH"), legs, {{"HH", axis(0)}, {"HHHHHHHHH", axis(1)}, {"H HHHH", axis(2)}},
                "columns of two lengths");
  const auto notch = area_of({{0, 0}, {500, 0}, {500, 300}, {0, 300}, {0, 200}, {450, 200}, {450, 140}, {0, 140}});
  check_columns(letters("HHHHHHHHHHHH HHHH HH"), notch,
                {{"HHHHHHHHH", axis(0)}, {"HHH", axis(1)}, {"HHHH", axis(2)}, {"HH", axis(2)}}, "columns in two parts");
  // Letters on their side are split between any two as well, and none is lost.
  const Story lying{QStringLiteral("incomprehensibilities"), {{0, 32, 1.0, 1.0, true}}};
  const auto plan = plan_of(lying, area_of({{0, 0}, {200, 0}, {200, 120}, {0, 120}}));
  QString shown;
  for (const auto& text : columns_of(lying, plan)) {
    shown += text;
  }
  CHECK(shown == lying.text && plan.vertical_plan.columns.size() >= 3U && !plan.hidden_lines);
}

// A box wraps its words the same way: after a space and between two letters when one of them is Chinese,
// Japanese or Korean, not at a hyphen; a space at the end of a full column takes no room.
void ui_vertical_box_wraps_whole_words() {
  const Frame box{400, 200, {}};
  const auto check = [&box](const QString& text, const std::vector<const char*>& wanted, const Face& face = kSans) {
    const Story story{text, {{0, 32, 1.0, 1.0, false, 0.0, face}}};
    std::vector<std::pair<const char*, double>> columns;
    for (std::size_t index = 0; index < wanted.size(); ++index) {
      columns.emplace_back(wanted[index], 400.0 - face.inset(32.0) - 38.4 * static_cast<double>(index));
    }
    check_columns(story, box, columns, text.toStdString());
  };
  check(QStringLiteral("HHH HHHH"), {"HHH", "HHHH"});
  check(QStringLiteral("HHHHHH HH"), {"HHHHHH", "HH"});
  check(QStringLiteral("HHHHHHHHH"), {"HHHHHH", "HHH"});
  check(QStringLiteral("H HHH-HHH"), {"H", "HHH-HH", "H"});
  const auto japanese = kEast + kEast + QStringLiteral("HHH") + kEast + kEast + kEast;
  check(japanese, {"\xe6\x9d\xb1\xe6\x9d\xb1HHH\xe6\x9d\xb1", "\xe6\x9d\xb1\xe6\x9d\xb1"}, kJapanese);
  // Aligned in the box without the space it wraps at.
  const Story story{QStringLiteral("HHH HHHH"), {{0, 32}}};
  for (const auto& [alignment, fraction] : {std::pair{"center", 0.5}, std::pair{"right", 1.0}}) {
    const auto plan = plan_of(story, box, QStringLiteral("v1\n0\t8\t%1").arg(QLatin1String(alignment)));
    CHECK(plan.vertical_plan.columns.size() == 2U);
    if (plan.vertical_plan.columns.size() == 2U) {
      check_near(plan.vertical_plan.columns[0].cells.front().top, (200.0 - 96.0) * fraction, 0.05, "three letters");
      check_near(plan.vertical_plan.columns[1].cells.front().top, (200.0 - 128.0) * fraction, 0.05, "four letters");
    }
  }
}

// ---- Layers, sessions and files ----

struct Page {
  MainWindow window;
  patchy::ui::CanvasWidget* canvas{nullptr};
  patchy::LayerId id{};

  explicit Page(const Story& story, const Frame& frame = {}) {
    register_families();
    show_window(window);
    window.resize(1200, 900);
    CHECK(run_script(window, QStringLiteral("var d = app.newDocument(620, 620);"
                                            "var t = d.addTextLayer('%1', {font: '%2', size: %3, x: %4, y: %5, color: '#000000', "
                                            "orientation: 'vertical'%6}); t.name = 'Title';")
                                 .arg(QString(story.text).replace(QLatin1Char('\n'), QStringLiteral("\\n")),
                                      story.runs.front().face.name())
                                 .arg(story.runs.back().size)
                                 .arg(frame.width == 0 ? 300 : 120)
                                 .arg(frame.width == 0 ? 90 : 60)
                                 .arg(frame.width == 0 ? QString()
                                                       : QStringLiteral(", box: {width: %1, height: %2}").arg(frame.width).arg(frame.height))));
    find_layer();
    set_runs(story);
  }

  explicit Page(const QString& path) {
    register_families();
    show_window(window);
    window.set_cli_automation_mode(true);  // no dialog for a font this machine does not have
    window.resize(1200, 900);
    CHECK(run_script(window, QStringLiteral("app.open('%1');").arg(QDir::fromNativeSeparators(path))));
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
  }

  // An editor that has closed waits for its deletion and still answers focus changes for its window.
  ~Page() { QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); }

  void find_layer(const char* name = "Title") {
    canvas = require_canvas(window);
    canvas->set_zoom(1.0);
    const auto* title = layer_named(std::as_const(document()), name);
    CHECK(title != nullptr);
    id = title->id();
  }

  [[nodiscard]] patchy::Document& document() { return MainWindowTestAccess::document(window); }
  [[nodiscard]] const patchy::Layer& layer() { return *std::as_const(document()).find_layer(id); }
  [[nodiscard]] QString runs() { return QString::fromStdString(layer().metadata().at(patchy::kLayerMetadataTextRuns)); }
  [[nodiscard]] static QRect ink_of(const patchy::Layer& layer) {
    return ink_rect(image_of(layer.pixels()), is_ink).translated(layer.bounds().x, layer.bounds().y);
  }
  [[nodiscard]] QRect ink() { return ink_of(layer()); }

  void set_runs(const Story& story) {
    document().find_layer(id)->metadata()[patchy::kLayerMetadataTextRuns] = runs_text(story).toStdString();
    rerender();
  }
  // The sizes alone, the way a script gives them to a layer that is there already.
  void set_sizes(const Story& story) {
    QStringList runs;
    int start = 0;
    for (const auto& run : story.runs) {
      runs << QStringLiteral("{text: '%1', size: %2}")
                  .arg(story.text.mid(start, run.length).replace(QLatin1Char('\n'), QStringLiteral("\\n")))
                  .arg(run.size);
      start += run.length;
    }
    document().set_active_layer(id);
    CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.setTextRuns([%1]);").arg(runs.join(QLatin1Char(',')))));
    settle();
  }
  void rerender() {
    document().set_active_layer(id);
    CHECK(run_script(window, QStringLiteral("app.activeDocument.activeLayer.rerenderText();")));
    settle();
  }
  void settle() {
    QApplication::processEvents();
    CHECK(process_events_until([this] { return canvas->render_settled(); }, 20000));
    QApplication::processEvents();
  }

  [[nodiscard]] QTextEdit* editor() const { return canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")); }
  QTextEdit* open() {
    require_action(window, "toolTypeAction")->trigger();
    MainWindowTestAccess::edit_text_layer(window, id);
    settle();
    (void)wait_for_text_editor_settled(*canvas, 3000);
    settle();
    CHECK(editor() != nullptr);
    return editor();
  }
  [[nodiscard]] QRect preview() {
    (void)wait_for_text_editor_settled(*canvas, 3000);
    settle();
    const auto value = editor()->property("patchy.textPreviewLayerId");
    const auto* shown =
        value.isValid() ? std::as_const(document()).find_layer(static_cast<patchy::LayerId>(value.toULongLong())) : nullptr;
    CHECK(shown != nullptr);
    return shown == nullptr ? QRect() : ink_of(*shown);
  }
  void commit() {
    require_action_by_text(window, QStringLiteral("Move"))->trigger();
    QApplication::processEvents();
    CHECK(editor() == nullptr);
    settle();
  }

  void save_and_reopen(const std::string& name) {
    const auto path = QDir::current().absoluteFilePath(
        QStringLiteral("test-artifacts/vertical-photoshop-%1.psd").arg(QString::fromStdString(name)));
    QDir().mkpath(QStringLiteral("test-artifacts"));
    const auto layer_name = layer().name();
    CHECK(run_script(window, QStringLiteral("app.activeDocument.saveAs('%1'); app.open('%1');").arg(path)));
    find_layer(layer_name.c_str());
    settle();
  }

  // Photoshop's anchor of the layer in the PSD Patchy writes.
  [[nodiscard]] QPointF saved_anchor() {
    const auto reopened = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(document()));
    const auto* saved = layer_named(reopened, layer().name().c_str());
    CHECK(saved != nullptr);
    const auto transform =
        saved == nullptr ? std::nullopt
                         : patchy::parse_layer_affine_transform(saved->metadata().at(patchy::kLayerMetadataPsdTextTransform));
    CHECK(transform.has_value());
    return transform.has_value() ? QPointF((*transform)[4], (*transform)[5]) : QPointF();
  }
};

void check_ink(const QRect& actual, const QRect& wanted, const std::string& what) {
  if (actual != wanted) {
    std::cout << "  " << what << ": " << text_of(actual) << ", expected " << text_of(wanted) << '\n';
  }
  CHECK(actual == wanted);
}

// The same letters while editing, applied, undone, saved and opened again. `anchor`: what Photoshop
// places the text by, which none of it moves; `off_across`: how far the whole pixels of the raster may put
// it off when automatic leading sets the columns between two.
void check_every_way(Page& page, const std::string& name, std::optional<QPointF> anchor, double off_across = 0.0) {
  const auto ink = page.ink();
  const auto runs = page.runs();
  CHECK(!ink.isEmpty());
  const auto check_anchor = [&](const char* when) {
    if (anchor.has_value()) {
      const auto saved = page.saved_anchor();
      const bool there = std::abs(saved.x() - anchor->x()) <= off_across && saved.y() == anchor->y();
      if (!there) {
        std::cout << "  " << name << ' ' << when << ": anchor " << saved.x() << ',' << saved.y() << ", expected "
                  << anchor->x() << ',' << anchor->y() << '\n';
      }
      CHECK(there);
    }
  };
  check_anchor("drawn");
  for (const bool reopened : {false, true}) {
    const auto when = name + (reopened ? " reopened" : "");
    if (reopened) {
      page.save_and_reopen(name);
      check_ink(page.ink(), ink, when);
      check_anchor("reopened");
    }
    if (page.open() == nullptr) {
      return;
    }
    check_ink(page.preview(), ink, when + " session");
    save_widget_artifact("vertical_photoshop_" + name + (reopened ? "_reopened" : ""), *page.canvas);
    page.commit();
    check_ink(page.ink(), ink, when + " applied");
    auto* editor = page.open();
    if (editor == nullptr) {
      return;
    }
    editor->moveCursor(QTextCursor::End);
    editor->insertPlainText(QStringLiteral("i"));
    const auto typed = page.preview();
    CHECK(typed.right() == ink.right() && typed.top() == ink.top());
    page.commit();
    check_ink(page.ink(), typed, when + " typed");
    check_anchor("typed");
    MainWindowTestAccess::undo(page.window);
    page.settle();
    check_ink(page.ink(), ink, when + " undone");
    page.rerender();
    check_ink(page.ink(), ink, when + " drawn again");
    check_anchor("drawn again");
    CHECK(page.runs() == runs || reopened);
  }
}

void ui_vertical_scales_session_undo_and_psd() {
  const Story upright{QStringLiteral("HA\nHi"), {{1, 60, 1.5, 0.8}, {2, 60}, {0, 60, 0.6, 1.4}}};
  const Story lying{QStringLiteral("HA\nHi"), {{1, 60, 1.5, 0.8, true}, {2, 60}, {0, 60, 0.6, 1.4, true}}};
  const Story mixed{kEast + QStringLiteral("H") + kEast, {{0, 60, 1.4, 0.7, true, 0.0, kJapanese}}};
  for (const auto& [name, story] : {std::pair{"upright", upright}, std::pair{"on-its-side", lying}, std::pair{"japanese", mixed}}) {
    {
      Page page(story);
      check_every_way(page, std::string("scales-") + name, QPointF(300.0, 90.0));
    }
    Page page(story, Frame{300, 400, {}});
    check_every_way(page, std::string("scales-box-") + name, std::nullopt);
  }
}

// Standing letters and lying ones, vertical text and horizontal: the panel's two values stay with the
// letters, and so does what they stretch.
void ui_vertical_scales_stay_when_text_is_turned() {
  const Story story{QStringLiteral("HH"), {{0, 60, 2.0, 1.0}}};
  Page page(story);
  const auto fields = [&page] { return page.runs().split(QLatin1Char('\n')).at(1).split(QLatin1Char('\t')).mid(9, 2); };
  const auto scales = fields();
  CHECK(scales == QStringList({QStringLiteral("2"), QStringLiteral("1")}));
  const auto standing = page.ink();
  const auto letter = drawn(story, kPoint, 0);
  CHECK(run_script(page.window, QStringLiteral("app.activeDocument.activeLayer.textOrientation = 'horizontal';")));
  page.settle();
  const auto flat = page.ink();
  // Two wide letters beside each other, as high as one.
  CHECK(fields() == scales);
  check_near(flat.height(), letter.height(), 2.0, "horizontal, high");
  CHECK(flat.width() > 2.0 * letter.width());
  CHECK(run_script(page.window, QStringLiteral("app.activeDocument.activeLayer.textOrientation = 'vertical';")));
  page.settle();
  CHECK(fields() == scales);
  CHECK(page.ink().size() == standing.size());
  page.set_runs(Story{QStringLiteral("HH"), {{0, 60, 2.0, 1.0, true}}});
  CHECK(fields() == scales);
  check_near(page.ink().width(), kSans.cap * 60.0 * 2.0, 2.0, "on its side, across");
  page.set_runs(story);
  CHECK(page.ink().size() == standing.size());  // the turn to horizontal and back moved the whole text
}

// photoshop-text-vertical-scales.psd, saved by Photoshop 2027: the Character panel's values, the pixels
// Photoshop drew, and the same letters once Patchy draws them. patchy-text-vertical-scales-older.psd is
// that file as an earlier Patchy read, drew and saved it, stretched the other way: it keeps that look.
void vertical_scales_of_a_file_read_and_draw(bool older) {
  struct Case {
    const char* layer;
    const char* face;
    std::vector<std::array<double, 2>> scales;  // horizontal, vertical, per run
  };
  patchy::test::register_test_fonts(patchy::test::TestFontRole::JapaneseGothic);
  Page page(patchy::ui::to_qstring(patchy::test::committed_psd_fixture_path(
      older ? "patchy-text-vertical-scales-older.psd" : "photoshop-text-vertical-scales.psd")));
  const std::vector<Case> photoshops = {{"upright wide", "Arial", {{2.0, 1.0}}},
                                        {"on its side wide", "Arial", {{2.0, 1.0}}},
                                        {"mixed letters", "MS Gothic", {{1.5, 0.8}}},
                                        {"runs", "Arial", {{0.5, 1.0}, {1.0, 1.5}, {1.0, 1.0}}}};
  const std::vector<Case> olders = {{"upright wide", "Arial", {{1.0, 2.0}}},
                                    {"on its side wide", "Arial", {{1.0, 2.0}}},
                                    {"mixed letters", "MS Gothic", {{0.8, 1.5}}},
                                    {"runs", "Arial", {{1.0, 0.5}, {1.5, 1.0}, {1.0, 1.0}}}};
  for (const auto& test : older ? olders : photoshops) {
    page.find_layer(test.layer);
    const auto read = [&] {
      std::vector<std::array<double, 2>> scales;
      for (const auto& line : page.runs().split(QLatin1Char('\n')).mid(1)) {
        const auto fields = line.split(QLatin1Char('\t'));
        scales.push_back(fields.size() > 10 ? std::array<double, 2>{fields[9].toDouble(), fields[10].toDouble()}
                                            : std::array<double, 2>{1.0, 1.0});
      }
      return scales;
    };
    const auto check_scales = [&](const char* when) {
      const auto scales = read();
      bool same = scales.size() == test.scales.size();
      for (std::size_t index = 0; same && index < scales.size(); ++index) {
        same = std::abs(scales[index][0] - test.scales[index][0]) < 0.001 && std::abs(scales[index][1] - test.scales[index][1]) < 0.001;
      }
      if (!same) {
        std::cout << "  " << test.layer << ' ' << when << ":";
        for (const auto& scale : scales) {
          std::cout << ' ' << scale[0] << " x " << scale[1];
        }
        std::cout << '\n';
      }
      CHECK(same);
    };
    check_scales("opened");
    const auto of_file = page.ink();
    if (!QFontDatabase::hasFamily(QString::fromLatin1(test.face))) {
      std::cout << "  note: " << test.face << " is not installed, \"" << test.layer << "\" was not drawn\n";
      continue;
    }
    const auto file_anchor = page.saved_anchor();
    page.rerender();
    const auto check_drawn = [&](const char* when) {
      if (!older) {  // the column stays on its pixel, the letters within one of theirs
        const auto anchor = page.saved_anchor();
        check_near(anchor.x(), file_anchor.x(), 0.5, std::string(test.layer) + ' ' + when + ", anchor across");
        check_near(anchor.y(), file_anchor.y(), 1.5, std::string(test.layer) + ' ' + when + ", anchor down");
      }
      const auto ink = page.ink();
      const bool same = std::abs(ink.left() - of_file.left()) <= 2 && std::abs(ink.top() - of_file.top()) <= 2 &&
                        std::abs(ink.right() - of_file.right()) <= 2 && std::abs(ink.bottom() - of_file.bottom()) <= 2;
      if (!same) {
        std::cout << "  " << test.layer << ' ' << when << ": " << text_of(ink) << ", the file " << text_of(of_file) << '\n';
      }
      CHECK(same);
    };
    check_drawn("drawn");
    page.save_and_reopen(older ? "scales-older-file" : "scales-file");
    check_scales("saved by Patchy");
    page.rerender();
    check_drawn("saved by Patchy and drawn");
  }
}

void ui_vertical_photoshop_scales_read_and_draw() {
  vertical_scales_of_a_file_read_and_draw(false);
}

void ui_vertical_scales_of_an_older_file_keep_their_look() {
  vertical_scales_of_a_file_read_and_draw(true);
}

// Point text whose letters have other sizes than the layer: Photoshop's anchor in the saved file is where
// the column stands, first and later, and a layer that does not need the renderer's measure has none.
void ui_vertical_point_text_with_mixed_sizes_keeps_its_anchor() {
  struct Case {
    const char* name;
    Story story;
  };
  for (const auto& test : {Case{"large-first-letter", {QStringLiteral("Mix\ned"), {{1, 96}, {0, 40}}}},
                           Case{"small-first-letter", {QStringLiteral("Mix\ned"), {{1, 24}, {0, 60}}}},
                           Case{"large-later-letter", {QStringLiteral("Mix\ned"), {{2, 40}, {1, 90}, {0, 40}}}}}) {
    Page page(Story{test.story.text, {{0, test.story.runs.back().size}}});
    page.set_sizes(test.story);
    check_every_way(page, test.name, QPointF(300.0, 90.0), 1.0);
  }
  // Text of the layer's own size records nothing.
  const auto own_size = [] {
    Page page(Story{QStringLiteral("Mix\ned"), {{0, 60}}});
    return std::stod(page.layer().metadata().at(patchy::kLayerMetadataTextSize));
  }();
  Page page(Story{QStringLiteral("Mix\ned"), {{0, own_size}}});
  CHECK(!page.layer().metadata().contains(patchy::kLayerMetadataTextVerticalAnchor));
  check_near(page.saved_anchor().x(), 300.0, 1.0, "text of the own size, across");
  check_near(page.saved_anchor().y(), 90.0, 0.5, "text of the own size, down");
  if (page.open() != nullptr) {
    page.commit();
    CHECK(!page.layer().metadata().contains(patchy::kLayerMetadataTextVerticalAnchor));
  }
  // A script's layer keeps the size of the options bar as its own, whatever size its letters get.
  MainWindow window;
  show_window(window);
  CHECK(run_script(window, QStringLiteral(R"JS(
    var d = app.newDocument(400, 400);
    var t = d.addTextLayer('Dug\nScg', {font: 'Carlito', size: 60, x: 250, y: 40, orientation: 'vertical'});
    t.name = 'Title';
  )JS")));
  const auto* title = layer_named(std::as_const(MainWindowTestAccess::document(window)), "Title");
  CHECK(title != nullptr);
  if (title != nullptr) {
    const auto stored = title->metadata().find(patchy::kLayerMetadataTextVerticalAnchor);
    CHECK(stored != title->metadata().end());
    if (stored != title->metadata().end()) {
      const auto offset = QString::fromStdString(stored->second).split(QLatin1Char(' '));
      CHECK(offset.size() == 2);
      check_near(title->bounds().x + offset.value(0).toDouble(), 250.0, 0.01, "a script's layer, across");
      check_near(title->bounds().y + offset.value(1).toDouble(), 40.0, 0.01, "a script's layer, down");
    }
  }
}

// The Type tool's own signs of text that does not fit, and the letters again once the box has grown.
void ui_vertical_box_hidden_column_session_marker_and_growth() {
  const Story story{QStringLiteral("ONE\nTWO\nSIX"), {{0, 40}}};
  Page page(story, Frame{120, 200, {}});
  const auto two_columns = page.ink();
  CHECK(two_columns.left() > 120 + 20);
  check_every_way(page, "hidden-column", std::nullopt);
  page.set_runs(story);
  auto* editor = page.open();
  if (editor == nullptr) {
    return;
  }
  const auto marker = [&page] {
    const auto* handle = page.canvas->findChild<QWidget*>(QStringLiteral("textBoxResizeHandleBottomRight"), Qt::FindDirectChildrenOnly);
    CHECK(handle != nullptr);
    return handle != nullptr && handle->property("patchy.textOverflowMarker").toBool() && !handle->toolTip().isEmpty();
  };
  CHECK(editor->toPlainText() == story.text);
  CHECK(editor->property("patchy.textHiddenLines").toBool() && marker());
  save_widget_artifact("vertical_photoshop_hidden_marker", *page.canvas);
  // The left side out by 60 px: the story shows whole.
  auto* left = page.canvas->findChild<QWidget*>(QStringLiteral("textBoxResizeHandleLeft"), Qt::FindDirectChildrenOnly);
  if (left == nullptr) {
    left = page.canvas->findChild<QWidget*>(QStringLiteral("textBoxResizeHandleBottomLeft"), Qt::FindDirectChildrenOnly);
  }
  CHECK(left != nullptr);
  if (left == nullptr) {
    return;
  }
  const auto grip = left->geometry().center();
  drag(*page.canvas, grip, grip - QPoint(60, 0));
  const auto grown = page.preview();
  CHECK(!page.editor()->property("patchy.textHiddenLines").toBool() && !marker());
  CHECK(grown.right() == two_columns.right() && grown.left() < two_columns.left() - 30);
  save_widget_artifact("vertical_photoshop_hidden_grown", *page.canvas);
  page.commit();
  check_ink(page.ink(), grown, "grown box");
}

}  // namespace

std::vector<patchy::test::TestCase> text_vertical_photoshop_tests() {
  return {
      {"ui_vertical_scales_stretch_across_and_along_the_column", ui_vertical_scales_stretch_across_and_along_the_column},
      {"ui_vertical_letters_on_their_side_centre_by_the_cap_height",
       ui_vertical_letters_on_their_side_centre_by_the_cap_height},
      {"ui_vertical_box_first_column_stands_where_photoshop_puts_it",
       ui_vertical_box_first_column_stands_where_photoshop_puts_it},
      {"ui_vertical_columns_follow_the_leading_of_the_column_before",
       ui_vertical_columns_follow_the_leading_of_the_column_before},
      {"ui_vertical_box_hides_a_column_that_does_not_fit", ui_vertical_box_hides_a_column_that_does_not_fit},
      {"ui_vertical_area_splits_a_word_longer_than_its_columns", ui_vertical_area_splits_a_word_longer_than_its_columns},
      {"ui_vertical_box_wraps_whole_words", ui_vertical_box_wraps_whole_words},
      {"ui_vertical_scales_session_undo_and_psd", ui_vertical_scales_session_undo_and_psd},
      {"ui_vertical_scales_stay_when_text_is_turned", ui_vertical_scales_stay_when_text_is_turned},
      {"ui_vertical_photoshop_scales_read_and_draw", ui_vertical_photoshop_scales_read_and_draw},
      {"ui_vertical_scales_of_an_older_file_keep_their_look", ui_vertical_scales_of_an_older_file_keep_their_look},
      {"ui_vertical_point_text_with_mixed_sizes_keeps_its_anchor", ui_vertical_point_text_with_mixed_sizes_keeps_its_anchor},
      {"ui_vertical_box_hidden_column_session_marker_and_growth", ui_vertical_box_hidden_column_session_marker_and_growth},
  };
}
