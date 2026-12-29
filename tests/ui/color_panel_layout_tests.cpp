// The Color panel's parts (GitHub issues 870 and 872): the settings menu, how the saved view of an
// earlier version opens, every combination of slider sets, cube or wheel, position, orientation,
// fields and swatches at narrow and wide columns and short and tall sections, vertical sliders, and
// the section's heights. The five quick layouts' own tests are in color_dock_panel_tests.cpp.

#include "core/document.hpp"
#include "ui/app_settings.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/color_dock_panel.hpp"
#include "ui/color_field_widgets.hpp"
#include "ui/color_panel_layout.hpp"
#include "ui/hdr_color_controls.hpp"
#include "ui/localization.hpp"
#include "ui/main_window.hpp"
#include "ui/panel_column.hpp"
#include "ui/spin_box_edit_field_fix.hpp"
#include "ui/theme_file.hpp"
#include "ui/theme_manager.hpp"
#include "ui/tool_palette_footer.hpp"
#include "ui/ui_text_size.hpp"

#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QScopeGuard>
#include <QSpinBox>
#include <QSplitter>
#include <QStringList>
#include <QToolButton>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "scripting_test_support.hpp"
#include "spin_button_checks.hpp"
#include "test_harness.hpp"
#include "ui_test_access.hpp"
#include "ui_test_groups.hpp"
#include "ui_test_support.hpp"

namespace {

using namespace patchy::test::ui;
using namespace patchy::test::ui::scripting_support;
using patchy::ui::ColorDockPanel;
using patchy::ui::ColorPanelControl;
using patchy::ui::ColorPanelGeometry;
using patchy::ui::ColorPanelMetrics;
using patchy::ui::ColorPanelOrientation;
using patchy::ui::ColorPanelParts;
using patchy::ui::ColorPanelPosition;
using patchy::ui::ColorPanelRow;
using patchy::ui::MainWindowTestAccess;
using Channel = ColorDockPanel::Channel;
using View = ColorDockPanel::View;

const QString kColorPanel = QStringLiteral("colorDock");
constexpr std::array<View, 5> kEveryView = {View::HueCube, View::RgbSliders, View::HsbSliders, View::CmykSliders,
                                            View::Wheel};
constexpr std::array<const char*, 10> kChannelNames = {"Red",        "Green", "Blue",    "Hue",    "Saturation",
                                                       "Brightness", "Cyan",  "Magenta", "Yellow", "Black"};

// A window with the Color panel open, on its default settings unless some were written first.
struct PanelWindow {
  // `at_first_show`: that tall already when the panels first show, as a restored window is.
  explicit PanelWindow(int height = 1100, bool at_first_show = false) {
    MainWindowTestAccess::set_available_window_height(window, height + 100);
    if (at_first_show) {
      window.resize(1500, height);
      window.show();
      QApplication::processEvents();
      MainWindowTestAccess::create_default_document(window);
      QApplication::processEvents();
    } else {
      show_window(window);
      window.resize(1500, height);
    }
    MainWindowTestAccess::show_panel(window, kColorPanel);
    QApplication::processEvents();
    QApplication::processEvents();
    panel = window.findChild<ColorDockPanel*>(QStringLiteral("colorPanel"));
    column = MainWindowTestAccess::panel_column(window);
    CHECK(panel != nullptr && column != nullptr);
    section = column->section_widget(kColorPanel);
  }

  void settle() {
    for (int pass = 0; pass < 4; ++pass) {
      QApplication::processEvents();
    }
    // The section fills its slot: no empty band under it.
    CHECK(column->splitter()->sizes()[column->splitter()->indexOf(section)] == section->height());
  }
  void show(const ColorPanelParts& parts) {
    panel->set_parts(parts);
    settle();
    CHECK(panel->parts() == parts);
  }
  void set_width(int width) {
    MainWindowTestAccess::set_right_dock_stack_width(window, width);
    settle();
    CHECK(column->width() == width);
  }
  // The divider under the panel dragged so its section is `height` tall.
  void drag_to(int height) {
    auto* splitter = column->splitter();
    height = std::min(height, section->maximumHeight());  // where a real drag stops
    const int index = splitter->indexOf(section);
    auto sizes = splitter->sizes();
    CHECK(index >= 0 && index + 1 < sizes.size());
    sizes[index + 1] += sizes[index] - height;
    sizes[index] = height;
    splitter->setSizes(sizes);
    settle();
  }
  [[nodiscard]] QAction* action(const char* name) const {
    auto* found = panel->findChild<QAction*>(QString::fromLatin1(name));
    CHECK(found != nullptr);
    return found;
  }
  void pick(const char* name) {
    CHECK(action(name)->isEnabled());
    action(name)->trigger();
    settle();
  }

  patchy::ui::MainWindow window;
  ColorDockPanel* panel{nullptr};
  patchy::ui::PanelColumn* column{nullptr};
  QWidget* section{nullptr};
};

ColorPanelParts make_parts(std::array<bool, 3> sliders, ColorPanelControl control, ColorPanelPosition position,
                           bool fields = true, bool swatches = true,
                           ColorPanelOrientation orientation = ColorPanelOrientation::Horizontal) {
  ColorPanelParts parts;
  parts.sliders = sliders;
  parts.control = control;
  parts.set_position(position);
  parts.fields = fields;
  parts.swatches = swatches;
  parts.orientation = orientation;
  return parts;
}

std::string describe(const ColorPanelParts& parts) {
  std::string text;
  const auto add = [&text](const char* word) { text += (text.empty() ? "" : " ") + std::string(word); };
  constexpr std::array<const char*, 3> sets = {"RGB", "HSV", "CMYK"};
  for (std::size_t set = 0; set < sets.size(); ++set) {
    if (parts.sliders[set]) {
      add(sets[set]);
    }
  }
  if (parts.slider_sets() > 0 && parts.orientation == ColorPanelOrientation::Vertical) {
    add("vertical");
  }
  if (parts.control != ColorPanelControl::None) {
    add(parts.control == ColorPanelControl::Cube ? "cube" : "wheel");
    if (parts.has_rows()) {
      add(parts.position() == ColorPanelPosition::Above   ? "above"
          : parts.position() == ColorPanelPosition::Below ? "below"
                                                          : "beside");
    }
  }
  if (parts.fields) {
    add("fields");
  }
  if (parts.swatches) {
    add("swatches");
  }
  return text;
}

// Every distinct look, but for an empty panel.
std::vector<ColorPanelParts> every_combination(ColorPanelOrientation orientation) {
  std::vector<ColorPanelParts> all;
  for (int sets = 0; sets < 8; ++sets) {
    for (const auto control : {ColorPanelControl::None, ColorPanelControl::Cube, ColorPanelControl::Wheel}) {
      for (const auto position : {ColorPanelPosition::Above, ColorPanelPosition::Below, ColorPanelPosition::Beside}) {
        for (const bool fields : {true, false}) {
          for (const bool swatches : {true, false}) {
            const auto parts = make_parts({(sets & 1) != 0, (sets & 2) != 0, (sets & 4) != 0}, control, position, fields,
                                          swatches, orientation)
                                   .normalized();
            const bool other_test = orientation == ColorPanelOrientation::Vertical && sets == 0;
            if (parts.count() > 0 && !other_test && std::find(all.begin(), all.end(), parts) == all.end()) {
              all.push_back(parts);
            }
          }
        }
      }
    }
  }
  return all;
}

bool is_vertical(const ColorPanelParts& parts) {
  return parts.slider_sets() > 0 && parts.orientation == ColorPanelOrientation::Vertical;
}

// A vertical slider's box: `text` is whole in it beside the caret's pixel. Its line edit gives the
// text its whole width.
bool compact_number_fits(const QSpinBox& spin, const QString& text) {
  const auto* edit = spin.findChild<QLineEdit*>();
  return edit != nullptr && edit->width() >= edit->fontMetrics().horizontalAdvance(text) + 1 &&
         edit->height() >= edit->fontMetrics().height();
}

struct ShownPart {
  std::string name;
  QRect rect;
};

// What the panel shows, checked against `parts`: every part that is on is there and large enough,
// nothing else is, and nothing is cut or on top of anything else. Returns the problems.
QStringList layout_problems(const ColorDockPanel& panel, bool sizes_checked = true) {
  QStringList problems;
  const auto& parts = panel.parts();
  const auto* area = panel.findChild<QWidget*>(QStringLiteral("colorPanelParts"));
  const bool vertical = is_vertical(parts);
  std::vector<ShownPart> shown;
  const auto in_area = [area](const QWidget& widget) { return QRect(widget.mapTo(area, QPoint(0, 0)), widget.size()); };
  const auto expect = [&](const QWidget* widget, bool wanted) {
    const auto name = widget->objectName();
    if (widget->isVisibleTo(&panel) != wanted) {
      problems << name + (wanted ? QStringLiteral(" is missing") : QStringLiteral(" still shows"));
    } else if (wanted) {
      shown.push_back({name.toStdString(), in_area(*widget)});
    }
  };
  const auto check = [&problems](bool good, const QWidget* widget, const char* what) {
    if (!good) {
      problems << QStringLiteral("%1 (%2x%3) %4")
                      .arg(widget->objectName()).arg(widget->width()).arg(widget->height()).arg(QString::fromUtf8(what));
    }
  };
  const auto check_box = [&](const QSpinBox* spin) {
    if (!sizes_checked) {
      return;
    }
    if (spin->buttonSymbols() == QAbstractSpinBox::NoButtons) {
      check(spin->width() >= spin->sizeHint().width(), spin, "is narrower than its number");
    } else {
      // The panel gives a box with buttons what its numbers need: a style's size hint asks for more.
      for (const auto& problem : spin_number_fit_problems(*spin)) {
        check(false, spin, problem.toUtf8().constData());
      }
    }
    check(spin->height() >= spin->fontMetrics().height(), spin, "is lower than its number");
  };

  const bool cube = parts.control == ColorPanelControl::Cube;
  const bool wheel = parts.control == ColorPanelControl::Wheel;
  const auto* well = panel.findChild<QWidget*>(QStringLiteral("colorPanelWell"));
  if (well->isVisibleTo(&panel) != parts.swatches) {
    problems << QStringLiteral("the swatches do not follow their switch");
  }
  // In every layout (GitHub issue 872).
  if (parts.swatches && in_area(*well).topLeft() != QPoint(0, 0)) {
    problems << QStringLiteral("the swatches are not in the top left corner");
  }
  expect(panel.field(), cube);
  expect(panel.hue_strip(), cube);
  expect(panel.wheel(), wheel);
  if (cube) {
    check(panel.field()->width() >= 67 && panel.field()->height() >= 40, panel.field(), "is too small");
    check(panel.hue_strip()->height() == panel.field()->height(), panel.hue_strip(), "is not as tall as the field");
  }
  if (wheel) {
    check(panel.wheel()->width() == panel.wheel()->height(), panel.wheel(), "is not square");
    // The Wheel quick layout keeps the smallest wheel it always had.
    const int smallest = is_color_panel_wheel_view(parts) ? 64 : 96;
    check(!sizes_checked || panel.wheel()->width() >= smallest, panel.wheel(), "is too small");
  }
  expect(panel.hex_edit(), parts.fields);
  // R, G and B come with the hex field unless the RGB sliders have boxes; beside a control only
  // where they fit, but in rows of their own when there are no sliders.
  const bool optional_rgb = parts.control != ColorPanelControl::None && parts.position() == ColorPanelPosition::Beside &&
                            parts.slider_sets() > 0 && !parts.sliders[0];
  for (const auto channel : {Channel::Red, Channel::Green, Channel::Blue}) {
    const auto* spin = panel.cube_rgb_spin(channel);
    const bool wanted = parts.fields && !parts.sliders[0];
    if (!wanted || !optional_rgb || spin->isVisibleTo(&panel)) {
      expect(spin, wanted);
    }
    if (spin->isVisibleTo(&panel)) {
      check_box(spin);
    }
  }
  const bool plain = panel.wheel_channel_track(Channel::Red)->isVisibleTo(&panel) ||
                     panel.wheel_channel_track(Channel::Hue)->isVisibleTo(&panel) ||
                     panel.wheel_channel_track(Channel::Cyan)->isVisibleTo(&panel);
  if (vertical && !plain) {
    problems << QStringLiteral("the vertical sliders are not the plain ones");
  }
  for (std::size_t index = 0; index < kChannelNames.size(); ++index) {
    const auto channel = static_cast<Channel>(index);
    const bool on = parts.sliders[index < 3 ? 0 : (index < 6 ? 1 : 2)];
    for (const bool plain_row : {false, true}) {
      const bool wanted = on && plain_row == plain;
      const auto* track = plain_row ? panel.wheel_channel_track(channel) : panel.channel_track(channel);
      const auto* spin = !plain_row ? panel.channel_spin(channel)
                         : vertical ? panel.vertical_channel_spin(channel)
                                    : panel.wheel_channel_spin(channel);
      const auto* label = panel.findChild<QLabel*>(QString::fromLatin1(plain_row ? "colorPanelWheel%1Label" : "colorPanel%1Label")
                                                       .arg(QLatin1String(kChannelNames[index])));
      expect(track, wanted);
      expect(spin, wanted);
      expect(label, wanted);
      if (plain_row) {
        expect(vertical ? panel.wheel_channel_spin(channel) : panel.vertical_channel_spin(channel), false);
      }
      if (!wanted) {
        continue;
      }
      check(label->width() >= label->sizeHint().width(), label, "is cut");
      if (vertical) {
        check(track->height() >= 28 && track->width() >= 20, track, "is too small to drag");
        check(compact_number_fits(*spin, QString::number(spin->maximum())), spin, "is too small for its number");
        check(label->geometry().bottom() < track->y() && track->geometry().bottom() < spin->y() &&
                  track->x() == spin->x() && track->width() == spin->width() && label->width() == spin->width(),
              track, "does not fill its column between its letter and its number");
      } else {
        check_box(spin);
        check(track->width() >= 48 && track->height() >= 10, track, "is too small to drag");
      }
    }
  }
  for (std::size_t i = 0; i < shown.size(); ++i) {
    if (!area->rect().contains(shown[i].rect) || shown[i].rect.isEmpty()) {
      problems << QStringLiteral("%1 ends outside").arg(QString::fromStdString(shown[i].name));
    }
    for (std::size_t j = i + 1; j < shown.size(); ++j) {
      if (shown[i].rect.intersects(shown[j].rect)) {
        problems << QStringLiteral("%1 runs into %2")
                        .arg(QString::fromStdString(shown[i].name), QString::fromStdString(shown[j].name));
      }
    }
    if (parts.swatches && shown[i].name != "colorPanelWheel" && shown[i].rect.intersects(in_area(*well))) {
      problems << QStringLiteral("%1 runs into the swatches").arg(QString::fromStdString(shown[i].name));
    }
  }
  if (parts.swatches && !area->rect().contains(in_area(*well))) {
    problems << QStringLiteral("the swatches end outside");
  }
  if (parts.swatches && wheel) {
    // The swatches may be in the corner of the wheel's square, clear of its ring.
    const auto square = in_area(*panel.wheel());
    const auto pair = in_area(*well);
    const double radius = square.width() / 2.0;
    const double dx = std::max({pair.left() - (square.left() + radius), square.left() + radius - (pair.right() + 1), 0.0});
    const double dy = std::max({pair.top() - (square.top() + radius), square.top() + radius - (pair.bottom() + 1), 0.0});
    if (std::hypot(dx, dy) < radius + 3.0) {
      problems << QStringLiteral("the swatches are on the wheel's ring");
    }
  }
  return problems;
}

// Where the panel's parts are, read back from its widgets.
ColorPanelGeometry shown_geometry(const ColorDockPanel& panel) {
  ColorPanelGeometry g;
  const auto* area = panel.findChild<QWidget*>(QStringLiteral("colorPanelParts"));
  const auto at = [&](const QWidget* widget) {
    return widget != nullptr && widget->isVisibleTo(&panel) ? QRect(widget->mapTo(area, QPoint(0, 0)), widget->size()) : QRect();
  };
  const auto label = [&panel](const QString& name) { return panel.findChild<QLabel*>(name); };
  g.well = at(panel.findChild<QWidget*>(QStringLiteral("colorPanelWell")));
  g.field = at(panel.field());
  g.hue_strip = at(panel.hue_strip());
  g.wheel = at(panel.wheel());
  g.hex_label = at(label(QStringLiteral("colorPanelHexLabel")));
  g.hex_field = at(panel.hex_edit());
  g.vertical = is_vertical(panel.parts());
  for (int index = 0; index < static_cast<int>(kChannelNames.size()); ++index) {
    const auto channel = static_cast<Channel>(index);
    const auto slot = static_cast<std::size_t>(index);
    const auto name = QString::fromLatin1(kChannelNames[slot]);
    if (index < 3) {
      g.rgb_labels[slot] = at(label(QStringLiteral("colorPanelCube%1Label").arg(name)));
      g.rgb_boxes[slot] = at(panel.cube_rgb_spin(channel));
    }
    const auto* track = panel.wheel_channel_track(channel);
    const bool plain = track->isVisibleTo(&panel);
    g.rows[slot].track = at(plain ? track : panel.channel_track(channel));
    g.rows[slot].label = at(label((plain ? QStringLiteral("colorPanelWheel%1Label") : QStringLiteral("colorPanel%1Label")).arg(name)));
    g.rows[slot].box = at(!plain        ? panel.channel_spin(channel)
                          : g.vertical ? panel.vertical_channel_spin(channel)
                                       : panel.wheel_channel_spin(channel));
  }
  return g;
}

// Vertical sliders (Seth, December 23, 2026: columns stretched to fill the panel looked bad, and
// before that the sliders were not centered under the ring): no column over `widest_column`, and the
// block of sliders and fields centered on the cube or wheel over or under it, or without one in the room
// right of the swatches (GitHub issue 872); only where that has no room, against the panel's edge or the
// swatches. Beside a wheel the two stand centered as one group. `block` is every part of the rows together.
void check_vertical_block(QStringList& problems, const ColorPanelGeometry& g, const std::vector<ColorPanelRow>& sliders,
                          const QRect& block, const QRect& control, QSize area, int widest_column) {
  const auto check = [&problems](bool good, const char* what) {
    if (!good) {
      problems << QLatin1String(what);
    }
  };
  // Twice the middle of a rectangle, in whole pixels.
  const auto middle = [](const QRect& rect) { return 2 * rect.x() + rect.width(); };
  const int swatches = g.well.isNull() ? 0 : 50;
  if (!control.isNull() && block.left() > control.right()) {
    check(block.left() == control.right() + 9, "the sliders left the cube or wheel");
    check(block.top() == 0 && block.bottom() == area.height() - 1, "the sliders are not as high as the area");
    const int margin = area.width() - 1 - block.right();
    if (g.wheel.isNull()) {
      check(margin == 0, "the cube and the sliders do not reach the right edge");
    } else {
      check(std::abs(g.wheel.left() - margin) <= 1 || (swatches > 0 && g.wheel.left() > margin),
            "the wheel and the sliders are not centered together");
    }
  } else {
    // At the panel's top the block has the swatches at its left.
    const int from = control.isNull() || block.top() < control.top() ? swatches : 0;
    const int axis = control.isNull() ? from + area.width() : middle(control);
    if (std::min(axis - 2 * from, 2 * area.width() - axis) >= block.width()) {
      check(std::abs(middle(block) - axis) <= 1, "the sliders and fields are not centered on the cube, the wheel or their room");
    } else {
      check(middle(block) > axis ? block.left() == from : block.right() == area.width() - 1,
            "the sliders and fields are further off center than they need");
    }
    const int room = area.width() - (g.wheel.isNull() ? swatches : from);
    check(sliders.front().track.width() >= widest_column || block.width() >= room, "the sliders are narrower than they need");
  }
  // Every line of sliders shares the block's middle; the fields' line is exactly as wide as the
  // block, or their column stands right of the one line, level with its letters and its numbers.
  const bool side = !g.hex_field.isNull() && g.hex_field.left() > sliders.back().track.right();
  const int sliders_right = side ? g.hex_label.left() - 13 : block.right();
  const QRect lines(QPoint(block.left(), 0), QPoint(sliders_right, 0));
  QRect line;
  bool full_line = false;
  int line_gap = 0;
  for (std::size_t index = 0; index < sliders.size(); ++index) {
    const auto& row = sliders[index];
    check(row.track.width() <= widest_column, "a slider is wider than its column may be");
    const bool first = index == 0 || sliders[index - 1].track.right() > row.track.left();
    if (first) {
      line = row.track;
      line_gap = 0;
    } else {
      const auto& before = sliders[index - 1];
      const int gap = row.track.left() - before.track.right() - 1;
      line_gap = line_gap == 0 ? gap : line_gap;
      check(gap >= 2 && gap <= 10 && (line_gap != 6 || gap == 6 || gap == 10), "the sliders stand unevenly");
      check(row.label.top() == before.label.top() && row.track.height() == before.track.height() &&
                row.box.top() == before.box.top() && std::abs(row.track.width() - before.track.width()) <= 1,
            "the sliders of a line are not level");
      line |= row.track;
    }
    if (index + 1 == sliders.size() || sliders[index + 1].track.left() < row.track.right()) {
      check(std::abs(middle(line) - middle(lines)) <= 1, "a line of sliders is off the block's middle");
      full_line = full_line || line.width() == lines.width();
    }
  }
  // R, G and B on the hex line may need more than the sliders do.
  check(full_line || !g.rgb_boxes[0].isNull(), "the sliders are not as wide as their block");
  if (side) {
    check(full_line, "the sliders are not 12 px from the fields");
    check(g.hex_field.top() == sliders[0].label.top(), "the hex field is not level with the sliders' tops");
    check(g.rgb_boxes[2].bottom() == sliders[0].box.bottom(), "the B field is not level with the numbers");
    int before = g.hex_field.bottom();
    const int gap = g.rgb_boxes[0].top() - before;
    for (const auto& box : g.rgb_boxes) {
      check(std::abs(box.top() - before - gap) <= 1, "the fields' gaps differ");
      before = box.bottom();
    }
  } else if (!g.hex_field.isNull()) {
    check(g.hex_label.left() == block.left() && (g.rgb_boxes[2].isNull() ? g.hex_field : g.rgb_boxes[2]).right() == block.right(),
          "the fields are not as wide as the sliders");
  }
}

// How the parts are arranged (docs/right-docks-color-panel.md, "Layout"; Seth, December 23, 2026:
// nothing off-center, no fields hanging over the sliders). Rows: one left and one right edge for
// every part, the wheel over or under their middle, neighbors level at the top and the bottom, and,
// at the opening height, no empty width between the parts of a line. Vertical sliders:
// check_vertical_block. The Hue Cube and the Wheel quick layouts keep their own older geometry.
QStringList grid_problems(const ColorPanelGeometry& g, const ColorPanelParts& parts, QSize area, bool opening,
                          int widest_column = 28) {
  QStringList problems;
  const auto check = [&problems](bool good, const char* what) {
    if (!good) {
      problems << QLatin1String(what);
    }
  };
  const bool hue_cube_view = parts.normalized() == ColorDockPanel::parts_of_view(View::HueCube).normalized();
  if (hue_cube_view || is_color_panel_wheel_view(parts)) {
    return problems;
  }
  const int right = area.width() - 1;
  std::vector<QRect> rows;
  const auto add = [&rows](const QRect& rect) {
    if (!rect.isNull()) {
      rows.push_back(rect);
    }
  };
  add(g.hex_label);
  add(g.hex_field);
  std::for_each(g.rgb_labels.begin(), g.rgb_labels.end(), add);
  std::for_each(g.rgb_boxes.begin(), g.rgb_boxes.end(), add);
  std::vector<ColorPanelRow> sliders;
  for (const auto& row : g.rows) {
    if (!row.track.isNull()) {
      sliders.push_back(row);
      add(row.label);
      add(row.track);
      add(row.box);
    }
  }
  const QRect control = g.wheel | g.field | g.hue_strip;
  const int swatches = parts.swatches ? 50 : 0;
  check(g.well.isNull() || g.well.topLeft() == QPoint(0, 0), "the swatches are not in the top left corner");
  if (!g.field.isNull()) {
    // Under sliders the cube has nothing at its left; under the lower fields alone it still has the swatches.
    const bool under_sliders = !sliders.empty() && sliders.back().box.bottom() < g.field.top();
    check(g.field.left() == (under_sliders ? 0 : swatches), "the cube does not start at the left edge or the swatches' column");
    check(g.hue_strip.left() == g.field.right() + 9 && g.hue_strip.height() == g.field.height(), "the hue strip left the cube");
  }
  if (rows.empty()) {
    check(control.isNull() || !g.wheel.isNull() || control.right() == right, "the cube does not reach the right edge");
    return problems;
  }
  QRect block;
  for (const auto& rect : rows) {
    block |= rect;
  }
  const bool beside = !control.isNull() && block.left() > control.right();
  if (!control.isNull() && !beside) {
    const int gap = std::max(block.top() - control.bottom(), control.top() - block.bottom()) - 1;
    check(gap == (g.wheel.isNull() ? 6 : 8), "the rows are not right under or over the cube or wheel");
    check(g.field.isNull() || control.right() == right, "the cube does not reach the right edge");
  }
  if (g.vertical) {
    check_vertical_block(problems, g, sliders, block, control, area, widest_column);
  } else {
    check(block.right() == right, "the rows do not reach the right edge");
  }
  const bool over = !control.isNull() && !beside && block.bottom() < control.top();
  int left = control.isNull() || over ? swatches : 0;
  if (beside) {
    left = control.right() + 9;
    if (g.wheel.isNull()) {
      check(block.top() == 0 && block.bottom() == area.height() - 1, "the column is not level with the cube");
    } else if (!g.vertical) {
      check(std::abs(block.top() + block.bottom() - g.wheel.top() - g.wheel.bottom()) <= 1, "the rows are not level with the wheel's middle");
    }
  } else if (!g.wheel.isNull()) {
    // A panel under 200 px or so has no room for the swatches left of the smallest wheel in its middle.
    check(g.wheel.width() <= 96 || std::abs(g.wheel.left() + g.wheel.right() - right) <= 1, "the wheel is not in the panel's middle");
  }
  check(g.vertical || block.left() == left, "the rows do not start at the left edge");

  // The hex field and R, G and B: on one line, or one under the other.
  const bool rgb = !g.rgb_boxes[0].isNull();
  if (rgb && g.rgb_boxes[0].top() < g.hex_field.bottom()) {
    check(g.rgb_boxes[2].right() == block.right(), "the B field does not reach the right edge");
    for (const auto& box : g.rgb_boxes) {
      check(box.top() == g.hex_field.top() && box.bottom() == g.hex_field.bottom(), "the hex and RGB fields are not level");
    }
  } else if (rgb) {
    for (const auto& box : g.rgb_boxes) {
      check(box.left() == g.hex_field.left() && box.width() == g.hex_field.width() && box.height() == g.hex_field.height(),
            "the R, G and B fields do not line up under the hex field");
    }
  }
  if (!g.vertical) {
    for (const auto& row : sliders) {
      check(row.label.left() == block.left() && row.box.right() == block.right() && row.track.left() == sliders[0].track.left(),
            "the sliders do not line up");
      check(g.hex_field.isNull() || g.hex_field.left() == row.track.left(), "the hex field does not start where the tracks do");
    }
  }
  if (opening && !g.vertical) {
    // Along every line through a letter or a box, the widest gap is the one beside the fields' column.
    int widest = 0;
    for (const auto& through : rows) {
      const int y = through.center().y();
      std::vector<std::pair<int, int>> spans;
      for (const auto& rect : rows) {
        if (rect.top() - 4 <= y && y <= rect.bottom() + 4) {
          spans.emplace_back(rect.left(), rect.right());
        }
      }
      std::sort(spans.begin(), spans.end());
      int covered = block.left() - 1;
      for (const auto& [from, to] : spans) {
        widest = std::max(widest, from - covered - 1);
        covered = std::max(covered, to);
      }
      widest = std::max(widest, block.right() - covered);
    }
    // A track under its box has the letters' column beside it.
    const int letters = sliders.empty() ? 0 : sliders[0].track.left() - block.left();
    check(widest <= std::max(12, letters), "there is an empty strip beside the sliders or the fields");
  }
  return problems;
}

int print_problems(const QStringList& problems, const ColorDockPanel& panel, const std::string& where) {
  static int printed = 0;
  if (!problems.isEmpty() && ++printed <= 40) {
    std::printf("[INFO] %s, %s, panel %dx%d: %s\n", describe(panel.parts()).c_str(), where.c_str(), panel.width(),
                panel.height(), problems.join(QStringLiteral("; ")).toUtf8().constData());
  }
  return problems.isEmpty() ? 0 : 1;
}

// A saved view of an earlier version opens as it did, whatever the panel has gained, and takes no
// new key until the user changes something.
void ui_color_panel_saved_views_open_unchanged() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  for (const auto view : kEveryView) {
    {
      auto settings = patchy::ui::app_settings();
      settings.remove(QStringLiteral("colorPanel"));
      settings.setValue(QStringLiteral("colorPanel/view"), ColorDockPanel::view_token(view));
      settings.sync();
    }
    PanelWindow opened;
    auto& panel = *opened.panel;
    CHECK(panel.view() == view);
    CHECK(panel.parts() == ColorDockPanel::parts_of_view(view));
    CHECK(ColorDockPanel::view_of_parts(panel.parts()) == view);
    for (const auto other : kEveryView) {
      CHECK(panel.view_action(other)->isChecked() == (other == view));
    }
    CHECK(!patchy::ui::app_settings().contains(QStringLiteral("colorPanel/control")));
    CHECK(print_problems(layout_problems(panel), panel, "saved view") == 0);

    // The rows start where the swatches' column ends, with their old gaps, and the section keeps
    // its cap at every width.
    CHECK(opened.section->maximumHeight() == 280);
    const auto at = [&panel](const QWidget* widget) { return QRect(widget->mapTo(&panel, QPoint(0, 0)), widget->size()); };
    if (view == View::HueCube) {
      CHECK(opened.section->height() == 170);
      CHECK(at(panel.field()).topLeft() == QPoint(58, 8));
      CHECK(at(panel.hue_strip()).left() == at(panel.field()).right() + 9 && at(panel.hue_strip()).width() == 21);
      const auto blue = at(panel.cube_rgb_spin(Channel::Blue));
      CHECK(blue.top() == at(panel.field()).bottom() + 7 && blue.right() == at(panel.hue_strip()).right());
      CHECK(at(panel.cube_rgb_spin(Channel::Red)).left() > at(panel.hex_edit()).right());
    } else if (view == View::Wheel) {
      CHECK(at(panel.wheel()) == QRect(at(panel.wheel()).left(), 8, 156, 156));
      CHECK(at(panel.wheel()).left() >= 58 && at(panel.hex_edit()).left() > at(panel.wheel()).right());
      CHECK(!panel.cube_rgb_spin(Channel::Red)->isVisible());
    } else {
      const int first = view == View::RgbSliders ? 0 : (view == View::HsbSliders ? 3 : 6);
      const auto top = at(panel.channel_spin(static_cast<Channel>(first)));
      const auto next = at(panel.channel_spin(static_cast<Channel>(first + 1)));
      CHECK(top.top() == 8 && next.top() == top.bottom() + 5 && top.right() == panel.width() - 9);
      const auto track = at(panel.channel_track(static_cast<Channel>(first)));
      CHECK(track.height() == 14 && track.right() == top.left() - 7);
      std::printf("[INFO] Saved %s: section %d px, panel %d px, fitted %d px\n",
                  ColorDockPanel::view_token(view).toUtf8().constData(), opened.section->height(), panel.height(),
                  panel.fitted_height());
      CHECK(panel.height() == panel.fitted_height());
      CHECK(!panel.hex_edit()->isVisible());
    }
    for (const int width : {300, 480}) {
      opened.set_width(width);
      CHECK(opened.section->maximumHeight() == 280);
    }
  }
}

// Saved parts open at their own height at a window's first show, whose first layout passes run at
// another width, and fill their section.
void ui_color_panel_saved_parts_open_at_their_height() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  struct Case {
    const char* sliders;
    const char* orientation;
    const char* position;
    const char* others;
    int control;
  };
  for (const auto& saved : {Case{"", "horizontal", "above", "false", 206}, Case{"hsb", "horizontal", "below", "true", 206},
                            Case{"rgb,hsb,cmyk", "horizontal", "above", "true", 206},
                            Case{"hsb", "vertical", "beside", "true", 0}}) {
    {
      auto settings = patchy::ui::app_settings();
      settings.remove(QStringLiteral("colorPanel"));
      settings.setValue(QStringLiteral("colorPanel/view"), QStringLiteral("wheel"));
      settings.setValue(QStringLiteral("colorPanel/sliders"), QString::fromLatin1(saved.sliders));
      settings.setValue(QStringLiteral("colorPanel/sliderOrientation"), QString::fromLatin1(saved.orientation));
      settings.setValue(QStringLiteral("colorPanel/wheelPosition"), QString::fromLatin1(saved.position));
      settings.setValue(QStringLiteral("colorPanel/fields"), QString::fromLatin1(saved.others));
      settings.setValue(QStringLiteral("colorPanel/swatches"), QString::fromLatin1(saved.others));
      settings.sync();
    }
    PanelWindow opened(1400, true);
    opened.settle();
    std::printf("[INFO] First show, %s: section %d px, limit %d px, fitted %d px, wheel %d px\n",
                describe(opened.panel->parts()).c_str(), opened.section->height(), opened.section->maximumHeight(),
                opened.panel->fitted_height(), opened.panel->wheel()->width());
    CHECK(opened.panel->height() == opened.panel->fitted_height());
    CHECK(saved.control == 0 || opened.panel->wheel()->width() == saved.control);
    CHECK(print_problems(layout_problems(*opened.panel), *opened.panel, "first show") == 0);
  }
}

// The gear's menu: its entries, their checks, what is grayed out, and a quick layout putting an
// earlier look back whatever was on.
void ui_color_panel_settings_menu_states() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  auto& panel = *opened.panel;
  auto* menu = panel.settings_button()->menu();
  CHECK(menu != nullptr);
  const auto texts = [](const QMenu& of) {
    QStringList list;
    for (const auto* entry : of.actions()) {
      list << (entry->isSeparator() ? QStringLiteral("-") : entry->text());
    }
    return list;
  };
  CHECK(texts(*menu) == QStringList({"Quick Layouts", "-", "RGB Sliders", "HSV Sliders", "CMYK Sliders",
                                     "Slider Orientation", "-", "No Cube or Wheel", "Hue Cube", "Wheel",
                                     "Cube or Wheel Position", "-", "Hex and RGB Fields", "Color Swatches"}));
  auto* quick = menu->findChild<QMenu*>(QStringLiteral("colorPanelQuickLayoutsMenu"));
  auto* orientation = menu->findChild<QMenu*>(QStringLiteral("colorPanelSliderOrientationMenu"));
  auto* position = menu->findChild<QMenu*>(QStringLiteral("colorPanelControlPositionMenu"));
  CHECK(quick != nullptr && orientation != nullptr && position != nullptr);
  CHECK(texts(*quick) == QStringList({"Hue Cube", "RGB Sliders", "HSV Sliders", "CMYK Sliders", "Wheel"}));
  CHECK(texts(*orientation) == QStringList({"Horizontal", "Vertical"}));
  CHECK(texts(*position) == QStringList({"Above Sliders", "Beside Sliders", "Below Sliders"}));
  for (const auto* submenu : {menu, quick, orientation, position}) {
    for (const auto* entry : submenu->actions()) {
      CHECK(entry->isSeparator() || entry->menuRole() == QAction::NoRole);
    }
  }
  const auto checked = [&](const char* name) { return opened.action(name)->isChecked(); };
  const auto enabled = [&](const char* name) { return opened.action(name)->isEnabled(); };
  const auto quick_checked = [&] {
    return static_cast<int>(std::count_if(kEveryView.begin(), kEveryView.end(),
                                          [&](View view) { return panel.view_action(view)->isChecked(); }));
  };

  // The Hue Cube: no sliders to turn, but the fields to put it against.
  CHECK(checked("colorPanelViewHueCubeAction") && checked("colorPanelHueCubeAction"));
  CHECK(!checked("colorPanelRgbSlidersAction") && !checked("colorPanelHsbSlidersAction"));
  CHECK(checked("colorPanelFieldsAction") && checked("colorPanelSwatchesAction"));
  CHECK(!orientation->menuAction()->isEnabled() && position->menuAction()->isEnabled());
  CHECK(checked("colorPanelControlAboveAction"));

  // The wheel under its sliders, as issue 872 asks: no quick layout looks like it.
  panel.view_action(View::Wheel)->trigger();
  opened.settle();
  CHECK(checked("colorPanelControlBesideAction") && checked("colorPanelViewWheelAction"));
  CHECK(orientation->menuAction()->isEnabled());
  opened.pick("colorPanelControlBelowAction");
  CHECK(quick_checked() == 0 && checked("colorPanelControlBelowAction"));
  CHECK(panel.wheel()->mapTo(&panel, QPoint(0, 0)).y() >
        panel.channel_spin(Channel::Brightness)->mapTo(&panel, QPoint(0, 0)).y());
  menu->adjustSize();
  save_widget_artifact("ui_color_panel_settings_menu", *menu);
  position->adjustSize();
  save_widget_artifact("ui_color_panel_settings_position_menu", *position);
  orientation->adjustSize();
  save_widget_artifact("ui_color_panel_settings_orientation_menu", *orientation);
  quick->adjustSize();
  save_widget_artifact("ui_color_panel_settings_quick_menu", *quick);

  // Without fields and sliders the control has nothing to sit against.
  opened.pick("colorPanelFieldsAction");
  CHECK(position->menuAction()->isEnabled());
  opened.pick("colorPanelHsbSlidersAction");
  CHECK(!position->menuAction()->isEnabled() && !orientation->menuAction()->isEnabled());
  // The last part cannot go. The other control may still take the wheel's place.
  opened.pick("colorPanelSwatchesAction");
  CHECK(panel.parts().count() == 1);
  CHECK(!enabled("colorPanelNoControlAction") && enabled("colorPanelHueCubeAction") && enabled("colorPanelWheelAction"));
  opened.pick("colorPanelHueCubeAction");
  CHECK(panel.field()->isVisible() && !panel.wheel()->isVisible());
  opened.pick("colorPanelRgbSlidersAction");
  CHECK(enabled("colorPanelNoControlAction"));
  opened.pick("colorPanelNoControlAction");
  CHECK(!enabled("colorPanelRgbSlidersAction") && checked("colorPanelRgbSlidersAction"));
  CHECK(!position->menuAction()->isEnabled() && enabled("colorPanelHsbSlidersAction"));
  const auto only_rgb = panel.parts();
  auto nothing = only_rgb;
  nothing.sliders = {};
  panel.set_parts(nothing);
  CHECK(panel.parts() == only_rgb && checked("colorPanelRgbSlidersAction"));
  opened.pick("colorPanelCmykSlidersAction");
  opened.pick("colorPanelRgbSlidersAction");
  opened.pick("colorPanelSwatchesAction");
  CHECK(quick_checked() == 1 && checked("colorPanelViewCmykSlidersAction") && panel.view() == View::CmykSliders);
  opened.pick("colorPanelCmykSlidersAction");
  CHECK(!enabled("colorPanelSwatchesAction") && checked("colorPanelSwatchesAction"));
  opened.pick("colorPanelFieldsAction");

  // Every quick layout brings its parts back from any mix and moved controls, and leaves the
  // sliders horizontal or vertical as they were.
  for (const auto lies : {ColorPanelOrientation::Horizontal, ColorPanelOrientation::Vertical}) {
    for (const auto view : kEveryView) {
      opened.show(make_parts({true, true, true}, ColorPanelControl::Wheel, ColorPanelPosition::Above, false, false, lies));
      CHECK(quick_checked() == 0);
      panel.view_action(view)->trigger();
      opened.settle();
      CHECK(panel.view() == view && panel.view_action(view)->isChecked() && quick_checked() == 1);
      CHECK(panel.parts().orientation == lies);
      auto expected = ColorDockPanel::parts_of_view(view);
      expected.orientation = lies;
      CHECK(panel.parts().normalized() == expected.normalized());
      CHECK(print_problems(layout_problems(panel), panel, "quick layout") == 0);
      // Picking the checked one again changes nothing.
      panel.view_action(view)->trigger();
      CHECK(panel.view_action(view)->isChecked() && quick_checked() == 1 && panel.parts().orientation == lies);
    }
  }
  // Vertical holds through a layout without sliders until the user picks horizontal again, and the
  // same quick layout stays checked through that.
  panel.view_action(View::HueCube)->trigger();
  CHECK(checked("colorPanelVerticalSlidersAction") && !orientation->menuAction()->isEnabled());
  panel.view_action(View::RgbSliders)->trigger();
  opened.settle();
  CHECK(panel.vertical_channel_spin(Channel::Red)->isVisible() && !panel.channel_spin(Channel::Red)->isVisible());
  // Its section may grow for longer tracks; the horizontal view keeps the cap it had.
  CHECK(opened.section->maximumHeight() > 280);
  opened.pick("colorPanelHorizontalSlidersAction");
  CHECK(panel.channel_spin(Channel::Red)->isVisible() && !panel.vertical_channel_spin(Channel::Red)->isVisible());
  CHECK(quick_checked() == 1 && checked("colorPanelViewRgbSlidersAction") && opened.section->maximumHeight() == 280);
}

// The choices and the section's height are there again after a restart; values Patchy does not
// know leave their part as the saved view has it.
void ui_color_panel_parts_survive_a_restart() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  SettingsGroupRestorer window_settings(QStringLiteral("window"));
  const auto custom = make_parts({true, false, true}, ColorPanelControl::Wheel, ColorPanelPosition::Below, true, false,
                                 ColorPanelOrientation::Vertical);
  const auto saved = [](const char* key) {
    return patchy::ui::app_settings().value(QStringLiteral("colorPanel/") + QLatin1String(key)).toString();
  };
  {
    PanelWindow opened;
    opened.panel->view_action(View::Wheel)->trigger();
    opened.settle();
    opened.show(custom);
    // The view stays the last quick layout, for an earlier Patchy.
    CHECK(saved("view") == QStringLiteral("wheel"));
    CHECK(saved("sliders") == QStringLiteral("rgb,cmyk") && saved("sliderOrientation") == QStringLiteral("vertical"));
    CHECK(saved("control") == QStringLiteral("wheel") && saved("wheelPosition") == QStringLiteral("below"));
    CHECK(saved("cubePosition") == QStringLiteral("above"));
    CHECK(saved("fields") == QStringLiteral("true") && saved("swatches") == QStringLiteral("false"));
  }
  {
    PanelWindow opened;
    CHECK(opened.panel->parts() == custom);
    CHECK(print_problems(layout_problems(*opened.panel), *opened.panel, "restarted") == 0);
  }
  const auto open_with = [](const QList<std::pair<const char*, const char*>>& values) {
    auto settings = patchy::ui::app_settings();
    settings.remove(QStringLiteral("colorPanel"));
    for (const auto& [key, value] : values) {
      settings.setValue(QStringLiteral("colorPanel/") + QLatin1String(key), QString::fromLatin1(value));
    }
    settings.sync();
    patchy::ui::MainWindow window;
    return window.findChild<ColorDockPanel*>(QStringLiteral("colorPanel"))->parts();
  };
  const auto wheel = ColorDockPanel::parts_of_view(View::Wheel);
  auto vertical_wheel = wheel;
  vertical_wheel.orientation = ColorPanelOrientation::Vertical;
  CHECK(open_with({{"view", "wheel"}, {"sliderOrientation", "vertical"}}) == vertical_wheel);
  CHECK(open_with({{"view", "wheel"},
                   {"sliders", "rgb,lab"},
                   {"sliderOrientation", "diagonal"},
                   {"control", "triangle"},
                   {"wheelPosition", "left"},
                   {"fields", "maybe"},
                   {"swatches", ""}}) == wheel);
  // The HSV sliders keep the name they were saved under (GitHub issue 872).
  CHECK(open_with({{"view", "hsbSliders"}}) == ColorDockPanel::parts_of_view(View::HsbSliders));
  CHECK(open_with({{"view", "cmykSliders"},
                   {"sliders", "rgb,hsb"},
                   {"sliderOrientation", "vertical"},
                   {"control", "cube"},
                   {"cubePosition", "below"},
                   {"fields", "false"},
                   {"swatches", "true"}}) == make_parts({true, true, false}, ColorPanelControl::Cube, ColorPanelPosition::Below,
                                                        false, true, ColorPanelOrientation::Vertical));
  auto below = wheel;
  below.wheel_position = ColorPanelPosition::Below;
  CHECK(open_with({{"view", "wheel"}, {"wheelPosition", "below"}}) == below);
  // Nothing on at all is no panel either.
  CHECK(open_with({{"view", "hsbSliders"}, {"sliders", ""}, {"control", "none"}, {"fields", "false"}, {"swatches", "false"}}) ==
        ColorDockPanel::parts_of_view(View::HsbSliders));
}

// Size hints as the widgets give them, and wide ones: a language with long letters, a theme with tall
// fields.
ColorPanelMetrics usual_metrics() {
  ColorPanelMetrics usual;
  usual.hex_label_width = 7;
  usual.hex_field_minimum = 66;
  usual.hex_field_height = 22;
  usual.rgb_label_widths = {8, 8, 7};
  usual.rgb_box_widths = {34, 34, 34};
  usual.label_widths = {8, 8, 7, 8, 7, 7, 7, 9, 7, 7};
  usual.full_box_widths = {50, 50, 50, 61, 61, 61, 61, 61, 61, 61};
  usual.plain_box_widths = {34, 34, 34, 45, 45, 45, 45, 45, 45, 45};
  usual.plain_box_minimums = usual.plain_box_widths;
  usual.fields_row_height = 25;
  usual.full_row_height = 25;
  usual.plain_row_height = 25;
  usual.row_minimum = 22;
  usual.letter_height = 15;
  usual.compact_box_widths.fill(26);
  usual.compact_box_height = 20;
  return usual;
}

ColorPanelMetrics wide_metrics() {
  auto wide = usual_metrics();
  wide.label_widths = {14, 16, 14, 18, 22, 20, 14, 18, 14, 16};
  wide.rgb_label_widths = {14, 16, 14};
  wide.full_box_widths = {58, 58, 58, 72, 72, 72, 72, 72, 72, 72};
  wide.plain_box_widths = {42, 42, 42, 56, 56, 56, 56, 56, 56, 56};
  wide.plain_box_minimums = wide.plain_box_widths;
  wide.fields_row_height = 30;
  wide.full_row_height = 30;
  wide.plain_row_height = 30;
  wide.row_minimum = 27;
  wide.letter_height = 20;
  wide.compact_box_widths.fill(34);
  wide.compact_box_height = 25;
  return wide;
}

// The layout alone, without widgets: every combination from its narrowest to a wide area in steps of
// 7 px and at two very wide ones, at every kind of height, with the offscreen size hints and with wide ones (a language with
// long letters, a theme with tall fields). Nothing overlaps or ends outside, the parts keep to one
// grid, the control never grows past the area, and a height in between never needs more than the
// largest.
void ui_color_panel_layout_holds_at_every_width() {
  int bad = 0;
  int layouts = 0;
  auto combinations = every_combination(ColorPanelOrientation::Horizontal);
  const auto vertical = every_combination(ColorPanelOrientation::Vertical);
  combinations.insert(combinations.end(), vertical.begin(), vertical.end());
  for (const auto& metrics : {usual_metrics(), wide_metrics()}) {
    for (const auto& parts : combinations) {
      if (is_color_panel_wheel_view(parts)) {
        continue;  // ui_color_panel_wheel_view_adapts_to_its_width
      }
      const int narrowest = color_panel_minimum_width(parts, metrics);
      CHECK(narrowest > 0 && narrowest <= 330);
      std::vector<int> widths = {800, 1100};
      for (int width = narrowest; width <= 640; width += 7) {
        widths.push_back(width);
      }
      const int widest_column = std::max(28, metrics.compact_box_widths[0]);
      for (const int width : widths) {
        const auto heights = color_panel_heights(parts, metrics, width);
        CHECK(heights.minimum > 0 && heights.minimum <= heights.opening && heights.opening <= heights.maximum);
        for (const int height : {heights.minimum, (heights.minimum + heights.opening) / 2, heights.opening,
                                 (heights.opening + heights.maximum) / 2, heights.maximum}) {
          ++layouts;
          const auto geometry = color_panel_geometry(parts, metrics, QSize(width, height));
          std::vector<QRect> rects;
          for (const auto& rect : {geometry.field, geometry.hue_strip, geometry.wheel, geometry.hex_label, geometry.hex_field}) {
            rects.push_back(rect);
          }
          rects.insert(rects.end(), geometry.rgb_labels.begin(), geometry.rgb_labels.end());
          rects.insert(rects.end(), geometry.rgb_boxes.begin(), geometry.rgb_boxes.end());
          for (const auto& row : geometry.rows) {
            rects.insert(rects.end(), {row.label, row.track, row.box});
          }
          std::erase_if(rects, [](const QRect& rect) { return rect.isNull(); });
          bool good = geometry.well.isNull() != parts.swatches && geometry.wheel.width() == geometry.wheel.height();
          good = good && (!parts.swatches || geometry.well.topLeft() == QPoint(0, 0));
          good = good && (geometry.wheel.isNull() || geometry.wheel.width() >= 96) &&
                 geometry.wheel.isNull() == (parts.control != ColorPanelControl::Wheel);
          for (std::size_t i = 0; i < rects.size(); ++i) {
            good = good && QRect(0, 0, width, height).contains(rects[i]) && !rects[i].isEmpty();
            for (std::size_t j = i + 1; j < rects.size(); ++j) {
              good = good && !rects[i].intersects(rects[j]);
            }
            good = good && (geometry.well.isNull() || rects[i] == geometry.wheel || !rects[i].intersects(geometry.well));
          }
          for (int set = 0; set < patchy::ui::kColorPanelSetCount; ++set) {
            for (int index = 0; index < patchy::ui::kColorPanelSetSize[static_cast<std::size_t>(set)]; ++index) {
              const auto& row = geometry.rows[static_cast<std::size_t>(patchy::ui::kColorPanelSetFirst[static_cast<std::size_t>(set)] + index)];
              const bool on = parts.sliders[static_cast<std::size_t>(set)];
              good = good && row.track.isNull() != on && row.box.isNull() != on && row.label.isNull() != on;
              good = good && (!on || (geometry.vertical ? row.track.height() >= 28 && row.track.width() == row.box.width() &&
                                                              row.box.width() >= metrics.compact_box_widths[0]
                                                        : row.track.width() >= 48));
            }
          }
          const auto grid = grid_problems(geometry, parts, QSize(width, height), height == heights.opening, widest_column);
          if ((!good || !grid.isEmpty()) && ++bad <= 20) {
            std::printf("[INFO] %s at %dx%d (heights %d, %d, %d) %s\n", describe(parts).c_str(), width, height,
                        heights.minimum, heights.opening, heights.maximum, grid.join(QStringLiteral("; ")).toUtf8().constData());
          }
        }
      }
    }
  }
  std::printf("[INFO] %d layouts, %d bad\n", layouts, bad);
  CHECK(bad == 0);
}

// A height past the old 280 px cap is there again in the next window, whose first layout passes run
// at widths that would allow less.
void ui_color_panel_tall_height_survives_a_restart() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  SettingsGroupRestorer window_settings(QStringLiteral("window"));
  const auto parts = make_parts({false, true, false}, ColorPanelControl::Wheel, ColorPanelPosition::Below);
  int height = 0;
  int wheel = 0;
  QSize size;
  {
    PanelWindow opened;
    opened.show(parts);
    opened.drag_to(opened.section->height() + 90);
    height = opened.section->height();
    wheel = opened.panel->wheel()->width();
    size = opened.window.size();
    CHECK(height > 400 && wheel > 206);
    MainWindowTestAccess::write_panel_layout(opened.window);
  }
  patchy::ui::MainWindow window;
  MainWindowTestAccess::read_panel_layout(window);
  window.resize(size);
  window.show();
  MainWindowTestAccess::create_default_document(window);
  for (int pass = 0; pass < 4; ++pass) {
    QApplication::processEvents();
  }
  auto* panel = window.findChild<ColorDockPanel*>(QStringLiteral("colorPanel"));
  auto* section = MainWindowTestAccess::panel_column(window)->section_widget(kColorPanel);
  std::printf("[INFO] Saved %d px with a %d px wheel, restored %d px with %d px\n", height, wheel, section->height(),
              panel->wheel()->width());
  CHECK(panel->parts() == parts && panel->wheel()->isVisible());
  CHECK(section->height() == height && panel->wheel()->width() == wheel);
}

// Every combination at a narrow, the default and a wide column, at its smallest, its opening and its
// largest height: all that is on shows, whole and clear of the rest.
void check_every_combination(ColorPanelOrientation orientation) {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  auto& panel = *opened.panel;
  const auto combinations = every_combination(orientation);
  int bad = 0;
  int layouts = 0;
  const int default_width = panel.width();
  for (const auto& parts : combinations) {
    panel.set_parts(parts);
    const bool wheel_view = is_color_panel_wheel_view(parts);
    for (const int asked : {default_width - 367 + 280, default_width, default_width - 367 + 640}) {
      // Under the panel's own minimum the column scrolls it sideways.
      panel.resize(asked, 600);
      const int width = std::max(asked, panel.minimumSizeHint().width());
      panel.resize(width, 600);
      const int smallest = panel.minimumSizeHint().height();
      const int fitted = panel.fitted_height();
      const int opening = std::max(smallest, fitted > 0 ? fitted : 112);
      const int largest = std::max(opening, panel.maximum_section_height(0));
      CHECK(smallest <= opening && opening <= largest && largest < 1400);
      for (const int height : {smallest, opening, (opening + largest) / 2, largest}) {
        panel.resize(width, height);
        ++layouts;
        // The Wheel quick layout has its own rules on a narrow panel (ui_color_panel_wheel_view_*).
        if (!wheel_view || width > default_width) {
          bad += print_problems(layout_problems(panel), panel, "height " + std::to_string(height));
        }
      }
    }
  }
  std::printf("[INFO] %d combinations, %d layouts\n", static_cast<int>(combinations.size()), layouts);
  CHECK(static_cast<int>(combinations.size()) == (orientation == ColorPanelOrientation::Vertical ? 196 : 215));
  CHECK(bad == 0);
}

// The real panel at the default width, in every combination at its opening height and dragged taller:
// the parts share one grid, with the numbers under the hex field starting where its text does.
void ui_color_panel_parts_share_one_grid() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  auto& panel = *opened.panel;
  const auto* area = panel.findChild<QWidget*>(QStringLiteral("colorPanelParts"));
  const int width = panel.width();
  int bad = 0;
  int layouts = 0;
  for (const auto orientation : {ColorPanelOrientation::Horizontal, ColorPanelOrientation::Vertical}) {
    for (const auto& parts : every_combination(orientation)) {
      panel.set_parts(parts);
      panel.resize(width, 600);
      const int fitted = panel.fitted_height() > 0 ? panel.fitted_height() : 112;
      for (const int height : {fitted, std::min(fitted + 60, std::max(fitted, panel.maximum_section_height(0)))}) {
        panel.resize(width, height);
        ++layouts;
        const auto geometry = shown_geometry(panel);
        bad += print_problems(grid_problems(geometry, parts, area->size(), height == fitted), panel, "one grid");
        const auto* red = panel.cube_rgb_spin(Channel::Red);
        if (red->isVisibleTo(&panel)) {
          const bool under = geometry.rgb_boxes[0].top() > geometry.hex_field.bottom();
          CHECK(red->alignment().testFlag(Qt::AlignLeft) == under);
        }
      }
    }
  }
  std::printf("[INFO] %d layouts, %d bad\n", layouts, bad);
  CHECK(layouts == 2 * (196 + 215) && bad == 0);
}

// Vertical sliders over or under the wheel at its opening size: with the hex, R, G and B fields one
// set is as wide as the ring, as two sets are, and centered on it. A wider panel, a taller one and a
// larger wheel leave that block as it is, only in the middle (GitHub issue 870; Seth, December 23, 2026).
void ui_color_panel_vertical_block_is_as_wide_as_the_ring() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  auto& panel = *opened.panel;
  const auto* area = panel.findChild<QWidget*>(QStringLiteral("colorPanelParts"));
  const int width = panel.width();
  const auto measure = [&panel] {
    const auto g = shown_geometry(panel);
    QRect block = g.hex_label | g.hex_field;
    for (const auto& row : g.rows) {
      block |= row.track;
    }
    const QRect control = g.wheel | g.field | g.hue_strip;
    const int axis = control.isNull() ? 0 : 2 * control.x() + control.width();
    return std::array<int, 3>{block.width(), 2 * block.x() + block.width() - axis, g.rows[3].track.width()};
  };
  for (const auto position : {ColorPanelPosition::Above, ColorPanelPosition::Below}) {
    for (const bool rgb : {false, true}) {
      for (const bool fields : {true, false}) {
        panel.set_parts(make_parts({rgb, true, false}, ColorPanelControl::Wheel, position, fields, true,
                                   ColorPanelOrientation::Vertical));
        panel.resize(width, 600);
        const int fitted = panel.fitted_height();
        panel.resize(width, fitted);
        CHECK(panel.wheel()->width() == 206);
        const auto opening = measure();
        std::printf("[INFO] %s: block %d px, %.1f px off the ring's middle, columns %d px\n", describe(panel.parts()).c_str(),
                    opening[0], opening[1] / 2.0, opening[2]);
        CHECK(opening[2] == 28 && std::abs(opening[1]) <= 1);
        CHECK(fields || rgb ? opening[0] >= 200 && opening[0] <= 206 : opening[0] == 96);
        for (const auto size : {QSize(width, fitted + 120), QSize(width + 40, fitted), QSize(width + 300, fitted + 300)}) {
          panel.resize(size);
          const auto resized = measure();
          CHECK(area->width() == size.width() - 16);
          CHECK(resized[0] == opening[0] && std::abs(resized[1]) <= 1 && resized[2] == 28);
        }
      }
    }
  }
  // A wide panel beside a control and without one: columns no wider, R, G and B in their own column.
  struct Wide {
    const char* name;
    ColorPanelControl control;
    ColorPanelPosition position;
  };
  for (const auto& wide : {Wide{"wheel_above", ColorPanelControl::Wheel, ColorPanelPosition::Above},
                           Wide{"wheel_beside", ColorPanelControl::Wheel, ColorPanelPosition::Beside},
                           Wide{"cube_beside", ColorPanelControl::Cube, ColorPanelPosition::Beside},
                           Wide{"alone", ColorPanelControl::None, ColorPanelPosition::Above}}) {
    panel.set_parts(make_parts({false, true, false}, wide.control, wide.position, true, true, ColorPanelOrientation::Vertical));
    panel.resize(640, 600);
    panel.resize(640, panel.fitted_height());
    const auto measured = measure();
    CHECK(measured[2] == 28 && measured[0] >= 200 && measured[0] <= 206);
    CHECK(panel.cube_rgb_spin(Channel::Red)->isVisibleTo(&panel));
    save_widget_artifact(std::string("ui_color_panel_vertical_wide_") + wide.name, panel);
  }
}

// The swatches are in the panel's top left corner whatever is on and wherever the cube or the wheel is,
// at the opening height, dragged taller, and with a 32-bit document's controls (GitHub issue 872).
void ui_color_panel_swatches_stay_in_the_top_left_corner() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::set_deep_editing_override(true);
  const auto restore = qScopeGuard([] { patchy::set_deep_editing_override(std::nullopt); });
  PanelWindow opened(1600);
  auto& panel = *opened.panel;
  const auto* well = panel.findChild<QWidget*>(QStringLiteral("colorPanelWell"));
  const int width = panel.width();
  int checked = 0;
  int bad = 0;
  for (const bool deep : {false, true}) {
    if (deep) {
      CHECK(run_script(opened.window, QStringLiteral("app.newDocument(64, 48).convertBitDepth(32);")));
      opened.settle();
    }
    CHECK(panel.hdr_controls() != nullptr && panel.hdr_controls()->isVisibleTo(&panel) == deep);
    for (const auto orientation : {ColorPanelOrientation::Horizontal, ColorPanelOrientation::Vertical}) {
      for (const auto& parts : every_combination(orientation)) {
        if (!parts.swatches) {
          continue;
        }
        panel.set_parts(parts);
        panel.resize(width, 700);
        const int fitted = panel.fitted_height() > 0 ? panel.fitted_height() : 200;
        for (const int height : {fitted, fitted + 80}) {
          panel.resize(width, height);
          ++checked;
          if (!well->isVisibleTo(&panel) || well->mapTo(&panel, QPoint(0, 0)) != QPoint(8, 8)) {
            ++bad;
            std::printf("[INFO] %s, %s, %d px: swatches at %d, %d\n", describe(parts).c_str(), deep ? "32-bit" : "8-bit", height,
                        well->mapTo(&panel, QPoint(0, 0)).x(), well->mapTo(&panel, QPoint(0, 0)).y());
          }
        }
      }
    }
  }
  std::printf("[INFO] %d layouts with swatches, %d bad\n", checked, bad);
  CHECK(checked > 700 && bad == 0);
}

// Vertical sliders without a cube or wheel leave the same room at both sides of the space right of the
// swatches, or of the whole panel with the swatches off, with the fields, wrapped, narrow and wide
// (GitHub issue 872: with two sets the panel looked empty at the right).
void ui_color_panel_vertical_sliders_are_centered_beside_the_swatches() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  auto& panel = *opened.panel;
  const auto* area = panel.findChild<QWidget*>(QStringLiteral("colorPanelParts"));
  const int width = panel.width();
  int checked = 0;
  for (const auto& parts : every_combination(ColorPanelOrientation::Vertical)) {
    if (parts.control != ColorPanelControl::None) {
      continue;
    }
    panel.set_parts(parts);
    for (const int asked : {width - 87, width, width + 273}) {
      panel.resize(asked, 600);
      panel.resize(std::max(asked, panel.minimumSizeHint().width()), panel.fitted_height());
      const auto g = shown_geometry(panel);
      QRect block = g.hex_label | g.hex_field;
      for (const auto& box : g.rgb_boxes) {
        block |= box;
      }
      for (const auto& row : g.rows) {
        block |= row.track;
      }
      const int left = block.left() - (parts.swatches ? 50 : 0);
      const int right = area->width() - 1 - block.right();
      ++checked;
      if (asked == width) {
        std::printf("[INFO] %s: %d px free at the left, %d px at the right\n", describe(parts).c_str(), left, right);
      }
      CHECK(left >= 0 && right >= 0 && std::abs(left - right) <= 1);
    }
  }
  CHECK(checked == 7 * 4 * 3);
}

// Brightness is V, in full and plain rows, upright too, and named Value: a second B beside the blue one
// was confusing (GitHub issue 872). No language gives two channels one letter.
void ui_color_panel_brightness_is_labeled_v() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  auto& panel = *opened.panel;
  const auto label = [&panel](const char* kind, const char* channel) {
    const auto* found = panel.findChild<QLabel*>(QStringLiteral("colorPanel%1%2Label").arg(QLatin1String(kind), QLatin1String(channel)));
    CHECK(found != nullptr);
    return found;
  };
  for (const auto* kind : {"", "Wheel"}) {
    CHECK(label(kind, "Brightness")->text() == QStringLiteral("V"));
    CHECK(label(kind, "Brightness")->toolTip() == QStringLiteral("Value"));
    CHECK(label(kind, "Blue")->text() == QStringLiteral("B") && label(kind, "Blue")->toolTip() == QStringLiteral("Blue"));
  }
  CHECK(label("Cube", "Blue")->text() == QStringLiteral("B"));
  for (const auto* spin : {panel.channel_spin(Channel::Brightness), panel.wheel_channel_spin(Channel::Brightness)}) {
    CHECK(spin->toolTip() == QStringLiteral("Value") && spin->accessibleName() == QStringLiteral("Value"));
  }
  CHECK(panel.vertical_channel_spin(Channel::Brightness)->accessibleName() == QStringLiteral("Value (%)"));
  // Both sets and the fields at once, in every place of the wheel.
  for (const auto orientation : {ColorPanelOrientation::Horizontal, ColorPanelOrientation::Vertical}) {
    for (const auto position : {ColorPanelPosition::Above, ColorPanelPosition::Below, ColorPanelPosition::Beside}) {
      opened.show(make_parts({true, true, false}, ColorPanelControl::Wheel, position, true, true, orientation));
      int blue = 0;
      int value = 0;
      for (const auto* shown : panel.findChildren<QLabel*>()) {
        blue += shown->isVisible() && shown->text() == QStringLiteral("B") ? 1 : 0;
        value += shown->isVisible() && shown->text() == QStringLiteral("V") ? 1 : 0;
      }
      CHECK(blue == 1 && value == 1);
    }
  }
  auto& languages = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&languages] { languages.set_language(QStringLiteral("en"), false); });
  for (const auto& language : languages.available_languages()) {
    CHECK(languages.set_language(language.code, false));
    QStringList letters;
    for (const auto* channel : kChannelNames) {
      letters << label("", channel)->text();
    }
    CHECK(letters.removeDuplicates() == 0);
  }
}

void ui_color_panel_every_horizontal_combination_fits() { check_every_combination(ColorPanelOrientation::Horizontal); }
void ui_color_panel_every_vertical_combination_fits() { check_every_combination(ColorPanelOrientation::Vertical); }

// Numbers fit their boxes in every language and in every bundled theme, in plain and full rows.
void ui_color_panel_numbers_fit_in_every_language_and_theme() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  ColorSchemeRestorer restore_scheme;
  PanelWindow opened;
  const auto base_font = QApplication::font();
  const int base_percent = patchy::ui::ui_text_size_percent();
  const auto restore_text = qScopeGuard([&] {
    patchy::ui::set_ui_text_size_percent(base_percent);
    QApplication::setFont(base_font);
  });
  auto& languages = patchy::ui::LocalizationManager::instance();
  const auto restore_language = qScopeGuard([&languages] { languages.set_language(QStringLiteral("en"), false); });
  int bad = 0;
  const auto check = [&](const QString& where) {
    for (const auto orientation : {ColorPanelOrientation::Horizontal, ColorPanelOrientation::Vertical}) {
      opened.show(make_parts({true, true, true}, ColorPanelControl::None, ColorPanelPosition::Above, false, true, orientation));
      for (int index = 0; index < static_cast<int>(kChannelNames.size()); ++index) {
        const auto channel = static_cast<Channel>(index);
        const bool vertical = orientation == ColorPanelOrientation::Vertical;
        const auto* spin = vertical ? opened.panel->vertical_channel_spin(channel) : opened.panel->channel_spin(channel);
        const auto* edit = spin->findChild<QLineEdit*>();
        CHECK(spin->isVisible() && edit != nullptr);
        if (vertical) {
          // The bare number; the unit is in the tooltip and the accessible name.
          CHECK(spin->suffix().isEmpty() && spin->toolTip() == spin->accessibleName());
          CHECK(spin->toolTip().contains(QLatin1Char('(')) == (index >= 3));
          // The panel sizes a box from the field it will have (docs/linux-testing.md, Qt 6.11.3).
          CHECK(patchy::ui::spin_box_edit_field(*spin, spin->size()) == edit->geometry());
          for (const auto* number : {"100", "255", "359", "88"}) {
            if (!compact_number_fits(*spin, QLatin1String(number))) {
              ++bad;
              std::printf("[INFO] %s %s: \"%s\" does not fit %dx%d\n", where.toUtf8().constData(),
                          spin->objectName().toUtf8().constData(), number, edit->width(), edit->height());
            }
          }
          continue;
        }
        const auto text = spin->prefix() + QString::number(spin->maximum()) + spin->suffix();
        const int needs = edit->fontMetrics().horizontalAdvance(text);
        if (edit->contentsRect().width() < needs) {
          ++bad;
          std::printf("[INFO] %s %s: \"%s\" needs %d of %d\n", where.toUtf8().constData(),
                      spin->objectName().toUtf8().constData(), text.toUtf8().constData(), needs,
                      edit->contentsRect().width());
        }
      }
      bad += print_problems(layout_problems(*opened.panel), *opened.panel, where.toStdString());
    }
  };
  const auto available = languages.available_languages();
  CHECK(available.size() >= 14);
  for (const auto& language : available) {
    CHECK(languages.set_language(language.code, false));
    check(language.code);
  }
  CHECK(languages.set_language(QStringLiteral("en"), false));
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Light);
  check(QStringLiteral("light"));
  const auto themes = patchy::ui::bundled_theme_file_names();
  CHECK(themes.size() >= 8);
  for (const auto& name : themes) {
    const QString id = patchy::ui::kBundledThemeIdPrefix + name;
    const auto loaded = patchy::ui::load_theme_by_id(id);
    CHECK(loaded.theme.has_value());
    patchy::ui::ThemeManager::instance().set_custom_theme(id, *loaded.theme, /*persist=*/false);
    QApplication::processEvents();
    check(name);
  }
  // The interface text size, on the default theme, at both ends of its range.
  ColorSchemeRestorer::apply(patchy::ui::ColorSchemePreference::Dark);
  for (const int percent : {patchy::ui::kMinUiTextSizePercent, patchy::ui::kMaxUiTextSizePercent}) {
    patchy::ui::set_ui_text_size_percent(percent);
    QApplication::setFont(patchy::ui::ui_text_scaled_font(base_font));
    PanelWindow sized;
    sized.show(make_parts({true, true, true}, ColorPanelControl::None, ColorPanelPosition::Above, true, true,
                          ColorPanelOrientation::Vertical));
    const auto* spin = sized.panel->vertical_channel_spin(Channel::Hue);
    std::printf("[INFO] Text size %d%%: columns %d px, section %d px\n", percent, spin->width(), sized.section->height());
    bad += print_problems(layout_problems(*sized.panel), *sized.panel, "text size " + std::to_string(percent));
  }
  CHECK(bad == 0);
}

// Vertical sliders never open the panel taller than the same choices with horizontal ones, and the
// cube or the wheel never smaller, at the default width in every combination; two sets or more are
// clearly shorter, and beside a control too with the fields and the swatches on. Seth, December 22,
// 2026: they are to take less height (GitHub issue 872).
void ui_color_panel_vertical_never_opens_taller() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  auto& panel = *opened.panel;
  const int width = panel.width();
  const auto open = [&](const ColorPanelParts& parts) {
    panel.set_parts(parts);
    panel.resize(width, 600);
    const int fitted = panel.fitted_height();
    panel.resize(width, fitted);
    return std::pair(fitted, parts.control == ColorPanelControl::Wheel  ? panel.wheel()->size()
                             : parts.control == ColorPanelControl::Cube ? panel.field()->size()
                                                                        : QSize());
  };
  int bad = 0;
  int compared = 0;
  const int around = opened.section->height() - panel.height();
  for (auto parts : every_combination(ColorPanelOrientation::Vertical)) {
    parts.orientation = ColorPanelOrientation::Horizontal;
    const auto [horizontal, horizontal_control] = open(parts);
    parts.orientation = ColorPanelOrientation::Vertical;
    const auto [vertical, vertical_control] = open(parts);
    ++compared;
    const bool beside = parts.control != ColorPanelControl::None && parts.position() == ColorPanelPosition::Beside;
    // The wheel fills the height beside its rows, so there the panel only loses what the rows had over it.
    const int least_saved = !beside ? 60 : (!parts.fields || !parts.swatches ? 0 : (parts.control == ColorPanelControl::Wheel ? 10 : 16));
    const bool good = vertical <= horizontal && vertical_control.width() >= horizontal_control.width() &&
                      (parts.slider_sets() < 2 || vertical <= horizontal - least_saved);
    bad += good ? 0 : 1;
    if (!good || (parts.fields && parts.swatches) || (parts.control == ColorPanelControl::None && parts.swatches)) {
      const auto* track = panel.wheel_channel_track(parts.sliders[0]   ? Channel::Red
                                                    : parts.sliders[1] ? Channel::Hue
                                                                       : Channel::Cyan);
      std::printf("[INFO]%s %s: section %d px, horizontal %d px; control %d, horizontal %d; tracks %dx%d\n",
                  good ? "" : " BAD", describe(parts).c_str(), vertical + around, horizontal + around,
                  vertical_control.width(), horizontal_control.width(), track->width(), track->height());
    }
  }
  std::printf("[INFO] %d combinations, %d bad\n", compared, bad);
  CHECK(compared == 196 && bad == 0);
}

// A real switch of the orientation in the menu, back and forth: the section shrinks to the vertical
// sliders' height and returns, also in a restarted window, whose heights come from the settings.
void ui_color_panel_orientation_switch_keeps_the_panel_low() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  SettingsGroupRestorer window_settings(QStringLiteral("window"));
  const auto parts = make_parts({true, true, false}, ColorPanelControl::None, ColorPanelPosition::Above, false);
  int horizontal = 0;
  int vertical = 0;
  {
    PanelWindow opened;
    opened.show(parts);
    horizontal = opened.section->height();
    opened.pick("colorPanelVerticalSlidersAction");
    vertical = opened.section->height();
    CHECK(vertical < horizontal - 60);
    opened.pick("colorPanelHorizontalSlidersAction");
    CHECK(opened.section->height() == horizontal);
    opened.pick("colorPanelVerticalSlidersAction");
    CHECK(opened.section->height() == vertical);
    MainWindowTestAccess::write_panel_layout(opened.window);
  }
  PanelWindow opened;
  MainWindowTestAccess::read_panel_layout(opened.window);
  opened.settle();
  CHECK(opened.section->height() == vertical);
  // One set as rows is lower than two sets' tracks: they are not kept, as nobody dragged them.
  opened.pick("colorPanelRgbSlidersAction");
  const int one_set = opened.section->height();
  opened.pick("colorPanelHorizontalSlidersAction");
  std::printf("[INFO] Two sets %d px, vertical %d px; one set %d px, vertical %d px\n", horizontal, vertical,
              opened.section->height(), one_set);
  CHECK(one_set <= opened.section->height());
  // Tracks dragged longer stay so with another set beside them.
  opened.pick("colorPanelVerticalSlidersAction");
  opened.drag_to(opened.section->height() + 70);
  const int length = opened.panel->wheel_channel_track(Channel::Hue)->height();
  CHECK(length > 100);
  opened.pick("colorPanelRgbSlidersAction");
  CHECK(opened.panel->wheel_channel_track(Channel::Hue)->height() == length);
}

// A vertical slider: its highest value at the top, a drag live and one pick until its release, the
// foreground only, Alt or not, and the right button nothing; the box under it works as beside a
// horizontal one.
void ui_color_panel_vertical_sliders_set_foreground() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  auto& panel = *opened.panel;
  auto* canvas = require_canvas(opened.window);
  opened.show(make_parts({true, true, true}, ColorPanelControl::None, ColorPanelPosition::Above, false, true,
                         ColorPanelOrientation::Vertical));
  panel.vertical_channel_spin(Channel::Red)->setValue(120);
  panel.vertical_channel_spin(Channel::Green)->setValue(60);
  panel.vertical_channel_spin(Channel::Blue)->setValue(200);
  CHECK(canvas->primary_color().rgb() == QColor(120, 60, 200).rgb());
  const auto background = canvas->secondary_color();
  int picks = 0;
  int finished = 0;
  QObject::connect(&panel, &ColorDockPanel::color_picked, &panel, [&](QColor, bool to_background) {
    ++picks;
    CHECK(!to_background);
  });
  QObject::connect(&panel, &ColorDockPanel::pick_finished, &panel, [&finished] { ++finished; });
  const auto send = [](QWidget& widget, QEvent::Type type, QPoint point, Qt::MouseButton button, Qt::MouseButtons buttons,
                       Qt::KeyboardModifiers modifiers) { send_mouse(widget, type, point, button, buttons, modifiers); };
  for (std::size_t index = 0; index < kChannelNames.size(); ++index) {
    const auto channel = static_cast<Channel>(index);
    auto& track = *panel.wheel_channel_track(channel);
    auto* spin = panel.vertical_channel_spin(channel);
    const int maximum = ColorDockPanel::channel_maximum(channel);
    const int height = track.height();
    const int x = track.width() / 2;
    CHECK(height == 62 && track.width() == spin->width());
    const int finished_before = finished;
    const auto value_at = [&](int y) {
      return patchy::ui::rounded_scaled_channel(height - 1 - y, height - 1, maximum);
    };
    send(track, QEvent::MouseButtonPress, QPoint(x, height * 3 / 4), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    CHECK(panel.picking() && spin->value() == value_at(height * 3 / 4));
    int previous = spin->value();
    const int picks_before = picks;
    for (int step = 1; step <= 5; ++step) {
      send(track, QEvent::MouseMove, QPoint(x, height * 3 / 4 - step * height / 8), Qt::NoButton, Qt::LeftButton,
           Qt::NoModifier);
      CHECK(spin->value() > previous && finished == finished_before);
      previous = spin->value();
    }
    CHECK(picks >= picks_before + 5);
    // Past either end the value stays at its limit.
    send(track, QEvent::MouseMove, QPoint(x, -30), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    CHECK(spin->value() == maximum);
    send(track, QEvent::MouseMove, QPoint(x, height + 30), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    CHECK(spin->value() == 0);
    send(track, QEvent::MouseMove, QPoint(x, height / 3), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    send(track, QEvent::MouseButtonRelease, QPoint(x, height / 3), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    CHECK(!panel.picking() && finished == finished_before + 1 && spin->value() == value_at(height / 3));
    // Alt changes nothing, and the right button does nothing.
    send(track, QEvent::MouseButtonPress, QPoint(x, height / 2), Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
    send(track, QEvent::MouseButtonRelease, QPoint(x, height / 2), Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
    CHECK(spin->value() == value_at(height / 2));
    const auto before_right = canvas->primary_color();
    send(track, QEvent::MouseButtonPress, QPoint(x, 3), Qt::RightButton, Qt::RightButton, Qt::NoModifier);
    send(track, QEvent::MouseButtonRelease, QPoint(x, 3), Qt::RightButton, Qt::NoButton, Qt::NoModifier);
    CHECK(canvas->primary_color().rgb() == before_right.rgb());
    // The marker is where the value is: the track darkens or lightens around that row only.
    CHECK(canvas->secondary_color().rgb() == background.rgb());
  }
  // The color runs up the track, as it runs right on a horizontal one: red at the top of R.
  panel.vertical_channel_spin(Channel::Red)->setValue(128);
  const auto image = panel.wheel_channel_track(Channel::Red)->grab().toImage();
  CHECK(image.pixelColor(image.width() / 2, 3).red() > image.pixelColor(image.width() / 2, image.height() - 4).red() + 150);
  // The number under it: arrow keys, the mouse wheel and typing, with or without the unit it does
  // not show.
  auto* hue = panel.vertical_channel_spin(Channel::Hue);
  hue->setFocus(Qt::OtherFocusReason);
  hue->setValue(100);
  send_key(*hue, Qt::Key_Up);
  CHECK(hue->value() == 101 && panel.hue() == 101);
  CHECK(panel.channel_spin(Channel::Hue)->value() == 101 && panel.wheel_channel_spin(Channel::Hue)->value() == 101);
  send_wheel(*hue, hue->rect().center(), -120);
  CHECK(hue->value() == 100 && panel.hue() == 100);
  const auto type = [](QSpinBox& spin, const QString& text) {
    spin.selectAll();
    for (const auto character : text) {
      QKeyEvent press(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, QString(character));
      QApplication::sendEvent(&spin, &press);
    }
    send_key(spin, Qt::Key_Return);
  };
  type(*hue, QStringLiteral("359"));
  CHECK(hue->value() == 359 && panel.hue() == 359 && hue->text() == QStringLiteral("359"));
  type(*hue, QStringLiteral("240") + QChar(0x00B0));
  CHECK(hue->value() == 240 && hue->text() == QStringLiteral("240"));
  auto* saturation = panel.vertical_channel_spin(Channel::Saturation);
  saturation->setFocus(Qt::OtherFocusReason);
  type(*saturation, QStringLiteral("35%"));
  CHECK(saturation->value() == 35 && saturation->text() == QStringLiteral("35"));
}

// A drag with every part on stays cheap (GitHub issue 464): no move writes the settings, in the
// wheel or on a track, horizontal or vertical. Prints the time per move, painting included.
void ui_color_panel_everything_on_drag_keeps_per_move_work_small() {
  const QString foreground_key = QStringLiteral("tools/foregroundColor");
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  SettingsValueRestorer foreground_setting(foreground_key);
  PanelWindow opened;
  auto& panel = *opened.panel;
  auto* canvas = require_canvas(opened.window);
  panel.channel_spin(Channel::Red)->setValue(200);
  panel.channel_spin(Channel::Green)->setValue(90);
  for (const auto orientation : {ColorPanelOrientation::Horizontal, ColorPanelOrientation::Vertical}) {
    const bool vertical = orientation == ColorPanelOrientation::Vertical;
    opened.show(make_parts({true, true, true}, ColorPanelControl::Wheel, ColorPanelPosition::Above, true, true, orientation));
    auto* track = vertical ? panel.wheel_channel_track(Channel::Magenta) : panel.channel_track(Channel::Magenta);
    for (auto* widget : {static_cast<QWidget*>(panel.wheel()), track}) {
      const auto stored = patchy::ui::app_settings().value(foreground_key).toString();
      const auto before = canvas->primary_color();
      // In the wheel's square: its middle, along a diagonal.
      const auto point_at = [&](double at) {
        const double from = widget == track ? 0.1 : 0.4;
        return QPoint(static_cast<int>(widget->width() * (from + at * (1.0 - 2.0 * from))),
                      static_cast<int>(widget->height() * (from + at * (1.0 - 2.0 * from))));
      };
      send_mouse(*widget, QEvent::MouseButtonPress, point_at(0.0), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
      constexpr int kMoves = 40;
      QElapsedTimer timer;
      timer.start();
      for (int step = 1; step <= kMoves; ++step) {
        send_mouse(*widget, QEvent::MouseMove, point_at(static_cast<double>(step) / kMoves), Qt::NoButton, Qt::LeftButton,
                   Qt::NoModifier);
        (void)panel.grab();
      }
      std::printf("[INFO] Everything on, %s, %s drag: %.2f ms per move\n", vertical ? "vertical" : "horizontal",
                  widget == track ? "track" : "wheel", static_cast<double>(timer.nsecsElapsed()) / 1e6 / kMoves);
      CHECK(canvas->primary_color().rgb() != before.rgb());
      CHECK(patchy::ui::app_settings().value(foreground_key).toString() == stored);
      send_mouse(*widget, QEvent::MouseButtonRelease, point_at(1.0), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
      CHECK(patchy::ui::app_settings().value(foreground_key).toString() == canvas->primary_color().name(QColor::HexRgb));
    }
  }
}

// Ten sliders share one line at the default width. Sets that do not fit beside each other in a
// narrower column go to a second line whole, at the same width whichever way the column is dragged,
// and come back to one.
void ui_color_panel_vertical_sliders_wrap_whole_sets() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  auto& panel = *opened.panel;
  const int default_width = opened.column->width();
  opened.show(make_parts({true, true, true}, ColorPanelControl::None, ColorPanelPosition::Above, false, true,
                         ColorPanelOrientation::Vertical));
  // The line each set is on, checking that a set's sliders share it.
  const auto lines = [&panel] {
    std::array<int, 3> tops{};
    for (int index = 0; index < 10; ++index) {
      const int top = panel.wheel_channel_track(static_cast<Channel>(index))->y();
      const auto set = static_cast<std::size_t>(index < 3 ? 0 : (index < 6 ? 1 : 2));
      CHECK(index == 0 || index == 3 || index == 6 || tops[set] == top);
      tops[set] = top;
    }
    return std::array<int, 2>{tops[1] > tops[0] ? 1 : 0, tops[2] > tops[1] ? 1 : 0};
  };
  std::vector<std::array<int, 2>> wider;
  std::vector<int> widths;
  for (int width = default_width - 88; width <= default_width + 80; width += 4) {
    widths.push_back(width);
  }
  for (const int width : widths) {
    opened.set_width(width);
    wider.push_back(lines());
    CHECK(print_problems(layout_problems(panel), panel, "column " + std::to_string(width)) == 0);
    const auto size = panel.size();
    opened.settle();
    CHECK(lines() == wider.back() && panel.size() == size);
  }
  CHECK((wider.front() == std::array<int, 2>{1, 1} || wider.front() == std::array<int, 2>{0, 1}));
  CHECK((wider.back() == std::array<int, 2>{0, 0}));
  save_widget_artifact("ui_color_panel_vertical_one_line", *opened.section);
  const auto count = [](const std::array<int, 2>& breaks) { return breaks[0] + breaks[1]; };
  for (std::size_t index = 0; index < widths.size(); ++index) {
    CHECK(index == 0 || count(wider[index]) <= count(wider[index - 1]));
  }
  for (std::size_t index = widths.size(); index-- > 0;) {
    opened.set_width(widths[index]);
    CHECK(lines() == wider[index]);
  }
  const auto one_line = std::find_if(wider.begin(), wider.end(), [&count](const auto& breaks) { return count(breaks) == 0; });
  std::printf("[INFO] Ten vertical sliders on one line from about %d px\n",
              widths[static_cast<std::size_t>(one_line - wider.begin())]);
  opened.set_width(default_width);
  const auto at_default = lines();
  std::printf("[INFO] Ten vertical sliders at %d px: %d lines, section %d px, limit %d px\n", default_width,
              count(at_default) + 1, opened.section->height(), opened.section->maximumHeight());
  CHECK((at_default == std::array<int, 2>{0, 0}));
  // Wide, short tracks close together, with a wider gap between two sets.
  const auto x_of = [&panel](Channel channel) { return panel.wheel_channel_track(channel)->x(); };
  const auto* track = panel.wheel_channel_track(Channel::Red);
  const int gap = x_of(Channel::Green) - x_of(Channel::Red) - track->width();
  const int set_gap = x_of(Channel::Hue) - x_of(Channel::Blue) - track->width();
  std::printf("[INFO] Tracks %dx%d, %d px apart, %d px between sets\n", track->width(), track->height(), gap, set_gap);
  CHECK(track->height() == 62 && track->width() >= 24 && track->width() <= 28 && gap >= 2 && gap <= 6 && set_gap > gap);
  save_widget_artifact("ui_color_panel_vertical_ten", *opened.section);
  opened.set_width(widths.front());
  save_widget_artifact("ui_color_panel_vertical_wrapped", *opened.section);
}

// The section's height follows the parts: a part's rows are added or taken, the cube or the wheel
// keeps its size, one nobody dragged opens at its own, and the divider stops where the wheel is as
// wide as the panel and where nothing can close up any more. The mockups' sizes are printed beside.
void ui_color_panel_heights_follow_the_parts() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  patchy::set_deep_editing_override(true);
  const auto restore = qScopeGuard([] { patchy::set_deep_editing_override(std::nullopt); });
  // Tall enough for every part on beside the other panels.
  PanelWindow opened(1600);
  auto& panel = *opened.panel;
  auto* section = opened.section;
  CHECK(QMetaObject::invokeMethod(panel.hex_edit(), "setText", Qt::DirectConnection, Q_ARG(QString, QStringLiteral("C8CC66"))));
  CHECK(QMetaObject::invokeMethod(panel.hex_edit(), "editingFinished", Qt::DirectConnection));
  const int area_width = panel.width() - 16;
  const auto extent = [&panel] {
    return panel.parts().control == ColorPanelControl::Wheel ? panel.wheel()->width() : panel.field()->height();
  };
  struct Case {
    const char* name;
    ColorPanelParts parts;
    int opens;
    int minimum;
    int maximum;
  };
  using C = ColorPanelControl;
  using P = ColorPanelPosition;
  constexpr auto kVertical = ColorPanelOrientation::Vertical;
  const std::vector<Case> cases = {
      {"wheel_below", make_parts({false, true, false}, C::Wheel, P::Below), 404, 274, 549},
      {"wheel_above", make_parts({false, true, false}, C::Wheel, P::Above), 404, 274, 549},
      {"wheel_only", make_parts({}, C::Wheel, P::Above, false, false), 280, 170, 425},
      {"cube_with_rgb", make_parts({true, false, false}, C::Cube, P::Above), 261, 0, 371},
      {"cube_below", make_parts({false, true, false}, C::Cube, P::Below), 0, 0, 0},
      {"cube_beside", make_parts({false, true, false}, C::Cube, P::Beside), 0, 0, 0},
      {"two_sets", make_parts({true, false, true}, C::None, P::Above, false), 277, 0, 280},
      {"everything", make_parts({true, true, true}, C::Wheel, P::Above), 615, 446, 760},
      {"vertical_one_set", make_parts({false, true, false}, C::None, P::Above, false, true, kVertical), 0, 0, 0},
      {"vertical_two_sets", make_parts({true, true, false}, C::None, P::Above, false, true, kVertical), 0, 0, 0},
      {"vertical_beside_wheel", make_parts({false, true, false}, C::Wheel, P::Beside, true, true, kVertical), 0, 0, 0},
      {"vertical_above_wheel", make_parts({false, true, false}, C::Wheel, P::Below, true, true, kVertical), 0, 0, 0},
      {"vertical_everything", make_parts({true, true, true}, C::Wheel, P::Above, true, true, kVertical), 0, 0, 0},
  };
  for (const auto& test : cases) {
    // From the default view, with the height the case before dragged forgotten, so each opens at its own.
    panel.set_view(View::HueCube);
    panel.forget_dragged_heights();
    opened.settle();
    opened.show(test.parts);
    if (test.parts.control == C::Cube) {
      panel.set_parts(make_parts({false, false, true}, C::None, P::Above));
      opened.show(test.parts);
    }
    const int opens = section->height();
    if (panel.height() != panel.fitted_height()) {
      std::printf("[INFO] %s: panel %d px, fitted %d px, column %d px\n", test.name, panel.height(), panel.fitted_height(),
                  opened.column->height());
    }
    CHECK(panel.height() == panel.fitted_height());
    CHECK(print_problems(layout_problems(panel), panel, test.name) == 0);
    save_widget_artifact(std::string("ui_color_panel_parts_") + test.name, *section);
    const int opening_extent = extent();
    opened.drag_to(20);
    const int smallest = section->height();
    CHECK(print_problems(layout_problems(panel), panel, std::string(test.name) + " smallest") == 0);
    CHECK(panel.height() >= panel.minimumSizeHint().height());
    if (test.name == std::string("everything") || test.name == std::string("wheel_below")) {
      save_widget_artifact(std::string("ui_color_panel_parts_") + test.name + "_smallest", *section);
    }
    if (test.parts.control == C::Wheel && test.parts.position() != P::Beside) {
      CHECK(panel.wheel()->width() == 96);
    }
    opened.drag_to(1000);
    const int largest = section->height();
    CHECK(largest == section->maximumHeight());
    CHECK(print_problems(layout_problems(panel), panel, std::string(test.name) + " largest") == 0);
    if (test.parts.control == C::None && is_vertical(test.parts)) {
      // Without a cube or wheel the tracks take the height.
      CHECK(panel.wheel_channel_track(Channel::Hue)->height() == 220);
    }
    if (test.parts.control == C::Wheel && test.parts.position() != P::Beside) {
      CHECK(panel.wheel()->width() == area_width);
      save_widget_artifact(std::string("ui_color_panel_parts_") + test.name + "_largest", *section);
    }
    std::printf("[INFO] %s: opens %d (%d), smallest %d (%d), largest %d (%d), control %d\n", test.name, opens, test.opens,
                smallest, test.minimum, largest, test.maximum, opening_extent);
    std::fflush(stdout);
  }

  // Turning parts on and off keeps a wheel dragged larger.
  panel.set_view(View::HueCube);
  panel.forget_dragged_heights();
  opened.show(make_parts({false, true, false}, C::Wheel, P::Above));
  opened.drag_to(section->height() + 40);
  const int dragged = section->height();
  const int wheel = extent();
  const int pitch = panel.channel_spin(Channel::Saturation)->y() - panel.channel_spin(Channel::Hue)->y();
  const int row = panel.channel_spin(Channel::Hue)->height();
  opened.pick("colorPanelRgbSlidersAction");
  CHECK(extent() == wheel && section->height() == dragged + 8 + 2 * pitch + row);
  opened.pick("colorPanelRgbSlidersAction");
  CHECK(extent() == wheel && section->height() == dragged);
  opened.pick("colorPanelFieldsAction");
  CHECK(extent() == wheel && section->height() < dragged);
  opened.pick("colorPanelFieldsAction");
  CHECK(extent() == wheel && section->height() == dragged);
  // Swatches in the wheel's corner cost nothing.
  opened.pick("colorPanelSwatchesAction");
  CHECK(extent() == wheel && section->height() == dragged);
  opened.pick("colorPanelSwatchesAction");
  // Under the sliders it stays that large; beside them it opens at its own size.
  opened.pick("colorPanelControlBelowAction");
  CHECK(extent() == wheel && section->height() == dragged);
  opened.pick("colorPanelControlBesideAction");
  CHECK(extent() == 156);
  // So does a part turned on in the Hue Cube quick layout keep the cube. That layout's section has a
  // fixed height and the cube takes what the number boxes leave, so where the boxes are taller (2 px
  // on macOS) it is that much lower than the 65 px it opens at beside other parts.
  panel.set_view(View::HueCube);
  opened.settle();
  const int cube_section = section->height();
  const int cube = panel.field()->height();
  opened.pick("colorPanelHsbSlidersAction");
  std::printf("[INFO] Hue Cube: cube %d px, with sliders %d px\n", cube, panel.field()->height());
  CHECK(std::abs(panel.field()->height() - cube) <= 3 && section->height() > cube_section);
  opened.pick("colorPanelHsbSlidersAction");
  CHECK(panel.field()->height() == cube && section->height() == cube_section);

  // A narrower column lowers the limit to its narrower wheel, and the section follows.
  opened.show(make_parts({false, true, false}, C::Wheel, P::Above, true, false));
  opened.drag_to(1000);
  const int default_width = opened.column->width();
  const int widest = section->height();
  opened.set_width(default_width - 50);
  CHECK(section->maximumHeight() == widest - 50 && section->height() == widest - 50);
  CHECK(panel.wheel()->width() == area_width - 50);
  opened.set_width(default_width);
  CHECK(section->maximumHeight() == widest);

  // A 32-bit document's controls go under everything and add their own height.
  opened.show(make_parts({false, true, false}, C::Wheel, P::Below));
  panel.set_view(View::HueCube);
  panel.forget_dragged_heights();
  opened.settle();
  opened.show(make_parts({false, true, false}, C::Wheel, P::Below));
  const int before_hdr = section->height();
  const int limit_before_hdr = section->maximumHeight();
  CHECK(run_script(opened.window, QStringLiteral("app.newDocument(64, 48).convertBitDepth(32);")));
  opened.settle();
  auto* hdr = panel.hdr_controls();
  CHECK(hdr->isVisible());
  const int added = hdr->height() + 6;
  std::printf("[INFO] 32-bit controls add %d px: section %d, limit %d\n", added, section->height(), section->maximumHeight());
  CHECK(section->height() == before_hdr + added && section->maximumHeight() == limit_before_hdr + added);
  CHECK(extent() == 206);
  save_widget_artifact("ui_color_panel_parts_wheel_below_32bit", *section);
  for (const auto& test : cases) {
    opened.show(test.parts);
    CHECK(print_problems(layout_problems(panel), panel, std::string(test.name) + " 32-bit") == 0);
    const auto* area = panel.findChild<QWidget*>(QStringLiteral("colorPanelParts"));
    CHECK(hdr->y() > area->geometry().bottom() && hdr->geometry().bottom() < panel.height());
  }

  // The quick layouts stay at 280 px with them, so one shortens a wheel dragged larger beside its
  // sliders, but only while it shows.
  const auto wheel_beside = make_parts({false, true, false}, C::Wheel, P::Beside, true, false);
  panel.forget_dragged_heights();
  opened.show(wheel_beside);
  const int beside_own = section->height();
  opened.drag_to(1000);
  const int beside_dragged = section->height();
  opened.pick("colorPanelViewWheelAction");
  const int quick_layout = section->height();
  opened.show(wheel_beside);
  std::printf("[INFO] 32-bit wheel beside sliders opens at %d px, dragged to %d; quick layout %d px; again %d px\n",
              beside_own, beside_dragged, quick_layout, section->height());
  CHECK(beside_own < beside_dragged && beside_dragged > 280 && quick_layout == 280);
  CHECK(section->height() == beside_dragged);
}

// GitHub issue 872: a height dragged with the cube is there again after a look at the wheel, and the
// other way round, whichever menu entries switched. A control nobody dragged opens at its own height.
void ui_color_panel_dragged_height_returns_with_its_control() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  auto& panel = *opened.panel;
  auto* section = opened.section;
  panel.hex_edit()->setText(QStringLiteral("2F7DD8"));
  CHECK(QMetaObject::invokeMethod(panel.hex_edit(), "editingFinished", Qt::DirectConnection));
  constexpr auto kGearCube = "colorPanelHueCubeAction";
  constexpr auto kGearWheel = "colorPanelWheelAction";
  constexpr auto kQuickCube = "colorPanelViewHueCubeAction";
  constexpr auto kQuickWheel = "colorPanelViewWheelAction";
  constexpr auto kQuickRgb = "colorPanelViewRgbSlidersAction";

  // The reporter's steps, on the Hue Cube quick layout.
  const int cube_own = section->height();
  opened.drag_to(262);
  save_widget_artifact("ui_color_panel_kept_height_1_cube", *section);
  opened.pick(kQuickWheel);
  const int wheel_own = section->height();
  save_widget_artifact("ui_color_panel_kept_height_2_wheel", *section);
  opened.pick(kQuickCube);
  save_widget_artifact("ui_color_panel_kept_height_3_cube", *section);
  std::printf("[INFO] Cube %d px, dragged to 262; wheel %d px; cube again %d px\n", cube_own, wheel_own, section->height());
  CHECK(cube_own == 170 && wheel_own < 262);
  CHECK(section->height() == 262);

  // Every way there and back, the wheel dragged too, larger and as small as it gets, twice around.
  // Quick Layouts > Wheel turns its sliders on, so the gear's cube comes back with them, at its size.
  struct Path {
    const char* wheel;
    const char* cube;
  };
  for (const auto& path : {Path{kQuickWheel, kQuickCube}, Path{kGearWheel, kGearCube}, Path{kQuickWheel, kGearCube},
                           Path{kGearWheel, kQuickCube}}) {
    for (const auto& [cube, wheel] : {std::pair(250, 210), std::pair(20, 275), std::pair(230, 20)}) {
      opened.pick(kQuickCube);
      opened.drag_to(cube);
      const int cube_height = section->height();
      const int field_height = panel.field()->height();
      opened.pick(path.wheel);
      opened.drag_to(wheel);
      const int wheel_height = section->height();
      for (int round = 0; round < 2; ++round) {
        opened.pick(path.cube);
        std::printf("[INFO] %s, %s: cube %d px (%d px field), again %d px (%d px); wheel %d px\n", path.wheel, path.cube,
                    cube_height, field_height, section->height(), panel.field()->height(), wheel_height);
        // Over sliders a cube beside the swatches is as high as they are at least.
        const bool sliders = panel.parts().slider_sets() > 0;
        CHECK(panel.field()->height() == (sliders ? std::max(44, field_height) : field_height));
        CHECK(sliders || section->height() == cube_height);
        CHECK(print_problems(layout_problems(panel), panel, "kept cube") == 0);
        opened.pick(path.wheel);
        CHECK(section->height() == wheel_height && panel.wheel()->isVisible());
      }
    }
  }
  // Sliders alone between them change nothing.
  opened.pick(kQuickCube);
  opened.drag_to(250);
  opened.pick(kQuickRgb);
  CHECK(section->height() < 170);
  opened.pick(kQuickWheel);
  opened.drag_to(215);
  opened.pick(kQuickRgb);
  opened.pick(kQuickCube);
  CHECK(section->height() == 250);
  opened.pick(kQuickRgb);
  opened.pick(kQuickWheel);
  CHECK(section->height() == 215);

  // Reset Panels forgets them all.
  opened.pick(kQuickCube);
  opened.drag_to(262);
  opened.pick(kQuickWheel);
  opened.drag_to(262);
  require_action(opened.window, "windowResetPanelsAction")->trigger();
  opened.settle();
  CHECK(section->height() == wheel_own);
  opened.pick(kQuickCube);
  CHECK(section->height() == cube_own);
  opened.pick(kQuickWheel);
  CHECK(section->height() == wheel_own);

  // Over or under sliders each keeps its size, past the quick layouts' limit too.
  opened.show(make_parts({false, true, false}, ColorPanelControl::Cube, ColorPanelPosition::Above));
  CHECK(panel.field()->height() == 65);
  opened.drag_to(section->height() + 80);
  const int over_sliders = section->height();
  CHECK(panel.field()->height() == 145);
  auto wheel_above = panel.parts();
  wheel_above.wheel_position = ColorPanelPosition::Above;
  wheel_above.control = ColorPanelControl::Wheel;
  opened.show(wheel_above);
  CHECK(panel.wheel()->width() == 206);
  opened.drag_to(section->height() + 60);
  const int wheel_over_sliders = section->height();
  CHECK(panel.wheel()->width() == 266 && wheel_over_sliders > 280);
  opened.pick(kGearCube);
  CHECK(section->height() == over_sliders);
  opened.pick(kGearWheel);
  CHECK(section->height() == wheel_over_sliders);

  // Below its sliders the wheel is as large as above them; beside them it has a height of its own.
  opened.pick("colorPanelControlBelowAction");
  CHECK(panel.wheel()->width() == 266 && section->height() == wheel_over_sliders);
  opened.pick("colorPanelControlBesideAction");
  CHECK(section->height() == wheel_own);
  opened.drag_to(270);
  opened.pick("colorPanelControlAboveAction");
  CHECK(panel.wheel()->width() == 266 && section->height() == wheel_over_sliders);
  opened.pick("colorPanelControlBesideAction");
  CHECK(section->height() == 270);

  // The cube comes back at its size also with other parts than it was left with.
  opened.pick("colorPanelRgbSlidersAction");
  opened.pick(kGearCube);
  CHECK(panel.field()->height() == 145 && section->height() > over_sliders);
  opened.pick("colorPanelRgbSlidersAction");
  CHECK(section->height() == over_sliders);
  opened.pick(kQuickCube);
  CHECK(panel.field()->height() == 145);

  // Upright sliders alone have a height to keep as well, and lying ones have none.
  const auto upright = make_parts({false, true, false}, ColorPanelControl::None, ColorPanelPosition::Above, true, true,
                                  ColorPanelOrientation::Vertical);
  opened.show(upright);
  const int upright_own = section->height();
  opened.drag_to(upright_own + 60);
  opened.pick(kGearWheel);
  opened.pick("colorPanelNoControlAction");
  CHECK(section->height() == upright_own + 60);
  opened.pick("colorPanelHorizontalSlidersAction");
  opened.pick("colorPanelVerticalSlidersAction");
  CHECK(section->height() == upright_own + 60);
  opened.pick("colorPanelHorizontalSlidersAction");
  opened.pick(kQuickCube);

  // Dragged back to where it opens, it is one nobody dragged. Taller number boxes take 2 px of it on
  // macOS (ui_color_panel_heights_follow_the_parts).
  opened.drag_to(cube_own);
  opened.pick("colorPanelHsbSlidersAction");
  CHECK(std::abs(panel.field()->height() - 65) <= 3);
}

// On a screen too short for everything on, the window still fits: the panel scrolls.
void ui_color_panel_everything_on_fits_a_short_screen() {
  SettingsGroupRestorer panel_settings(QStringLiteral("colorPanel"));
  PanelWindow opened;
  constexpr int kShortScreen = 700;
  MainWindowTestAccess::set_available_window_height(opened.window, kShortScreen);
  opened.window.resize(1300, kShortScreen);
  opened.settle();
  opened.show(make_parts({true, true, true}, ColorPanelControl::Wheel, ColorPanelPosition::Above));
  std::printf("[INFO] Window %d px tall, minimum %d; section %d px, panel %d px\n", opened.window.height(),
              opened.window.minimumSizeHint().height(), opened.section->height(), opened.panel->height());
  CHECK(opened.window.height() <= kShortScreen);
  CHECK(opened.window.minimumSizeHint().height() <= kShortScreen);
  CHECK(opened.panel->height() >= opened.panel->minimumSizeHint().height());
  CHECK(print_problems(layout_problems(*opened.panel), *opened.panel, "short screen") == 0);
  save_widget_artifact("ui_color_panel_parts_short_screen", *opened.column);
  // Back to a small layout, the section fits it again.
  opened.panel->set_view(View::RgbSliders);
  opened.settle();
  CHECK(opened.window.height() <= kShortScreen);
  CHECK(opened.section->height() < 170);
}

}  // namespace

std::vector<patchy::test::TestCase> color_panel_layout_tests() {
  return {
      {"ui_color_panel_saved_views_open_unchanged", ui_color_panel_saved_views_open_unchanged},
      {"ui_color_panel_saved_parts_open_at_their_height", ui_color_panel_saved_parts_open_at_their_height},
      {"ui_color_panel_settings_menu_states", ui_color_panel_settings_menu_states},
      {"ui_color_panel_parts_survive_a_restart", ui_color_panel_parts_survive_a_restart},
      {"ui_color_panel_tall_height_survives_a_restart", ui_color_panel_tall_height_survives_a_restart},
      {"ui_color_panel_layout_holds_at_every_width", ui_color_panel_layout_holds_at_every_width},
      {"ui_color_panel_parts_share_one_grid", ui_color_panel_parts_share_one_grid},
      {"ui_color_panel_vertical_block_is_as_wide_as_the_ring", ui_color_panel_vertical_block_is_as_wide_as_the_ring},
      {"ui_color_panel_swatches_stay_in_the_top_left_corner", ui_color_panel_swatches_stay_in_the_top_left_corner},
      {"ui_color_panel_vertical_sliders_are_centered_beside_the_swatches",
       ui_color_panel_vertical_sliders_are_centered_beside_the_swatches},
      {"ui_color_panel_brightness_is_labeled_v", ui_color_panel_brightness_is_labeled_v},
      {"ui_color_panel_every_horizontal_combination_fits", ui_color_panel_every_horizontal_combination_fits},
      {"ui_color_panel_every_vertical_combination_fits", ui_color_panel_every_vertical_combination_fits},
      {"ui_color_panel_numbers_fit_in_every_language_and_theme",
       ui_color_panel_numbers_fit_in_every_language_and_theme},
      {"ui_color_panel_vertical_never_opens_taller", ui_color_panel_vertical_never_opens_taller},
      {"ui_color_panel_orientation_switch_keeps_the_panel_low", ui_color_panel_orientation_switch_keeps_the_panel_low},
      {"ui_color_panel_vertical_sliders_set_foreground", ui_color_panel_vertical_sliders_set_foreground},
      {"ui_color_panel_everything_on_drag_keeps_per_move_work_small",
       ui_color_panel_everything_on_drag_keeps_per_move_work_small},
      {"ui_color_panel_vertical_sliders_wrap_whole_sets", ui_color_panel_vertical_sliders_wrap_whole_sets},
      {"ui_color_panel_heights_follow_the_parts", ui_color_panel_heights_follow_the_parts},
      {"ui_color_panel_dragged_height_returns_with_its_control",
       ui_color_panel_dragged_height_returns_with_its_control},
      {"ui_color_panel_everything_on_fits_a_short_screen", ui_color_panel_everything_on_fits_a_short_screen},
  };
}
