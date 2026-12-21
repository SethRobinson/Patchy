#include "ui/curved_slider.hpp"
#include "ui/app_settings.hpp"
#include <QStatusBar>

#include "ui/canvas_widget.hpp"
#include "core/smart_object.hpp"
#include "ui/filter_parameter_panel.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/image_document_io.hpp"
#include "ui/liquify_dialog.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/theme_palette.hpp"
#include "ui/transparency_checkerboard.hpp"
#include "ui/edit_conversions.hpp"
#include "ui/main_window.hpp"
#include "ui/zoomable_image_preview.hpp"
#include "filters/builtin_filters.hpp"
#include "test_harness.hpp"
#include <QAction>
#include <QApplication>
#include <QBrush>
#include <QPixmap>
#include <QTransform>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLinearGradient>
#include <QList>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScopeGuard>
#include <QSpinBox>
#include <QStringList>
#include <QSlider>
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QWheelEvent>
#include <QWidget>
#include <set>
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <cmath>
#include <cstdio>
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

namespace {

using namespace patchy::test::ui;

struct ExpectedFilterParameter {
  const char* key;
  const char* object_name;
  double minimum;
  double maximum;
  double default_value;
  patchy::FilterParameterUnit unit;
  patchy::FilterSpatialScale spatial_scale{patchy::FilterSpatialScale::None};
  patchy::FilterParameterKind kind{patchy::FilterParameterKind::Integer};
  double step{1.0};
  patchy::FilterParameterPresentation presentation{
      patchy::FilterParameterPresentation::Standard};
};

struct ExpectedFilterCatalogEntry {
  const char* id;
  patchy::FilterCategory category;
  bool adjustment_only;
  std::vector<ExpectedFilterParameter> parameters;
};

const std::vector<ExpectedFilterCatalogEntry>& expected_filter_catalog() {
  using Category = patchy::FilterCategory;
  using Kind = patchy::FilterParameterKind;
  using Presentation = patchy::FilterParameterPresentation;
  using Scale = patchy::FilterSpatialScale;
  using Unit = patchy::FilterParameterUnit;
  static const std::vector<ExpectedFilterCatalogEntry> expected = {
      {"patchy.filters.invert", Category::Adjustment, true,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.brightness_contrast", Category::Adjustment, true,
       {{"brightness", "filterBrightness", -100, 100, 0, Unit::None},
        {"contrast", "filterContrast", -100, 100, 0, Unit::Percent}}},
      {"patchy.filters.grayscale", Category::Adjustment, true,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.desaturate", Category::Adjustment, true,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.auto_tone", Category::Adjustment, true,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.auto_contrast", Category::Adjustment, true,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.auto_color", Category::Adjustment, true,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.soft_glow", Category::PhotoLooks, false,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.punchy_color", Category::PhotoLooks, false,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.noir", Category::PhotoLooks, false,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.cinematic_matte", Category::PhotoLooks, false,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.vintage_fade", Category::PhotoLooks, false,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.sepia", Category::PhotoLooks, false,
       {{"amount", "filterAmount", 0, 100, 100, Unit::Percent}}},
      {"patchy.filters.threshold", Category::Adjustment, true,
       {{"threshold", "filterThreshold", 0, 255, 128, Unit::None}}},
      {"patchy.filters.posterize", Category::Adjustment, true,
       {{"levels", "filterLevels", 2, 255, 4, Unit::None}}},
      {"patchy.filters.box_blur", Category::Blur, false,
       {{"radius", "filterRadius", 1, 2000, 1, Unit::Pixels, Scale::Pixels}}},
      {"patchy.filters.sharpen", Category::Sharpen, false,
       {{"amount", "filterAmount", 0, 300, 100, Unit::Percent}}},
      {"patchy.filters.unsharp_mask",
       Category::Sharpen,
       false,
       {{"amount", "filterAmount", 1, 500, 150, Unit::Percent},
        {"radius", "filterRadius", 0.1, 1000, 2, Unit::Pixels, Scale::Pixels,
         Kind::Double, 0.1},
        {"threshold", "filterThreshold", 0, 255, 8, Unit::None}}},
      {"patchy.filters.gaussian_blur", Category::Blur, false,
       {{"radius", "filterRadius", 0.1, 1000, 2, Unit::Pixels, Scale::Pixels,
         Kind::Double, 0.1}}},
      {"patchy.filters.motion_blur",
       Category::Blur,
       false,
       {{"angle", "filterAngle", -360, 360, 0, Unit::Degrees, Scale::None,
         Kind::Integer, 1.0, Presentation::Angle},
        {"distance", "filterDistance", 1, 2000, 12, Unit::Pixels,
         Scale::Pixels}}},
      {"patchy.filters.radial_blur",
       Category::Blur,
       false,
       {{"amount", "filterAmount", 0, 100, 35, Unit::Percent},
        {"samples", "filterSamples", 4, 32, 16, Unit::None},
        {"center_x", "filterCenterX", 0, 100, 50, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterXPercent},
        {"center_y", "filterCenterY", 0, 100, 50, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterYPercent}}},
      {"patchy.filters.edge_detect", Category::Stylize, false,
       {{"strength", "filterStrength", 0, 300, 100, Unit::Percent}}},
      {"patchy.filters.emboss", Category::Stylize, false,
       {{"angle", "filterAngle", -360, 360, 135, Unit::Degrees, Scale::None,
         Kind::Integer, 1.0, Presentation::Angle},
        {"height", "filterHeight", 1, 100, 2, Unit::Pixels, Scale::Pixels},
        {"amount", "filterDepth", 0, 500, 100, Unit::Percent}}},
      {"patchy.filters.glowing_edges", Category::Stylize, false,
       {{"edge_width", "filterEdgeWidth", 1, 12, 2, Unit::Pixels, Scale::Pixels},
        {"brightness", "filterBrightness", 0, 300, 140, Unit::Percent},
        {"smoothness", "filterSmoothness", 0, 12, 2, Unit::Pixels, Scale::Pixels}}},
      {"patchy.filters.twirl", Category::Distort, false,
       {{"angle", "filterAngle", -720, 720, 180, Unit::Degrees, Scale::None,
         Kind::Integer, 1.0, Presentation::Angle},
        {"radius", "filterRadius", 1, 100, 100, Unit::Percent, Scale::None,
         Kind::Integer, 1.0, Presentation::EffectRadiusPercent},
        {"center_x", "filterCenterX", 0, 100, 50, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterXPercent},
        {"center_y", "filterCenterY", 0, 100, 50, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterYPercent}}},
      {"patchy.filters.wave", Category::Distort, false,
       {{"amplitude", "filterAmplitude", 0, 999, 12, Unit::Pixels, Scale::Pixels,
         Kind::Integer, 1.0, Presentation::WaveAmplitude},
        {"wavelength", "filterWavelength", 4, 999, 48, Unit::Pixels, Scale::Pixels,
         Kind::Integer, 1.0, Presentation::WaveWavelength},
        {"phase", "filterPhase", 0, 360, 0, Unit::Degrees, Scale::None,
         Kind::Integer, 1.0, Presentation::WavePhase}}},
      {"patchy.filters.pinch_bloat", Category::Distort, false,
       {{"amount", "filterAmount", -100, 100, 35, Unit::Percent},
        {"radius", "filterRadius", 1, 100, 100, Unit::Percent, Scale::None,
         Kind::Integer, 1.0, Presentation::EffectRadiusPercent},
        {"center_x", "filterCenterX", 0, 100, 50, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterXPercent},
        {"center_y", "filterCenterY", 0, 100, 50, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterYPercent}}},
      {"patchy.filters.clouds", Category::Render, false,
       {{"scale", "filterScale", 12, 512, 96, Unit::Pixels, Scale::Pixels},
        {"detail", "filterDetail", 1, 8, 6, Unit::None},
        {"contrast", "filterContrast", 0, 100, 40, Unit::Percent},
        {"seed", "filterSeed", 1, 9999, 1, Unit::None, Scale::None,
         Kind::Integer, 1.0, Presentation::RandomSeed}}},
      {"patchy.filters.pixelate", Category::Pixelate, false,
       {{"block_size", "filterBlockSize", 2, 200, 4, Unit::Pixels, Scale::Pixels}}},
      {"patchy.filters.color_halftone", Category::Pixelate, false,
       {{"cell_size", "filterCellSize", 4, 127, 10, Unit::Pixels, Scale::Pixels},
        {"intensity", "filterIntensity", 0, 100, 75, Unit::Percent},
        {"contrast", "filterContrast", 0, 100, 60, Unit::Percent}}},
      {"patchy.filters.film_grain", Category::Noise, false,
       {{"amount", "filterAmount", 0, 100, 50, Unit::Percent}}},
      {"patchy.filters.add_noise", Category::Noise, false,
       {{"amount", "filterAmount", 0.1, 400, 12.5, Unit::Percent,
         Scale::None, Kind::Double, 0.1},
        {"distribution", "filterDistribution", 0, 0, 0, Unit::None,
         Scale::None, Kind::Option},
        {"monochromatic", "filterMonochromatic", 0, 0, 0, Unit::None,
         Scale::None, Kind::Boolean},
        {"seed", "filterSeed", 0, 999999999, 1, Unit::None, Scale::None,
         Kind::Integer, 1.0, Presentation::RandomSeed}}},
      {"patchy.filters.vignette", Category::PhotoLooks, false,
       {{"strength", "filterStrength", 0, 100, 55, Unit::Percent},
        {"center_x", "filterCenterX", 0, 100, 50, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterXPercent},
        {"center_y", "filterCenterY", 0, 100, 50, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterYPercent}}},
      {"patchy.filters.high_pass", Category::Sharpen, false,
       {{"radius", "filterRadius", 0.1, 1000, 10, Unit::Pixels, Scale::Pixels,
         Kind::Double, 0.1}}},
      {"patchy.filters.median", Category::Noise, false,
       {{"radius", "filterRadius", 1, 500, 1, Unit::Pixels, Scale::Pixels,
         Kind::Double, 0.01}}},
      {"patchy.filters.dust_and_scratches", Category::Noise, false,
       {{"radius", "filterRadius", 1, 500, 1, Unit::Pixels, Scale::Pixels},
        {"threshold", "filterThreshold", 0, 255, 0, Unit::None}}},
      {"patchy.filters.surface_blur", Category::Blur, false,
       {{"radius", "filterRadius", 1, 100, 5, Unit::Pixels, Scale::Pixels,
         Kind::Double, 0.01},
        {"threshold", "filterThreshold", 2, 255, 15, Unit::None}}},
      {"patchy.filters.lens_blur", Category::Blur, false,
       {{"radius", "filterRadius", 0, 100, 15, Unit::Pixels, Scale::Pixels,
         Kind::Double, 0.1},
        {"blades", "filterBlades", 3, 8, 6, Unit::None},
        {"blade_curvature", "filterBladeCurvature", 0, 100, 50,
         Unit::Percent},
        {"rotation", "filterRotation", -180, 180, 0, Unit::Degrees,
         Scale::None, Kind::Integer, 1.0, Presentation::Angle}}},
      {"patchy.filters.iris_blur", Category::Blur, false,
       {{"blur", "filterBlur", 0, 500, 15, Unit::Pixels, Scale::Pixels,
         Kind::Double, 0.1},
        {"center_x", "filterCenterX", 0, 100, 50, Unit::Percent,
         Scale::None, Kind::Double, 0.1, Presentation::CenterXPercent},
        {"center_y", "filterCenterY", 0, 100, 50, Unit::Percent,
         Scale::None, Kind::Double, 0.1, Presentation::CenterYPercent},
        {"angle", "filterAngle", -180, 180, 0, Unit::Degrees, Scale::None,
         Kind::Integer, 1.0, Presentation::Angle},
        {"iris_width", "filterIrisWidth", 1, 200, 50, Unit::Percent,
         Scale::None, Kind::Double, 0.1, Presentation::IrisWidthPercent},
        {"iris_height", "filterIrisHeight", 1, 200, 40, Unit::Percent,
         Scale::None, Kind::Double, 0.1, Presentation::IrisHeightPercent},
        {"focus", "filterFocus", 0, 100, 50, Unit::Percent, Scale::None,
         Kind::Double, 0.1}}},
      {"patchy.filters.tilt_shift_blur", Category::Blur, false,
       {{"blur", "filterBlur", 0, 500, 15, Unit::Pixels, Scale::Pixels,
         Kind::Double, 0.1},
        {"center_x", "filterCenterX", 0, 100, 50, Unit::Percent,
         Scale::None, Kind::Double, 0.1, Presentation::CenterXPercent},
        {"center_y", "filterCenterY", 0, 100, 50, Unit::Percent,
         Scale::None, Kind::Double, 0.1, Presentation::CenterYPercent},
        {"angle", "filterAngle", -180, 180, 0, Unit::Degrees, Scale::None,
         Kind::Integer, 1.0, Presentation::Angle},
        {"focus_half_width", "filterFocusHalfWidth", 0, 100, 10,
         Unit::Percent, Scale::None, Kind::Double, 0.1,
         Presentation::TiltFocusHalfWidthPercent},
        {"transition_width", "filterTransitionWidth", 0, 100, 20,
         Unit::Percent, Scale::None, Kind::Double, 0.1,
         Presentation::TiltTransitionWidthPercent}}},
      {"patchy.filters.plastic_wrap", Category::Artistic, false,
       {{"highlight_strength", "filterHighlightStrength", 0, 20, 9,
         Unit::None},
        {"detail", "filterDetail", 1, 15, 7, Unit::None},
        {"smoothness", "filterSmoothness", 1, 15, 5, Unit::None}}},
      {"patchy.filters.blur", Category::Blur, false, {}},
      {"patchy.filters.blur_more", Category::Blur, false, {}},
      {"patchy.filters.average", Category::Blur, false, {}},
      {"patchy.filters.sharpen_more", Category::Sharpen, false, {}},
      {"patchy.filters.sharpen_edges", Category::Sharpen, false, {}},
      // GitHub issue 496.
      {"patchy.filters.diffuse", Category::Stylize, false,
       {{"mode", "filterMode", 0, 0, 0, Unit::None, Scale::None, Kind::Option}}},
      {"patchy.filters.extrude", Category::Stylize, false,
       {{"type", "filterBlockShape", 0, 0, 0, Unit::None, Scale::None,
         Kind::Option},
        {"size", "filterSize", 2, 255, 30, Unit::Pixels, Scale::Pixels},
        {"depth", "filterDepth", 1, 255, 30, Unit::Pixels, Scale::Pixels},
        {"heights", "filterHeights", 0, 0, 0, Unit::None, Scale::None,
         Kind::Option},
        {"solid_front", "filterSolidFront", 0, 0, 0, Unit::None, Scale::None,
         Kind::Boolean},
        {"seed", "filterSeed", 1, 9999, 1, Unit::None, Scale::None,
         Kind::Integer, 1.0, Presentation::RandomSeed}}},
      {"patchy.filters.find_edges", Category::Stylize, false, {}},
      {"patchy.filters.solarize", Category::Stylize, false, {}},
      {"patchy.filters.tiles", Category::Stylize, false,
       {{"count", "filterTileCount", 1, 99, 10, Unit::None},
        {"max_offset", "filterMaximumOffset", 1, 99, 10, Unit::Percent},
        {"fill", "filterFill", 0, 0, 0, Unit::None, Scale::None, Kind::Option},
        {"seed", "filterSeed", 1, 9999, 1, Unit::None, Scale::None,
         Kind::Integer, 1.0, Presentation::RandomSeed}}},
      {"patchy.filters.trace_contour", Category::Stylize, false,
       {{"level", "filterLevel", 0, 255, 128, Unit::None},
        {"edge", "filterEdge", 0, 0, 0, Unit::None, Scale::None, Kind::Option}}},
      {"patchy.filters.wind", Category::Stylize, false,
       {{"method", "filterMethod", 0, 0, 0, Unit::None, Scale::None,
         Kind::Option},
        {"direction", "filterDirection", 0, 0, 0, Unit::None, Scale::None,
         Kind::Option},
        {"angle", "filterAngle", 0, 360, 180, Unit::Degrees, Scale::None,
         Kind::Integer, 1.0, Presentation::Angle},
        {"length", "filterLength", 1, 200, 40, Unit::Pixels, Scale::Pixels}}},
      {"patchy.filters.difference_clouds", Category::Render, false,
       {{"scale", "filterScale", 12, 512, 96, Unit::Pixels, Scale::Pixels},
        {"detail", "filterDetail", 1, 8, 6, Unit::None},
        {"contrast", "filterContrast", 0, 100, 40, Unit::Percent},
        {"seed", "filterSeed", 1, 9999, 1, Unit::None, Scale::None,
         Kind::Integer, 1.0, Presentation::RandomSeed}}},
      {"patchy.filters.fibers", Category::Render, false,
       {{"variance", "filterVariance", 1, 64, 16, Unit::None},
        {"strength", "filterStrength", 1, 64, 4, Unit::None}}},
      {"patchy.filters.flame", Category::Render, false,
       {{"colors", "filterFlameColors", 0, 0, 0, Unit::None, Scale::None,
         Kind::Option},
        {"mode", "filterFlameMode", 0, 0, 0, Unit::None, Scale::None,
         Kind::Option},
        {"rise", "filterFlameRise", 0, 0, 0, Unit::None, Scale::None,
         Kind::Option},
        {"length", "filterLength", 5, 100, 40, Unit::Percent},
        {"width", "filterWidth", 1, 100, 60, Unit::Percent},
        {"turbulence", "filterTurbulence", 0, 100, 50, Unit::Percent},
        {"flicker", "filterFlicker", 10, 400, 100, Unit::Percent},
        {"density", "filterDensity", 10, 400, 100, Unit::Percent},
        {"lean", "filterLean", -60, 60, 0, Unit::Degrees},
        {"core", "filterCore", 0, 200, 100, Unit::Percent},
        {"glow", "filterGlow", 0, 200, 100, Unit::Percent},
        {"smoke", "filterSmoke", 0, 200, 100, Unit::Percent},
        {"sparks", "filterSparks", 0, 200, 100, Unit::Percent},
        {"opacity", "filterOpacity", 0, 100, 100, Unit::Percent},
        {"seed", "filterSeed", 1, 9999, 1, Unit::None, Scale::None,
         Kind::Integer, 1.0, Presentation::RandomSeed},
        {"center_x", "filterCenterX", 0, 100, 50, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterXPercent},
        {"center_y", "filterCenterY", 0, 100, 100, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterYPercent}}},
      {"patchy.filters.lens_flare", Category::Render, false,
       {{"lens", "filterFlareType", 0, 0, 0, Unit::None, Scale::None,
         Kind::Option},
        {"brightness", "filterBrightness", 10, 300, 100, Unit::Percent},
        {"center_x", "filterCenterX", 0, 100, 30, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterXPercent},
        {"center_y", "filterCenterY", 0, 100, 30, Unit::Percent, Scale::None,
         Kind::Double, 0.1, Presentation::CenterYPercent}}},
  };
  return expected;
}

QStringList filter_action_object_names(const QMenu& menu) {
  QStringList result;
  for (const auto* action : menu.actions()) {
    if (!action->isSeparator() && action->menu() == nullptr &&
        action->objectName().startsWith(QStringLiteral("filterAction_"))) {
      result.append(action->objectName());
    }
  }
  return result;
}

void ui_filter_catalog_and_menu_contracts_are_stable() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto& expected = expected_filter_catalog();
  CHECK(registry.filters().size() == expected.size());
  for (std::size_t filter_index = 0; filter_index < expected.size(); ++filter_index) {
    const auto& actual_filter = registry.filters()[filter_index];
    const auto& expected_filter = expected[filter_index];
    CHECK(actual_filter.identifier == expected_filter.id);
    CHECK(actual_filter.catalog.category == expected_filter.category);
    CHECK(actual_filter.catalog.adjustment_only == expected_filter.adjustment_only);
    // The generative Render filters fill the canvas.
    CHECK(actual_filter.catalog.fills_entire_canvas ==
          (actual_filter.identifier == "patchy.filters.clouds" ||
           actual_filter.identifier == "patchy.filters.difference_clouds" ||
           actual_filter.identifier == "patchy.filters.fibers" ||
           actual_filter.identifier == "patchy.filters.flame" ||
           actual_filter.identifier == "patchy.filters.lens_flare"));
    CHECK(actual_filter.catalog.schema_version == 1U);
    CHECK(actual_filter.catalog.parameters.size() == expected_filter.parameters.size());
    CHECK(static_cast<bool>(actual_filter.catalog.execute));
    const auto dialog_spec = patchy::ui::filter_dialog_spec_for(actual_filter);
    CHECK(dialog_spec.identifier == QString::fromLatin1(expected_filter.id));
    CHECK(dialog_spec.schema_version == 1U);
    CHECK(!dialog_spec.display_name.isEmpty());
    CHECK(dialog_spec.controls.size() == expected_filter.parameters.size());
    for (std::size_t parameter_index = 0; parameter_index < expected_filter.parameters.size(); ++parameter_index) {
      const auto& actual = actual_filter.catalog.parameters[parameter_index];
      const auto& wanted = expected_filter.parameters[parameter_index];
      CHECK(actual.key == wanted.key);
      CHECK(actual.control_object_name == wanted.object_name);
      CHECK(actual.kind == wanted.kind);
      if (wanted.kind == patchy::FilterParameterKind::Integer) {
        const auto* default_value = std::get_if<std::int64_t>(&actual.default_value);
        CHECK(default_value != nullptr);
        CHECK(static_cast<double>(*default_value) == wanted.default_value);
      } else if (wanted.kind == patchy::FilterParameterKind::Double) {
        const auto* default_value = std::get_if<double>(&actual.default_value);
        CHECK(default_value != nullptr);
        CHECK(std::abs(*default_value - wanted.default_value) < 0.000001);
      }
      const auto& control = dialog_spec.controls[parameter_index];
      CHECK(control.parameter_key == wanted.key);
      CHECK(control.object_name == QString::fromLatin1(wanted.object_name));
      CHECK(control.kind == wanted.kind);
      CHECK(control.presentation == wanted.presentation);
      CHECK(!control.label.isEmpty());
      // Option and Boolean parameters carry no numeric range; their controls
      // are a combo box and a check box.
      if (wanted.kind == patchy::FilterParameterKind::Option ||
          wanted.kind == patchy::FilterParameterKind::Boolean) {
        CHECK(!actual.minimum.has_value());
        CHECK(!actual.maximum.has_value());
        if (wanted.kind == patchy::FilterParameterKind::Option) {
          CHECK(!actual.options.empty());
          CHECK(control.options.size() == actual.options.size());
          CHECK(std::get_if<std::string>(&actual.default_value) != nullptr);
        } else {
          CHECK(std::get_if<bool>(&actual.default_value) != nullptr);
        }
        CHECK(actual.unit == wanted.unit);
        CHECK(actual.spatial_scale == wanted.spatial_scale);
        CHECK(actual.display_name.empty() == false);
        continue;
      }
      CHECK(actual.minimum.has_value());
      CHECK(actual.maximum.has_value());
      CHECK(*actual.minimum == wanted.minimum);
      CHECK(*actual.maximum == wanted.maximum);
      CHECK(std::abs(actual.step.value_or(1.0) - wanted.step) < 0.000001);
      CHECK(actual.unit == wanted.unit);
      CHECK(actual.spatial_scale == wanted.spatial_scale);
      CHECK(actual.presentation == wanted.presentation);
      CHECK(actual.display_name.empty() == false);

      const auto practical_minimum =
          actual.practical_minimum.value_or(wanted.minimum);
      const auto practical_maximum =
          actual.practical_maximum.value_or(wanted.maximum);
      CHECK(control.minimum ==
            static_cast<int>(std::lround(practical_minimum)));
      CHECK(control.maximum ==
            static_cast<int>(std::lround(practical_maximum)));
      CHECK(control.value == static_cast<int>(std::lround(wanted.default_value)));
      CHECK(control.typed_minimum.has_value());
      CHECK(control.typed_maximum.has_value());
      CHECK(*control.typed_minimum == wanted.minimum);
      CHECK(*control.typed_maximum == wanted.maximum);
      CHECK(std::abs(control.step.value_or(1.0) - wanted.step) < 0.000001);
      if (actual_filter.identifier == "patchy.filters.high_pass" &&
          actual.key == "radius") {
        CHECK(actual.practical_minimum == 0.1);
        CHECK(actual.practical_maximum == 100.0);
      } else if (actual_filter.identifier ==
                     "patchy.filters.surface_blur" &&
                 actual.key == "radius") {
        CHECK(actual.practical_minimum == 1.0);
        CHECK(actual.practical_maximum == 25.0);
      } else if ((actual_filter.identifier == "patchy.filters.lens_blur" &&
                  actual.key == "radius") ||
                 (actual_filter.identifier == "patchy.filters.iris_blur" &&
                  actual.key == "blur")) {
        CHECK(actual.practical_minimum == 0.0);
        CHECK(actual.practical_maximum == 50.0);
      } else if (actual_filter.identifier == "patchy.filters.unsharp_mask" &&
                 actual.key == "radius") {
        CHECK(actual.practical_minimum == 0.1);
        CHECK(actual.practical_maximum == 100.0);
      } else if (actual_filter.identifier == "patchy.filters.motion_blur" &&
                 actual.key == "angle") {
        CHECK(actual.practical_minimum == -180.0);
        CHECK(actual.practical_maximum == 180.0);
      } else if (actual_filter.identifier == "patchy.filters.motion_blur" &&
                 actual.key == "distance") {
        CHECK(actual.practical_minimum == 1.0);
        CHECK(actual.practical_maximum == 64.0);
      } else if (actual_filter.identifier == "patchy.filters.tilt_shift_blur" &&
                 actual.key == "blur") {
        CHECK(actual.practical_minimum == 0.0);
        CHECK(actual.practical_maximum == 50.0);
      } else if (actual_filter.identifier == "patchy.filters.emboss" &&
                 actual.key == "angle") {
        CHECK(actual.practical_minimum == -180.0);
        CHECK(actual.practical_maximum == 180.0);
      } else if (actual_filter.identifier == "patchy.filters.emboss" &&
                 actual.key == "height") {
        CHECK(actual.practical_minimum == 1.0);
        CHECK(actual.practical_maximum == 24.0);
      } else if (actual_filter.identifier == "patchy.filters.emboss" &&
                 actual.key == "amount") {
        CHECK(actual.practical_minimum == 0.0);
        CHECK(actual.practical_maximum == 300.0);
      } else if (actual_filter.identifier == "patchy.filters.box_blur" &&
                 actual.key == "radius") {
        CHECK(actual.practical_minimum == 1.0);
        CHECK(actual.practical_maximum == 100.0);
      } else if (actual_filter.identifier == "patchy.filters.gaussian_blur" &&
                 actual.key == "radius") {
        CHECK(actual.practical_minimum == 0.1);
        CHECK(actual.practical_maximum == 100.0);
      } else if (actual_filter.identifier == "patchy.filters.add_noise" &&
                 actual.key == "amount") {
        CHECK(actual.practical_minimum == 0.1);
        CHECK(actual.practical_maximum == 100.0);
      } else {
        CHECK(!actual.practical_minimum.has_value());
        CHECK(!actual.practical_maximum.has_value());
      }
    }
  }

  patchy::ui::MainWindow window;
  show_window(window);
  auto* filter_menu = window.findChild<QMenu*>(QStringLiteral("filterMenu"));
  CHECK(filter_menu != nullptr);
  auto* last_filter_action = require_action(window, "filterLastFilterAction");
  auto* convert_action =
      require_action(window, "filterConvertForSmartFiltersAction");
  auto* gallery_action = require_action(window, "filterGalleryAction");
  auto* camera_raw_filter_action = require_action(window, "filterCameraRawFilterAction");
  auto* liquify_action = require_action(window, "filterLiquifyAction");
  CHECK(convert_action->property("patchy.channelViewBlocked").toBool());
  CHECK(gallery_action->property("patchy.channelViewBlocked").toBool());
  CHECK(liquify_action->property("patchy.channelViewBlocked").toBool());
  CHECK(!filter_menu->actions().isEmpty());
  // Photoshop's order: Last Filter, then Convert for Smart Filters, each in its own group.
  CHECK(filter_menu->actions().size() >= 9);
  CHECK(filter_menu->actions().front() == last_filter_action);
  CHECK(filter_menu->actions()[1]->isSeparator());
  CHECK(filter_menu->actions()[2] == convert_action);
  CHECK(filter_menu->actions()[3]->isSeparator());
  CHECK(filter_menu->actions()[4] == gallery_action);
  CHECK(filter_menu->actions()[5] == camera_raw_filter_action);
  CHECK(filter_menu->actions()[6] == liquify_action);
  CHECK(filter_menu->actions()[7] == require_action(window, "filterPerspectivePlanesAction"));
  CHECK(filter_menu->actions()[8]->isSeparator());
  const auto* convert_command = window.hotkey_registry().find_command(
      QStringLiteral("filter.convert_for_smart_filters"));
  CHECK(convert_command != nullptr);
  CHECK(convert_command->action == convert_action);
  CHECK(convert_command->default_shortcuts.isEmpty());
  CHECK(convert_action->shortcuts().isEmpty());
  const auto* gallery_command = window.hotkey_registry().find_command(QStringLiteral("filter.gallery"));
  CHECK(gallery_command != nullptr);
  CHECK(gallery_command->action == gallery_action);
  CHECK(gallery_command->default_shortcuts.isEmpty());
  CHECK(gallery_action->shortcuts().isEmpty());
  const auto* liquify_command = window.hotkey_registry().find_command(
      QStringLiteral("filter.liquify"));
  CHECK(liquify_command != nullptr);
  CHECK(liquify_command->action == liquify_action);
  CHECK(liquify_command->default_shortcuts ==
        QList<QKeySequence>{QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_X)});
  struct ExpectedMenu {
    const char* object_name;
    QStringList action_object_names;
  };
  const std::array<ExpectedMenu, 9> expected_menus = {{
      {"filterPhotoLooksMenu",
       {QStringLiteral("filterAction_patchy_filters_soft_glow"),
        QStringLiteral("filterAction_patchy_filters_punchy_color"),
        QStringLiteral("filterAction_patchy_filters_noir"),
        QStringLiteral("filterAction_patchy_filters_cinematic_matte"),
        QStringLiteral("filterAction_patchy_filters_vintage_fade"),
        QStringLiteral("filterAction_patchy_filters_sepia"),
        QStringLiteral("filterAction_patchy_filters_vignette")}},
      {"filterBlurMenu",
       {QStringLiteral("filterAction_patchy_filters_box_blur"),
        QStringLiteral("filterAction_patchy_filters_gaussian_blur"),
        QStringLiteral("filterAction_patchy_filters_motion_blur"),
        QStringLiteral("filterAction_patchy_filters_radial_blur"),
        QStringLiteral("filterAction_patchy_filters_surface_blur"),
        QStringLiteral("filterAction_patchy_filters_lens_blur"),
        QStringLiteral("filterAction_patchy_filters_iris_blur"),
        QStringLiteral("filterAction_patchy_filters_tilt_shift_blur"),
        QStringLiteral("filterAction_patchy_filters_blur"),
        QStringLiteral("filterAction_patchy_filters_blur_more"),
        QStringLiteral("filterAction_patchy_filters_average")}},
      {"filterSharpenMenu",
       {QStringLiteral("filterAction_patchy_filters_sharpen"),
        QStringLiteral("filterAction_patchy_filters_unsharp_mask"),
        QStringLiteral("filterAction_patchy_filters_high_pass"),
        QStringLiteral("filterAction_patchy_filters_sharpen_more"),
        QStringLiteral("filterAction_patchy_filters_sharpen_edges")}},
      {"filterDistortMenu",
       {QStringLiteral("filterAction_patchy_filters_twirl"), QStringLiteral("filterAction_patchy_filters_wave"),
        QStringLiteral("filterAction_patchy_filters_pinch_bloat")}},
      {"filterNoiseMenu",
       {QStringLiteral("filterAction_patchy_filters_film_grain"),
        QStringLiteral("filterAction_patchy_filters_add_noise"),
        QStringLiteral("filterAction_patchy_filters_median"),
        QStringLiteral("filterAction_patchy_filters_dust_and_scratches")}},
      {"filterPixelateMenu",
       {QStringLiteral("filterAction_patchy_filters_pixelate"),
        QStringLiteral("filterAction_patchy_filters_color_halftone")}},
      {"filterArtisticMenu",
       {QStringLiteral("filterAction_patchy_filters_plastic_wrap")}},
      // Stylize is alphabetical (GitHub issue 496); Render already was.
      {"filterStylizeMenu",
       {QStringLiteral("filterAction_patchy_filters_diffuse"),
        QStringLiteral("filterAction_patchy_filters_edge_detect"),
        QStringLiteral("filterAction_patchy_filters_emboss"),
        QStringLiteral("filterAction_patchy_filters_extrude"),
        QStringLiteral("filterAction_patchy_filters_find_edges"),
        QStringLiteral("filterAction_patchy_filters_glowing_edges"),
        QStringLiteral("filterAction_patchy_filters_solarize"),
        QStringLiteral("filterAction_patchy_filters_tiles"),
        QStringLiteral("filterAction_patchy_filters_trace_contour"),
        QStringLiteral("filterAction_patchy_filters_wind")}},
      {"filterRenderMenu",
       {QStringLiteral("filterAction_patchy_filters_clouds"),
        QStringLiteral("filterAction_patchy_filters_difference_clouds"),
        QStringLiteral("filterAction_patchy_filters_fibers"),
        QStringLiteral("filterAction_patchy_filters_flame"),
        QStringLiteral("filterAction_patchy_filters_lens_flare")}},
  }};
  QStringList actual_submenus;
  for (const auto* action : filter_menu->actions()) {
    if (action->menu() != nullptr && action->menu()->objectName().startsWith(QStringLiteral("filter"))) {
      actual_submenus.append(action->menu()->objectName());
    }
  }
  QStringList expected_submenus;
  for (const auto& expected_menu : expected_menus) {
    expected_submenus.append(QString::fromLatin1(expected_menu.object_name));
    auto* menu = window.findChild<QMenu*>(QString::fromLatin1(expected_menu.object_name));
    CHECK(menu != nullptr);
    CHECK(filter_action_object_names(*menu) == expected_menu.action_object_names);
    CHECK(!menu->actions().contains(liquify_action));
  }
  CHECK(actual_submenus == expected_submenus);
  auto* dust_action = require_action(
      window, "filterAction_patchy_filters_dust_and_scratches");
  CHECK(dust_action->text() == QStringLiteral("Dust && Scratches"));
  CHECK(dust_action->toolTip() == QStringLiteral("Dust & Scratches"));
  auto* surface_action = require_action(
      window, "filterAction_patchy_filters_surface_blur");
  CHECK(surface_action->text() == QStringLiteral("Surface Blur"));
  CHECK(surface_action->toolTip() == QStringLiteral("Surface Blur"));
  auto* lens_action = require_action(
      window, "filterAction_patchy_filters_lens_blur");
  CHECK(lens_action->text() == QStringLiteral("Lens Blur"));
  CHECK(lens_action->toolTip() == QStringLiteral("Lens Blur"));
  auto* iris_action = require_action(
      window, "filterAction_patchy_filters_iris_blur");
  CHECK(iris_action->text() == QStringLiteral("Iris Blur"));
  CHECK(iris_action->toolTip() == QStringLiteral("Iris Blur"));
  auto* plastic_action = require_action(
      window, "filterAction_patchy_filters_plastic_wrap");
  CHECK(plastic_action->text() == QStringLiteral("Plastic Wrap"));
  CHECK(plastic_action->toolTip() == QStringLiteral("Plastic Wrap"));
  auto* tilt_action = require_action(
      window, "filterAction_patchy_filters_tilt_shift_blur");
  CHECK(tilt_action->text() == QStringLiteral("Tilt-Shift Blur"));
  CHECK(tilt_action->toolTip() == QStringLiteral("Tilt-Shift Blur"));

  struct ExpectedHotkeyAction {
    const char* id;
    const char* object_name;
  };
  const std::array<ExpectedHotkeyAction, 8> existing_filter_hotkeys = {{
      {"patchy.filters.invert", "imageAdjustInvertAction"},
      {"patchy.filters.desaturate", "imageAdjustDesaturateAction"},
      {"patchy.filters.auto_tone", "imageAdjustAutoToneAction"},
      {"patchy.filters.auto_contrast", "imageAdjustAutoContrastAction"},
      {"patchy.filters.auto_color", "imageAdjustAutoColorAction"},
      {"patchy.filters.brightness_contrast", "imageAdjustBrightnessContrastAction"},
      {"patchy.filters.threshold", "imageAdjustThresholdAction"},
      {"patchy.filters.posterize", "imageAdjustPosterizeAction"},
  }};
  for (const auto& expected_hotkey : existing_filter_hotkeys) {
    const auto* command = window.hotkey_registry().find_command(QString::fromLatin1(expected_hotkey.id));
    CHECK(command != nullptr);
    CHECK(command->action == require_action(window, expected_hotkey.object_name));
  }
  CHECK(window.hotkey_registry().find_command(QStringLiteral("patchy.filters.grayscale")) == nullptr);
  for (const auto& expected_filter : expected) {
    if (expected_filter.adjustment_only) {
      continue;
    }
    CHECK(window.hotkey_registry().find_command(QString::fromLatin1(expected_filter.id)) == nullptr);
  }
  CHECK(window.findChild<QAction*>(QStringLiteral("filterAction_patchy_filters_threshold")) == nullptr);
  CHECK(window.findChild<QAction*>(QStringLiteral("filterAction_patchy_filters_posterize")) == nullptr);
  CHECK(window.findChild<QAction*>(QStringLiteral("filterAction_patchy_filters_auto_tone")) == nullptr);
  CHECK(window.findChild<QAction*>(QStringLiteral("filterAction_patchy_filters_auto_color")) == nullptr);
}

void ui_liquify_dialog_exposes_manual_tools_and_brush_controls() {
  patchy::PixelBuffer source(80, 60, patchy::PixelFormat::rgba8());
  for (int y = 0; y < source.height(); ++y) {
    for (int x = 0; x < source.width(); ++x) {
      auto* pixel = source.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>(x * 3);
      pixel[1] = static_cast<std::uint8_t>(y * 4);
      pixel[2] = 90;
      pixel[3] = 255;
    }
  }
  bool inspected = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("liquifyDialog"));
    CHECK(dialog != nullptr);
    for (const auto* name : {"liquifyWarpTool", "liquifyReconstructTool",
                             "liquifySmoothTool", "liquifyTwirlTool",
                             "liquifyPuckerTool", "liquifyBloatTool",
                             "liquifyFreezeTool", "liquifyThawTool"}) {
      auto* tool = dialog->findChild<QToolButton*>(QLatin1String(name));
      CHECK(tool != nullptr);
      CHECK(tool->width() >= tool->fontMetrics().horizontalAdvance(tool->text()) + 16);
    }
    auto* size =
        dialog->findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"));
    auto* pressure = dialog->findChild<QSpinBox*>(
        QStringLiteral("liquifyPressureSpin"));
    auto* density = dialog->findChild<QSpinBox*>(
        QStringLiteral("liquifyDensitySpin"));
    auto* preview =
        dialog->findChild<QWidget*>(QStringLiteral("liquifyPreview"));
    auto* show_mask = dialog->findChild<QCheckBox*>(
        QStringLiteral("liquifyShowMaskCheck"));
    auto* restore = dialog->findChild<QPushButton*>(
        QStringLiteral("liquifyRestoreAllButton"));
    CHECK(size != nullptr && pressure != nullptr && density != nullptr);
    CHECK(preview != nullptr && show_mask != nullptr && restore != nullptr);
    CHECK(size->minimum() == 5 && size->maximum() == 2000);
    // Size uses the fine-low-end curve: the middle of the track is a quarter
    // of the range, not half.
    auto* size_slider = dialog->findChild<QSlider*>(QStringLiteral("liquifySizeSlider"));
    CHECK(size_slider != nullptr);
    CHECK(size_slider->maximum() == patchy::ui::kCurvedSliderPositions);
    const int original_size = size->value();
    CHECK(patchy::ui::slider_value(*size_slider) == original_size);
    size_slider->setValue(patchy::ui::kCurvedSliderPositions / 2);
    CHECK(size->value() == 504);
    size->setValue(original_size);
    CHECK(patchy::ui::slider_value(*size_slider) == original_size);
    CHECK(pressure->minimum() == 1 && pressure->maximum() == 100);
    CHECK(density->minimum() == 1 && density->maximum() == 100);
    CHECK(show_mask->isChecked());
    auto* bloat = dialog->findChild<QToolButton*>(
        QStringLiteral("liquifyBloatTool"));
    CHECK(bloat != nullptr);
    QTest::mouseClick(bloat, Qt::LeftButton);
    QTest::mouseClick(preview, Qt::LeftButton, Qt::NoModifier,
                      preview->rect().center());
    inspected = true;
    dialog->accept();
  }));
  const auto result = patchy::ui::request_liquify(
      nullptr, source, patchy::Rect{0, 0, source.width(), source.height()},
      QRegion());
  CHECK(inspected);
  CHECK(result.has_value());
  CHECK(!result->is_identity());
}

// GitHub #296 follow-ups (in-dialog Undo/Redo, keys, Rate, pen pressure, Show Mesh, the
// Preview toggle and Reconstruct by an amount) drive the workspace on a 160x120 layer,
// below the proxy cap, with the preview fixed at 1:1 (Fit): layer point p is widget point
// p + (12, 12). The dialog's default brush there is 50 px with Pressure and Density 50.
// Expected meshes are the workspace's own grid (liquify_workspace_mesh), in layer pixels.
patchy::PixelBuffer liquify_test_source(int width = 160, int height = 120) {
  patchy::PixelBuffer source(width, height, patchy::PixelFormat::rgba8());
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      auto* pixel = source.pixel(x, y);
      const bool check = ((x / 16) + (y / 16)) % 2 == 0;
      pixel[0] = static_cast<std::uint8_t>(check ? 230 : 40 + (x * 150) / std::max(1, width - 1));
      pixel[1] = static_cast<std::uint8_t>(check ? 200 : 60 + (y * 150) / std::max(1, height - 1));
      pixel[2] = static_cast<std::uint8_t>(check ? 90 : 210);
      pixel[3] = 255;
    }
  }
  return source;
}

using LiquifyDriver = std::function<void(QDialog&, QWidget&)>;

std::optional<patchy::LiquifyMesh> drive_liquify(const LiquifyDriver& driver, bool fixed_preview = true,
                                                 const patchy::PixelBuffer& source = liquify_test_source(),
                                                 const patchy::ui::CanvasNavigation& navigation = {},
                                                 const QRegion& selection = {}) {
  std::exception_ptr driver_error;
  bool ran = false;
  QTimer::singleShot(0, [&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("liquifyDialog"));
    try {
      CHECK(dialog != nullptr);
      auto* preview = dialog->findChild<QWidget*>(QStringLiteral("liquifyPreview"));
      CHECK(preview != nullptr);
      if (fixed_preview) {
        preview->setFixedSize(source.width() + 24, source.height() + 24);
      }
      dialog->activateWindow();
      preview->setFocus();
      QApplication::processEvents();
      driver(*dialog, *preview);
      ran = true;
      if (dialog->isVisible()) {
        dialog->accept();
      }
    } catch (...) {
      driver_error = std::current_exception();
      if (dialog != nullptr) {
        dialog->reject();
      }
    }
  });
  auto mesh = patchy::ui::request_liquify(nullptr, source, patchy::Rect{0, 0, source.width(), source.height()},
                                          selection, 300.0, navigation);
  if (driver_error) {
    std::rethrow_exception(driver_error);
  }
  CHECK(ran);
  return mesh;
}

QPoint liquify_widget_point(QPointF proxy_point) {
  return (proxy_point + QPointF(12.0, 12.0)).toPoint();
}

void liquify_drag(QWidget& preview, QPointF from, QPointF to) {
  drag(preview, liquify_widget_point(from), liquify_widget_point(to));
}

// The mesh the same drag makes: the press dab, then the move segment.
void expect_drag(patchy::LiquifyMesh& mesh, QPointF from, QPointF to,
                 patchy::LiquifyTool tool = patchy::LiquifyTool::ForwardWarp, double pressure = 50.0) {
  mesh.apply_stroke(tool, from.x(), from.y(), from.x(), from.y(), 50.0, pressure, 50.0);
  mesh.apply_stroke(tool, from.x(), from.y(), to.x(), to.y(), 50.0, pressure, 50.0);
}

std::vector<double> liquify_mesh_samples(const patchy::LiquifyMesh& mesh) {
  std::vector<double> samples;
  for (int y = 0; y < mesh.height(); y += 4) {
    for (int x = 0; x < mesh.width(); x += 4) {
      const auto [dx, dy] = mesh.displacement_at(x, y);
      samples.push_back(dx);
      samples.push_back(dy);
      samples.push_back(mesh.freeze_strength_at(x, y));
    }
  }
  return samples;
}

bool liquify_meshes_equal(const std::optional<patchy::LiquifyMesh>& actual, const patchy::LiquifyMesh& expected) {
  return actual.has_value() && liquify_mesh_samples(*actual) == liquify_mesh_samples(expected);
}

QToolButton* liquify_tool_button(QDialog& dialog, const char* name) {
  auto* button = dialog.findChild<QToolButton*>(QLatin1String(name));
  CHECK(button != nullptr);
  return button;
}

QPushButton* liquify_push_button(QDialog& dialog, const char* name) {
  auto* button = dialog.findChild<QPushButton*>(QLatin1String(name));
  CHECK(button != nullptr);
  return button;
}

void liquify_key(QWidget& preview, Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  QTest::keyClick(&preview, key, modifiers);
  QApplication::processEvents();
}

// Every stroke, Restore All and Freeze/Thaw stroke is one step of the dialog's own
// history: Ctrl+Z (Command on macOS), Ctrl+Shift+Z and Ctrl+Y, and the Undo and Redo
// buttons, which enable only while a step is there. The history keeps 100 steps.
void ui_liquify_undo_redo_steps_strokes_and_restore() {
  const QPointF a_from(40.0, 60.0), a_to(70.0, 60.0);
  const QPointF b_from(110.0, 40.0), b_to(115.0, 80.0);
  auto only_a = patchy::ui::liquify_workspace_mesh(160, 120);
  expect_drag(only_a, a_from, a_to);
  auto a_and_b = only_a;
  expect_drag(a_and_b, b_from, b_to);

  // Ctrl+Z undoes the last stroke; Ctrl+Shift+Z and Ctrl+Y redo it.
  CHECK(liquify_meshes_equal(drive_liquify([&](QDialog&, QWidget& preview) {
    liquify_drag(preview, a_from, a_to);
    liquify_drag(preview, b_from, b_to);
    liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
  }), only_a));
  for (const auto redo : {Qt::Key_Z, Qt::Key_Y}) {
    CHECK(liquify_meshes_equal(drive_liquify([&](QDialog&, QWidget& preview) {
      liquify_drag(preview, a_from, a_to);
      liquify_drag(preview, b_from, b_to);
      liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
      liquify_key(preview, redo, redo == Qt::Key_Z ? Qt::ControlModifier | Qt::ShiftModifier : Qt::ControlModifier);
    }), a_and_b));
  }

  // Restore All is a step; the buttons follow the history.
  CHECK(liquify_meshes_equal(drive_liquify([&](QDialog& dialog, QWidget& preview) {
    auto* undo = liquify_push_button(dialog, "liquifyUndoButton");
    auto* redo = liquify_push_button(dialog, "liquifyRedoButton");
    CHECK(!undo->isEnabled() && !redo->isEnabled());
    liquify_drag(preview, a_from, a_to);
    CHECK(undo->isEnabled() && !redo->isEnabled());
    QTest::mouseClick(liquify_push_button(dialog, "liquifyRestoreAllButton"), Qt::LeftButton);
    QTest::mouseClick(undo, Qt::LeftButton);
    CHECK(redo->isEnabled());
    QTest::mouseClick(redo, Qt::LeftButton);
    QTest::mouseClick(undo, Qt::LeftButton);
    // A new stroke after an undo drops the redo step.
    liquify_drag(preview, b_from, b_to);
    CHECK(!redo->isEnabled());
    QTest::mouseClick(undo, Qt::LeftButton);
  }), only_a));

  // A Freeze stroke is a step of its own.
  CHECK(liquify_meshes_equal(drive_liquify([&](QDialog& dialog, QWidget& preview) {
    liquify_drag(preview, a_from, a_to);
    QTest::mouseClick(liquify_tool_button(dialog, "liquifyFreezeTool"), Qt::LeftButton);
    liquify_drag(preview, QPointF(60.0, 60.0), QPointF(62.0, 60.0));
    QTest::mouseClick(liquify_tool_button(dialog, "liquifyWarpTool"), Qt::LeftButton);
    liquify_drag(preview, b_from, b_to);
    liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
    liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
  }), only_a));

  // 105 strokes: the oldest five fall out of the 100-step history.
  auto first_five = patchy::ui::liquify_workspace_mesh(160, 120);
  const auto click_point = [](int index) { return QPointF(20.0 + (index % 12) * 10.0, 20.0 + (index / 12) * 9.0); };
  for (int index = 0; index < 5; ++index) {
    expect_drag(first_five, click_point(index), click_point(index) + QPointF(3.0, 1.0));
  }
  CHECK(liquify_meshes_equal(drive_liquify([&](QDialog& dialog, QWidget& preview) {
    for (int index = 0; index < 105; ++index) {
      liquify_drag(preview, click_point(index), click_point(index) + QPointF(3.0, 1.0));
    }
    for (int undo = 0; undo < 110; ++undo) {
      liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
    }
    CHECK(!liquify_push_button(dialog, "liquifyUndoButton")->isEnabled());
  }), first_five));
}

// Single letters choose the tools (shown in each tooltip) and [ ] change the brush size,
// Shift for a larger step; none of these keys, nor Ctrl+Z, reaches the main window while
// the dialog is open.
void ui_liquify_keys_choose_tools_and_size_without_reaching_the_main_window() {
  patchy::Document built(120, 90, patchy::PixelFormat::rgba8());
  patchy::Layer layer(built.allocate_layer_id(), "Liquify Keys", liquify_test_source(120, 90));
  const auto layer_id = layer.id();
  built.add_layer(std::move(layer));
  built.set_active_layer(layer_id);
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(built), QStringLiteral("Liquify Keys"));
  show_window(window);
  auto* canvas = require_canvas(window);
  auto* brush_size = window.findChild<QSpinBox*>(QStringLiteral("brushSizeSpin"));
  CHECK(brush_size != nullptr);
  const auto tool_before = canvas->tool();
  const auto brush_size_before = brush_size->value();
  const auto undo_before = patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  bool ran = false;
  std::exception_ptr driver_error;
  QTimer::singleShot(0, [&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("liquifyDialog"));
    try {
      CHECK(dialog != nullptr);
      auto* preview = dialog->findChild<QWidget*>(QStringLiteral("liquifyPreview"));
      auto* size = dialog->findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"));
      CHECK(preview != nullptr && size != nullptr);
      dialog->activateWindow();
      preview->setFocus();
      QApplication::processEvents();
      const std::array<std::pair<Qt::Key, const char*>, 8> letters{{
          {Qt::Key_R, "liquifyReconstructTool"},
          {Qt::Key_E, "liquifySmoothTool"},
          {Qt::Key_C, "liquifyTwirlTool"},
          {Qt::Key_S, "liquifyPuckerTool"},
          {Qt::Key_B, "liquifyBloatTool"},
          {Qt::Key_F, "liquifyFreezeTool"},
          {Qt::Key_D, "liquifyThawTool"},
          {Qt::Key_W, "liquifyWarpTool"},
      }};
      for (const auto& [key, name] : letters) {
        auto* button = liquify_tool_button(*dialog, name);
        const auto letter = QKeySequence(key).toString(QKeySequence::NativeText);
        CHECK(button->toolTip().contains(QStringLiteral("(%1)").arg(letter)));
        liquify_key(*preview, key);
        CHECK(button->isChecked());
        CHECK(canvas->tool() == tool_before);
      }
      const int start = size->value();
      liquify_key(*preview, Qt::Key_BracketRight);
      CHECK(size->value() == start + patchy::ui::proportional_brush_step(start, 1, false));
      const int grown = size->value();
      liquify_key(*preview, Qt::Key_BracketLeft);
      CHECK(size->value() == grown - patchy::ui::proportional_brush_step(grown, -1, false));
      const int base = size->value();
      liquify_key(*preview, Qt::Key_BracketRight, Qt::ShiftModifier);
      CHECK(size->value() == base + patchy::ui::proportional_brush_step(base, 1, true));
      size->setValue(2000);
      liquify_key(*preview, Qt::Key_BracketRight, Qt::ShiftModifier);
      CHECK(size->value() == 2000);
      size->setValue(5);
      liquify_key(*preview, Qt::Key_BracketLeft);
      CHECK(size->value() == 5);
      CHECK(brush_size->value() == brush_size_before);
      liquify_drag(*preview, QPointF(30.0, 30.0), QPointF(50.0, 40.0));
      liquify_key(*preview, Qt::Key_Z, Qt::ControlModifier);
      CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before);
      ran = true;
      dialog->reject();
    } catch (...) {
      driver_error = std::current_exception();
      if (dialog != nullptr) {
        dialog->reject();
      }
    }
  });
  require_action(window, "filterLiquifyAction")->trigger();
  QApplication::processEvents();
  if (driver_error) {
    std::rethrow_exception(driver_error);
  }
  CHECK(ran);
  CHECK(canvas->tool() == tool_before);
  CHECK(brush_size->value() == brush_size_before);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) == undo_before);
}

// Twirl, Pucker, Bloat and Reconstruct keep working while the button is held still, at
// the Rate; Warp does nothing without motion. With Stylus Pressure on, a pen's pressure
// scales the Pressure setting.
void ui_liquify_rate_and_pen_pressure() {
  const QPointF center(80.0, 60.0);
  auto one_dab = patchy::ui::liquify_workspace_mesh(160, 120);
  one_dab.apply_stroke(patchy::LiquifyTool::TwirlClockwise, center.x(), center.y(), center.x(), center.y(), 50.0,
                       50.0, 50.0);
  const auto magnitude = [](const patchy::LiquifyMesh& mesh) {
    const auto [dx, dy] = mesh.displacement_at(95.0, 60.0);
    return std::hypot(dx, dy);
  };
  const auto held = drive_liquify([&](QDialog& dialog, QWidget& preview) {
    auto* rate = dialog.findChild<QSpinBox*>(QStringLiteral("liquifyRateSpin"));
    CHECK(rate != nullptr && rate->minimum() == 1 && rate->maximum() == 100 && rate->value() == 80);
    QTest::mouseClick(liquify_tool_button(dialog, "liquifyTwirlTool"), Qt::LeftButton);
    send_mouse(preview, QEvent::MouseButtonPress, liquify_widget_point(center), Qt::LeftButton, Qt::LeftButton);
    QTest::qWait(300);
    send_mouse(preview, QEvent::MouseButtonRelease, liquify_widget_point(center), Qt::LeftButton, Qt::NoButton);
  });
  CHECK(held.has_value() && magnitude(*held) > 3.0 * magnitude(one_dab));
  const auto still_warp = drive_liquify([&](QDialog&, QWidget& preview) {
    send_mouse(preview, QEvent::MouseButtonPress, liquify_widget_point(center), Qt::LeftButton, Qt::LeftButton);
    QTest::qWait(150);
    send_mouse(preview, QEvent::MouseButtonRelease, liquify_widget_point(center), Qt::LeftButton, Qt::NoButton);
  });
  CHECK(still_warp.has_value() && still_warp->is_identity());

  const QPointF from(40.0, 60.0), to(70.0, 62.0);
  const auto pen_drag = [&](QWidget& preview) {
    send_tablet(preview, QEvent::TabletPress, liquify_widget_point(from), 0.25);
    send_mouse(preview, QEvent::MouseButtonPress, liquify_widget_point(from), Qt::LeftButton, Qt::LeftButton);
    send_tablet(preview, QEvent::TabletMove, liquify_widget_point(to), 0.25);
    send_mouse(preview, QEvent::MouseMove, liquify_widget_point(to), Qt::NoButton, Qt::LeftButton);
    send_tablet(preview, QEvent::TabletRelease, liquify_widget_point(to), 0.0, Qt::LeftButton, Qt::NoButton);
    send_mouse(preview, QEvent::MouseButtonRelease, liquify_widget_point(to), Qt::LeftButton, Qt::NoButton);
  };
  auto light = patchy::ui::liquify_workspace_mesh(160, 120);
  expect_drag(light, from, to, patchy::LiquifyTool::ForwardWarp, 12.5);
  CHECK(liquify_meshes_equal(drive_liquify([&](QDialog& dialog, QWidget& preview) {
    auto* stylus = dialog.findChild<QCheckBox*>(QStringLiteral("liquifyStylusPressureCheck"));
    CHECK(stylus != nullptr && stylus->isChecked());
    pen_drag(preview);
  }), light));
  auto full = patchy::ui::liquify_workspace_mesh(160, 120);
  expect_drag(full, from, to);
  CHECK(liquify_meshes_equal(drive_liquify([&](QDialog& dialog, QWidget& preview) {
    dialog.findChild<QCheckBox*>(QStringLiteral("liquifyStylusPressureCheck"))->setChecked(false);
    pen_drag(preview);
  }), full));
}

QImage liquify_preview_grab(QWidget& preview) {
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(&preview, &leave);
  QApplication::processEvents();
  return preview.grab().toImage();
}

// A grab in the middle of a stroke: no Leave, which a test's unpressed mouse would let
// end the stroke.
QImage liquify_preview_grab_keeping_the_stroke(QWidget& preview) {
  QApplication::processEvents();
  return preview.grab().toImage();
}

// Show Mesh draws the deformed grid over the preview; unchecking Preview (or pressing P)
// shows the original; Reconstruct... moves the whole field back by an amount, as one
// history step, and its Cancel changes nothing.
void ui_liquify_mesh_preview_toggle_and_reconstruct_amount() {
  const QPointF from(40.0, 60.0), to(80.0, 60.0);
  auto expected = patchy::ui::liquify_workspace_mesh(160, 120);
  expect_drag(expected, from, to);
  const auto run_reconstruct = [](QDialog& dialog, int amount, bool accept) {
    QTimer::singleShot(0, [amount, accept] {
      auto* reconstruct = find_top_level_dialog(QStringLiteral("liquifyReconstructDialog"));
      if (reconstruct == nullptr) {
        patchy::test::report_failure("no Reconstruct dialog");
        return;
      }
      auto* spin = reconstruct->findChild<QSpinBox*>(QStringLiteral("liquifyReconstructAmountSpin"));
      if (spin == nullptr || spin->minimum() != 0 || spin->maximum() != 100) {
        patchy::test::report_failure("no Reconstruct amount field");
      } else {
        spin->setValue(amount);
      }
      if (accept) {
        reconstruct->accept();
      } else {
        reconstruct->reject();
      }
    });
    QTest::mouseClick(liquify_push_button(dialog, "liquifyReconstructButton"), Qt::LeftButton);
    QApplication::processEvents();
  };

  auto halfway = expected;
  halfway.reconstruct(50.0);
  CHECK(liquify_meshes_equal(drive_liquify([&](QDialog& dialog, QWidget& preview) {
    auto* show_mesh = dialog.findChild<QCheckBox*>(QStringLiteral("liquifyShowMeshCheck"));
    auto* show_preview = dialog.findChild<QCheckBox*>(QStringLiteral("liquifyPreviewCheck"));
    CHECK(show_mesh != nullptr && show_preview != nullptr);
    CHECK(!show_mesh->isChecked() && show_preview->isChecked());
    const auto original = liquify_preview_grab(preview);
    liquify_drag(preview, from, to);
    const auto warped = liquify_preview_grab(preview);
    CHECK(warped != original);
    show_preview->setChecked(false);
    CHECK(liquify_preview_grab(preview) == original);
    liquify_key(preview, Qt::Key_P);
    CHECK(show_preview->isChecked());
    CHECK(liquify_preview_grab(preview) == warped);
    show_mesh->setChecked(true);
    const auto meshed = liquify_preview_grab(preview);
    CHECK(meshed != warped);
    show_mesh->setChecked(false);
    CHECK(liquify_preview_grab(preview) == warped);
    run_reconstruct(dialog, 30, false);
    CHECK(liquify_preview_grab(preview) == warped);
    run_reconstruct(dialog, 50, true);
  }), halfway));

  // Reconstruct is one step: Ctrl+Z brings the stroke back.
  CHECK(liquify_meshes_equal(drive_liquify([&](QDialog& dialog, QWidget& preview) {
    liquify_drag(preview, from, to);
    run_reconstruct(dialog, 100, true);
    liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
  }), expected));
}

// A smooth sunset gradient with a pale disc, so the shot's mesh and warp read clearly.
patchy::PixelBuffer liquify_shot_source(int width, int height) {
  patchy::PixelBuffer source(width, height, patchy::PixelFormat::rgba8());
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      auto* pixel = source.pixel(x, y);
      const double u = static_cast<double>(x) / std::max(1, width - 1);
      const double v = static_cast<double>(y) / std::max(1, height - 1);
      const double disc = std::hypot(u - 0.45, (v - 0.5) * 0.75) < 0.16 ? 1.0 : 0.0;
      pixel[0] = static_cast<std::uint8_t>(std::lround(60 + 170 * v + 25 * disc));
      pixel[1] = static_cast<std::uint8_t>(std::lround(50 + 80 * u * (1.0 - v) + 110 * disc));
      pixel[2] = static_cast<std::uint8_t>(std::lround(170 - 110 * v + 60 * disc));
      pixel[3] = 255;
    }
  }
  return source;
}

// Issue 296 shots: the workspace with its new controls (Undo/Redo, Rate, Stylus Pressure,
// Show Mesh, Preview, Reconstruct...) after a warp and a frozen area, in Dark and Light.
void ui_liquify_dialog_captures_in_both_schemes() {
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer restorer(scheme);
    const auto name = std::string(scheme == patchy::ui::ColorSchemePreference::Dark ? "liquify/after-dialog-dark"
                                                                                        : "liquify/after-dialog-light");
    (void)drive_liquify(
        [&](QDialog& dialog, QWidget& preview) {
          const auto proxy = [&preview](double x, double y) {
            return QPoint(static_cast<int>(preview.width() * x), static_cast<int>(preview.height() * y));
          };
          QTest::mouseClick(liquify_tool_button(dialog, "liquifyFreezeTool"), Qt::LeftButton);
          drag(preview, proxy(0.62, 0.30), proxy(0.66, 0.36));
          QTest::mouseClick(liquify_tool_button(dialog, "liquifyWarpTool"), Qt::LeftButton);
          drag(preview, proxy(0.35, 0.55), proxy(0.55, 0.45));
          dialog.findChild<QCheckBox*>(QStringLiteral("liquifyShowMeshCheck"))->setChecked(true);
          send_mouse(preview, QEvent::MouseMove, proxy(0.45, 0.62), Qt::NoButton, Qt::NoButton);
          QApplication::processEvents();
          std::filesystem::create_directories("test-artifacts/liquify");
          save_widget_artifact(name, dialog);
          dialog.reject();
        },
        /*fixed_preview=*/false, liquify_shot_source(640, 480));
  }
}

// A layer's transparent pixels show the transparency checkerboard in the preview, not the
// workspace's dark backdrop, which stays only around the image (Seth, October 28, 2026).
void ui_liquify_preview_shows_transparency_checkerboard() {
  patchy::PixelBuffer source(64, 48, patchy::PixelFormat::rgba8());
  for (int y = 10; y < 30; ++y) {
    for (int x = 20; x < 40; ++x) {
      auto* pixel = source.pixel(x, y);
      pixel[0] = 200;
      pixel[1] = 30;
      pixel[2] = 30;
      pixel[3] = 255;
    }
  }
  QImage shot;
  (void)drive_liquify(
      [&](QDialog& dialog, QWidget& preview) {
        QApplication::processEvents();
        shot = preview.grab().toImage();
        dialog.reject();
      },
      /*fixed_preview=*/true, source);
  CHECK(!shot.isNull());
  if (shot.isNull()) {
    return;
  }
  std::filesystem::create_directories("test-artifacts/liquify");
  save_image_artifact("liquify/transparency-preview", shot);
  // At 1:1 the image starts 12 px in (liquify_widget_point); squares are 8 px.
  const auto at = [&shot](int x, int y) { return shot.pixelColor(QPoint(x, y) * shot.devicePixelRatio()); };
  const auto is_checker_gray = [](const QColor& color) {
    return color.red() == color.green() && color.green() == color.blue() &&
           (color.red() == 188 || color.red() == 236);
  };
  const auto first = at(12 + 3, 12 + 3);
  const auto next = at(12 + 8 + 3, 12 + 3);
  CHECK(is_checker_gray(first));
  CHECK(is_checker_gray(next));
  CHECK(first != next);
  CHECK(is_checker_gray(at(12 + 60, 12 + 44)));
  CHECK(at(12 + 30, 12 + 20) == QColor(200, 30, 30));
  CHECK(at(4, 4) == patchy::ui::theme().canvas_backdrop);
}

// GitHub issue 867: the Liquify preview zooms and pans like the canvas, shows the visible
// part of a large layer from its own pixels, and edits a grid fine enough for a small
// brush there. The tests below drive a layer larger than the 720 px proxy.
patchy::PixelBuffer liquify_detail_source(int width, int height) {
  // Hard one-pixel detail (so a proxy enlarged in its place cannot pass for the layer),
  // every pixel opaque or fully clear (so a grab compares exactly), and a clear band.
  patchy::PixelBuffer source(width, height, patchy::PixelFormat::rgba8());
  std::uint64_t seed = 0x0F1E2D3C4B5A6978ULL;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      seed += 0x9E3779B97F4A7C15ULL;
      auto z = seed;
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
      z ^= z >> 31;
      auto* pixel = source.pixel(x, y);
      const bool clear = x >= width / 2 + 40 && x < width / 2 + 120 && y >= height / 2 - 60 && y < height / 2 + 60;
      pixel[0] = static_cast<std::uint8_t>(40 + (z & 127U) + ((x + y) % 2) * 60);
      pixel[1] = static_cast<std::uint8_t>(30 + ((z >> 8) & 127U));
      pixel[2] = static_cast<std::uint8_t>(20 + ((z >> 16) & 63U));
      pixel[3] = clear ? std::uint8_t{0} : std::uint8_t{255};
    }
  }
  return source;
}

patchy::ui::ZoomableImagePreview& liquify_view(QWidget& preview) {
  auto* view = dynamic_cast<patchy::ui::ZoomableImagePreview*>(&preview);
  CHECK(view != nullptr);
  if (view == nullptr) {
    throw std::runtime_error("the Liquify preview is not a ZoomableImagePreview");
  }
  return *view;
}

// Where the layer sits in the preview right now.
QRectF liquify_image_rect(QWidget& preview) {
  QApplication::processEvents();
  return preview.property("liquifyImageRect").toRectF();
}

QPointF liquify_layer_point(QWidget& preview, QPointF widget_point, QSize layer) {
  const auto rect = liquify_image_rect(preview);
  return QPointF((widget_point.x() - rect.left()) * layer.width() / rect.width(),
                 (widget_point.y() - rect.top()) * layer.height() / rect.height());
}

bool liquify_close(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

bool liquify_rects_close(const QRectF& a, const QRectF& b, double tolerance) {
  return liquify_close(a.left(), b.left(), tolerance) && liquify_close(a.top(), b.top(), tolerance) &&
         liquify_close(a.width(), b.width(), tolerance) && liquify_close(a.height(), b.height(), tolerance);
}

// The zoom row under the preview and the canvas's view keys: the window opens at Fit,
// 100% is one layer pixel a screen pixel, and Ctrl +, -, 0 and 1 step, fit and reset.
void ui_liquify_zoom_row_and_keys_set_the_view() {
  const auto source = liquify_detail_source(1600, 1200);
  const auto mesh = drive_liquify(
      [&](QDialog& dialog, QWidget& preview) {
        auto& view = liquify_view(preview);
        auto* amount = dialog.findChild<QLabel*>(QStringLiteral("liquifyZoomLabel"));
        auto* zoom_out = liquify_push_button(dialog, "liquifyZoomOut");
        auto* zoom_in = liquify_push_button(dialog, "liquifyZoomIn");
        auto* actual = liquify_push_button(dialog, "liquifyZoom100");
        auto* fit = liquify_push_button(dialog, "liquifyZoomFit");
        CHECK(amount != nullptr && dialog.findChild<QLabel*>(QStringLiteral("liquifyZoomCaption")) != nullptr);
        // Opens at Fit, the whole layer inside the widget with its margin.
        CHECK(view.fit_mode() && fit->isChecked());
        const auto fitted = liquify_image_rect(preview);
        CHECK(fitted.left() >= 11.0 && fitted.top() >= 11.0);
        CHECK(fitted.right() <= preview.width() - 11.0 && fitted.bottom() <= preview.height() - 11.0);
        const double fit_zoom = view.zoom();
        CHECK(fit_zoom < 1.0);
        CHECK(amount->text() == QStringLiteral("%1%").arg(static_cast<int>(std::lround(fit_zoom * 100.0))));

        QTest::mouseClick(actual, Qt::LeftButton);
        CHECK(!view.fit_mode() && !fit->isChecked());
        CHECK(view.zoom() == 1.0);
        CHECK(amount->text() == QStringLiteral("100%"));
        // One layer pixel is one screen pixel.
        CHECK(liquify_close(liquify_image_rect(preview).width(), 1600.0, 0.01));
        QTest::mouseClick(zoom_in, Qt::LeftButton);
        CHECK(view.zoom() == 1.5);
        QTest::mouseClick(zoom_out, Qt::LeftButton);
        QTest::mouseClick(zoom_out, Qt::LeftButton);
        CHECK(liquify_close(view.zoom(), 2.0 / 3.0, 1e-9));
        QTest::mouseClick(fit, Qt::LeftButton);
        CHECK(view.fit_mode() && fit->isChecked());
        CHECK(liquify_rects_close(liquify_image_rect(preview), fitted, 0.01));

        // The canvas's keys, wherever the focus is in the window.
        liquify_key(preview, Qt::Key_1, Qt::ControlModifier);
        CHECK(view.zoom() == 1.0 && !view.fit_mode());
        liquify_key(preview, Qt::Key_Plus, Qt::ControlModifier);
        CHECK(view.zoom() == 1.5);
        liquify_key(preview, Qt::Key_Equal, Qt::ControlModifier);
        CHECK(view.zoom() == 2.0);
        liquify_key(preview, Qt::Key_Minus, Qt::ControlModifier);
        CHECK(view.zoom() == 1.5);
        liquify_key(preview, Qt::Key_0, Qt::ControlModifier);
        CHECK(view.fit_mode());
        liquify_key(preview, Qt::Key_0, Qt::ControlModifier | Qt::AltModifier);
        CHECK(view.zoom() == 1.0 && !view.fit_mode());
        // Each button's tooltip names its key.
        CHECK(zoom_in->toolTip().contains(QKeySequence(Qt::CTRL | Qt::Key_Plus).toString(QKeySequence::NativeText)));
        CHECK(fit->toolTip().contains(QKeySequence(Qt::CTRL | Qt::Key_0).toString(QKeySequence::NativeText)));
        // The existing keys still work zoomed in.
        liquify_key(preview, Qt::Key_C);
        CHECK(liquify_tool_button(dialog, "liquifyTwirlTool")->isChecked());
        auto* size = dialog.findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"));
        const int start = size->value();
        liquify_key(preview, Qt::Key_BracketLeft);
        CHECK(size->value() < start);
        liquify_key(preview, Qt::Key_P);
        CHECK(!dialog.findChild<QCheckBox*>(QStringLiteral("liquifyPreviewCheck"))->isChecked());
        // None of it made a step.
        CHECK(!liquify_push_button(dialog, "liquifyUndoButton")->isEnabled());
      },
      /*fixed_preview=*/false, source);
  CHECK(mesh.has_value() && mesh->is_identity());
}

struct LiquifyWheelBurstReset {
  LiquifyWheelBurstReset() { patchy::ui::reset_wheel_burst_for_testing(); }
  ~LiquifyWheelBurstReset() { patchy::ui::reset_wheel_burst_for_testing(); }
};

void liquify_send_unphased_wheel(QWidget& widget, QPoint at, QPoint angle_delta,
                                 Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
  QWheelEvent event(QPointF(at), QPointF(widget.mapToGlobal(at)), QPoint(), angle_delta, Qt::NoButton, modifiers,
                    Qt::NoScrollPhase, false);
  QApplication::sendEvent(&widget, &event);
  QApplication::processEvents();
}

// The wheel follows the canvas's rules: a notch zooms 10% about the pointer (or pans, with
// "Mouse wheel zooms the canvas" off, and Alt zooms), Ctrl and Shift pan, a trackpad's
// scroll pans on both axes and its pinch (Ctrl plus the scroll) zooms about the pointer.
void ui_liquify_wheel_zooms_at_the_pointer_and_pans_like_the_canvas() {
  const LiquifyWheelBurstReset burst_reset;
  const auto source = liquify_detail_source(1600, 1200);
  const QSize layer(source.width(), source.height());
  for (const bool wheel_zooms : {true, false}) {
    patchy::ui::CanvasNavigation navigation;
    navigation.wheel_zooms = wheel_zooms;
    const auto mesh = drive_liquify(
        [&](QDialog& dialog, QWidget& preview) {
          auto& view = liquify_view(preview);
          const QPoint at(preview.width() / 2 + 60, preview.height() / 2 - 40);
          const auto zoom_modifier = wheel_zooms ? Qt::KeyboardModifiers(Qt::NoModifier) : Qt::AltModifier;
          // Three notches in from Fit, about the pointer.
          const auto anchor = liquify_layer_point(preview, QPointF(at), layer);
          double zoom = view.zoom();
          for (int notch = 0; notch < 3; ++notch) {
            send_wheel(preview, at, 120, zoom_modifier);
            zoom *= 1.1;
            CHECK(liquify_close(view.zoom(), zoom, zoom * 1e-9));
          }
          CHECK(!view.fit_mode());
          view.zoom_to(1.0, QPointF(at));
          const auto at_one = liquify_layer_point(preview, QPointF(at), layer);
          send_wheel(preview, at, 120, zoom_modifier);
          CHECK(liquify_close(view.zoom(), 1.1, 1e-9));
          const auto after = liquify_layer_point(preview, QPointF(at), layer);
          // The layer point under the pointer stays there (the view starts on a whole pixel).
          CHECK(liquify_close(after.x(), at_one.x(), 1.0) && liquify_close(after.y(), at_one.y(), 1.0));
          send_wheel(preview, at, -120, zoom_modifier);
          CHECK(liquify_close(view.zoom(), 1.1 * 0.9, 1e-9));
          (void)anchor;

          // Pans: half a pixel a wheel unit.
          view.zoom_to(2.0, QPointF(at));
          auto rect = liquify_image_rect(preview);
          const auto moved = [&] {
            const auto now = liquify_image_rect(preview);
            const QPointF delta = now.topLeft() - rect.topLeft();
            rect = now;
            return delta;
          };
          if (wheel_zooms) {
            send_wheel(preview, at, 120, Qt::ControlModifier);
            CHECK(moved() == QPointF(0.0, 60.0));
            send_wheel(preview, at, -120, Qt::ShiftModifier);
            CHECK(moved() == QPointF(-60.0, 0.0));
          } else {
            send_wheel(preview, at, 120);
            CHECK(moved() == QPointF(0.0, 60.0));
            send_wheel(preview, at, -120, Qt::ControlModifier);
            CHECK(moved() == QPointF(-60.0, 0.0));
            send_wheel(preview, at, 120, Qt::ShiftModifier);
            CHECK(moved() == QPointF(60.0, 0.0));
          }
          CHECK(view.zoom() == 2.0);

          // A trackpad's two-finger scroll (with a phase, as macOS and Wayland send it) pans
          // on both axes whatever the preference; Alt zooms in proportion to the travel.
          send_scroll(preview, at, QPoint(0, 0), Qt::ScrollBegin);
          send_scroll(preview, at, QPoint(-14, 9));
          CHECK(moved() == QPointF(-14.0, 9.0));
          CHECK(view.zoom() == 2.0);
          send_scroll(preview, at, QPoint(0, 10), Qt::ScrollUpdate, Qt::AltModifier);
          CHECK(liquify_close(view.zoom(), 2.0 * std::pow(1.004, 10.0), 1e-9));
          send_scroll(preview, at, QPoint(0, -10), Qt::ScrollUpdate, Qt::AltModifier);
          CHECK(liquify_close(view.zoom(), 2.0, 1e-9));
          rect = liquify_image_rect(preview);

          // Without a phase (Windows, X11): partial steps are the trackpad's scroll, and
          // Ctrl with them is its pinch.
          patchy::ui::reset_wheel_burst_for_testing();
          liquify_send_unphased_wheel(preview, at, QPoint(-24, -36));
          CHECK(moved() == QPointF(-20.0, -30.0));
          const auto pinch_anchor = liquify_layer_point(preview, QPointF(at), layer);
          liquify_send_unphased_wheel(preview, at, QPoint(0, 12), Qt::ControlModifier);
          CHECK(liquify_close(view.zoom(), 2.0 * std::pow(1.1, 0.1), 1e-9));
          const auto pinch_after = liquify_layer_point(preview, QPointF(at), layer);
          CHECK(liquify_close(pinch_after.x(), pinch_anchor.x(), 1.0));
          CHECK(liquify_close(pinch_after.y(), pinch_anchor.y(), 1.0));
          patchy::ui::reset_wheel_burst_for_testing();

          // A palm on the trackpad mid-stroke must not slide the layer under the brush.
          rect = liquify_image_rect(preview);
          send_mouse(preview, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
          send_scroll(preview, at, QPoint(0, 0), Qt::ScrollBegin);
          send_scroll(preview, at, QPoint(-30, 30));
          CHECK(moved() == QPointF(0.0, 0.0));
          send_mouse(preview, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
          CHECK(liquify_push_button(dialog, "liquifyUndoButton")->isEnabled());
          liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
          CHECK(!liquify_push_button(dialog, "liquifyUndoButton")->isEnabled());
        },
        /*fixed_preview=*/false, source, navigation);
    CHECK(mesh.has_value() && mesh->is_identity());
  }
}

// What a cursor is: a stock shape, or a drawn one (the magnifier) by its pixels.
QImage liquify_cursor_image(const QWidget& widget) { return widget.cursor().pixmap().toImage(); }

// Space held is the Hand, as on the canvas: a drag pans, with Ctrl it draws a rectangle
// the release zooms into, with Alt it zooms live, a click with Ctrl or Alt steps in or
// out, and the middle button pans without Space. None of it paints a dab or makes a step.
void ui_liquify_space_drag_pans_and_ctrl_alt_drags_zoom() {
  const auto source = liquify_detail_source(1600, 1200);
  const QSize layer(source.width(), source.height());
  const auto mesh = drive_liquify(
      [&](QDialog& dialog, QWidget& preview) {
        auto& view = liquify_view(preview);
        auto* undo = liquify_push_button(dialog, "liquifyUndoButton");
        const QPoint center = preview.rect().center();
        view.zoom_to(1.0, QPointF(center));
        CHECK(preview.cursor().shape() == Qt::ArrowCursor);
        CHECK(!view.navigating());

        // Space: the open hand; a drag pans by its travel, and the closed hand shows.
        send_key_press(preview, Qt::Key_Space);
        CHECK(view.navigating());
        CHECK(preview.cursor().shape() == Qt::OpenHandCursor);
        auto rect = liquify_image_rect(preview);
        send_mouse(preview, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
        CHECK(preview.cursor().shape() == Qt::ClosedHandCursor);
        send_mouse(preview, QEvent::MouseMove, center + QPoint(-70, 45), Qt::NoButton, Qt::LeftButton);
        CHECK(liquify_image_rect(preview).topLeft() == rect.topLeft() + QPointF(-70.0, 45.0));
        // Auto-repeat of the held key changes nothing.
        QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QString(), /*autorep=*/true);
        QApplication::sendEvent(&preview, &repeat);
        send_mouse(preview, QEvent::MouseMove, center + QPoint(-90, 60), Qt::NoButton, Qt::LeftButton);
        CHECK(liquify_image_rect(preview).topLeft() == rect.topLeft() + QPointF(-90.0, 60.0));
        send_mouse(preview, QEvent::MouseButtonRelease, center + QPoint(-90, 60), Qt::LeftButton, Qt::NoButton);
        CHECK(preview.cursor().shape() == Qt::OpenHandCursor);
        CHECK(view.zoom() == 1.0);
        CHECK(!undo->isEnabled());

        // Ctrl: the magnifier; the drag draws a rectangle and the release fits the view to
        // it, 10 px of room a side, centered.
        send_key_press(preview, Qt::Key_Control);
        CHECK(preview.cursor().shape() == Qt::BitmapCursor);
        const auto zoom_in_cursor = liquify_cursor_image(preview);
        const QPoint corner = center + QPoint(-100, -60);
        const QPoint opposite = center + QPoint(60, 40);
        const auto first = liquify_layer_point(preview, QPointF(corner), layer);
        const auto second = liquify_layer_point(preview, QPointF(opposite), layer);
        send_mouse(preview, QEvent::MouseButtonPress, corner, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
        send_mouse(preview, QEvent::MouseMove, opposite, Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
        CHECK(view.zoom() == 1.0);  // nothing until the release
        const auto with_marquee = preview.grab().toImage();
        send_mouse(preview, QEvent::MouseButtonRelease, opposite, Qt::LeftButton, Qt::NoButton, Qt::ControlModifier);
        const double expected_zoom = std::min((preview.width() - 20.0) / 160.0, (preview.height() - 20.0) / 100.0);
        CHECK(liquify_close(view.zoom(), expected_zoom, expected_zoom * 1e-6));
        const auto shown_center = liquify_layer_point(preview, QPointF(preview.width() / 2.0, preview.height() / 2.0), layer);
        CHECK(liquify_close(shown_center.x(), (first.x() + second.x()) / 2.0, 1.0));
        CHECK(liquify_close(shown_center.y(), (first.y() + second.y()) / 2.0, 1.0));
        CHECK(with_marquee != preview.grab().toImage());
        // A Ctrl click is one step in about the click.
        view.zoom_to(1.0, QPointF(center));
        const auto clicked = liquify_layer_point(preview, QPointF(center + QPoint(40, 30)), layer);
        send_mouse(preview, QEvent::MouseButtonPress, center + QPoint(40, 30), Qt::LeftButton, Qt::LeftButton,
                   Qt::ControlModifier);
        send_mouse(preview, QEvent::MouseButtonRelease, center + QPoint(40, 30), Qt::LeftButton, Qt::NoButton,
                   Qt::ControlModifier);
        CHECK(view.zoom() == 1.5);
        const auto still = liquify_layer_point(preview, QPointF(center + QPoint(40, 30)), layer);
        CHECK(liquify_close(still.x(), clicked.x(), 1.0) && liquify_close(still.y(), clicked.y(), 1.0));
        send_key_release(preview, Qt::Key_Control, Qt::ControlModifier);
        CHECK(preview.cursor().shape() == Qt::OpenHandCursor);

        // Alt: the minus magnifier; a click steps out, a drag zooms live about the press,
        // right in and left out, 1% a pixel, once it has gone the click slop.
        send_key_press(preview, Qt::Key_Alt);
        CHECK(preview.cursor().shape() == Qt::BitmapCursor);
        CHECK(liquify_cursor_image(preview) != zoom_in_cursor);
        send_mouse(preview, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
        send_mouse(preview, QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
        CHECK(view.zoom() == 1.0);
        const auto press_point = liquify_layer_point(preview, QPointF(center), layer);
        send_mouse(preview, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
        send_mouse(preview, QEvent::MouseMove, center + QPoint(4, 0), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
        CHECK(view.zoom() == 1.0);
        send_mouse(preview, QEvent::MouseMove, center + QPoint(50, 30), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
        CHECK(liquify_close(view.zoom(), std::pow(1.01, 50.0), 1e-9));
        const auto zoomed_point = liquify_layer_point(preview, QPointF(center), layer);
        CHECK(liquify_close(zoomed_point.x(), press_point.x(), 1.0));
        CHECK(liquify_close(zoomed_point.y(), press_point.y(), 1.0));
        send_mouse(preview, QEvent::MouseMove, center + QPoint(-30, 30), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
        CHECK(liquify_close(view.zoom(), std::pow(1.01, -30.0), 1e-9));
        send_mouse(preview, QEvent::MouseButtonRelease, center + QPoint(-30, 30), Qt::LeftButton, Qt::NoButton,
                   Qt::AltModifier);
        CHECK(liquify_close(view.zoom(), std::pow(1.01, -30.0), 1e-9));  // no step after travel
        send_key_release(preview, Qt::Key_Alt, Qt::AltModifier);
        send_key_release(preview, Qt::Key_Space);
        CHECK(!view.navigating());
        CHECK(preview.cursor().shape() == Qt::ArrowCursor);

        // The middle button pans without Space.
        view.zoom_to(2.0, QPointF(center));
        rect = liquify_image_rect(preview);
        send_mouse(preview, QEvent::MouseButtonPress, center, Qt::MiddleButton, Qt::MiddleButton);
        CHECK(preview.cursor().shape() == Qt::ClosedHandCursor);
        send_mouse(preview, QEvent::MouseMove, center + QPoint(33, -21), Qt::NoButton, Qt::MiddleButton);
        send_mouse(preview, QEvent::MouseButtonRelease, center + QPoint(33, -21), Qt::MiddleButton, Qt::NoButton);
        CHECK(liquify_image_rect(preview).topLeft() == rect.topLeft() + QPointF(33.0, -21.0));
        CHECK(preview.cursor().shape() == Qt::ArrowCursor);
        CHECK(!undo->isEnabled());
      },
      /*fixed_preview=*/false, source);
  CHECK(mesh.has_value() && mesh->is_identity());

  // With the Zoom tool's Scrubby Zoom ticked, Space+Ctrl drag zooms live instead.
  patchy::ui::CanvasNavigation scrubby;
  scrubby.scrubby_zoom = true;
  const auto scrubbed = drive_liquify(
      [&](QDialog&, QWidget& preview) {
        auto& view = liquify_view(preview);
        const QPoint center = preview.rect().center();
        view.zoom_to(1.0, QPointF(center));
        send_key_press(preview, Qt::Key_Space);
        send_mouse(preview, QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton, Qt::ControlModifier);
        send_mouse(preview, QEvent::MouseMove, center + QPoint(40, 0), Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
        CHECK(liquify_close(view.zoom(), std::pow(1.01, 40.0), 1e-9));
        send_mouse(preview, QEvent::MouseButtonRelease, center + QPoint(40, 0), Qt::LeftButton, Qt::NoButton,
                   Qt::ControlModifier);
        CHECK(liquify_close(view.zoom(), std::pow(1.01, 40.0), 1e-9));
        send_key_release(preview, Qt::Key_Space);
      },
      /*fixed_preview=*/false, source, scrubby);
  CHECK(scrubbed.has_value() && scrubbed->is_identity());
}

// Ctrl and Alt switch the Hand's drag between its modes while the button is down, and the
// view never jumps at a switch: pan, rectangle, pan again; Ctrl let go before the button
// drops the rectangle; Space let go mid-drag keeps the mode until the button comes up.
void ui_liquify_hand_drag_switches_modes_with_the_keys() {
  const auto source = liquify_detail_source(1600, 1200);
  const auto mesh = drive_liquify(
      [&](QDialog& dialog, QWidget& preview) {
        auto& view = liquify_view(preview);
        const QPoint a = preview.rect().center();
        view.zoom_to(1.0, QPointF(a));
        send_key_press(preview, Qt::Key_Space);
        const auto start = liquify_image_rect(preview);
        send_mouse(preview, QEvent::MouseButtonPress, a, Qt::LeftButton, Qt::LeftButton);
        send_mouse(preview, QEvent::MouseMove, a + QPoint(-40, 20), Qt::NoButton, Qt::LeftButton);
        const auto panned = liquify_image_rect(preview);
        CHECK(panned.topLeft() == start.topLeft() + QPointF(-40.0, 20.0));
        // Ctrl down: the rectangle starts where the pointer is; the view holds still.
        send_key_press(preview, Qt::Key_Control);
        CHECK(preview.cursor().shape() == Qt::BitmapCursor);
        CHECK(liquify_image_rect(preview) == panned);
        send_mouse(preview, QEvent::MouseMove, a + QPoint(60, 80), Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
        CHECK(liquify_image_rect(preview) == panned);
        // Ctrl up before the button: no zoom, and the pan goes on from here.
        send_key_release(preview, Qt::Key_Control, Qt::ControlModifier);
        CHECK(preview.cursor().shape() == Qt::ClosedHandCursor);
        CHECK(liquify_image_rect(preview) == panned);
        send_mouse(preview, QEvent::MouseMove, a + QPoint(75, 70), Qt::NoButton, Qt::LeftButton);
        CHECK(liquify_image_rect(preview).topLeft() == panned.topLeft() + QPointF(15.0, -10.0));
        // Alt down: the live zoom from here, then Alt up: the pan again, no jump.
        send_key_press(preview, Qt::Key_Alt);
        const auto before_zoom = liquify_image_rect(preview);
        send_mouse(preview, QEvent::MouseMove, a + QPoint(95, 70), Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
        CHECK(liquify_close(view.zoom(), std::pow(1.01, 20.0), 1e-9));
        send_key_release(preview, Qt::Key_Alt, Qt::AltModifier);
        const auto after_zoom = liquify_image_rect(preview);
        CHECK(after_zoom != before_zoom);
        send_mouse(preview, QEvent::MouseMove, a + QPoint(100, 76), Qt::NoButton, Qt::LeftButton);
        CHECK(liquify_rects_close(liquify_image_rect(preview), after_zoom.translated(5.0, 6.0), 1.01));
        // Space up mid-drag: the pan keeps going until the button comes up, whatever the keys.
        send_key_release(preview, Qt::Key_Space);
        const auto space_up = liquify_image_rect(preview);
        send_mouse(preview, QEvent::MouseMove, a + QPoint(110, 80), Qt::NoButton, Qt::LeftButton, Qt::ControlModifier);
        CHECK(liquify_rects_close(liquify_image_rect(preview), space_up.translated(10.0, 4.0), 1.01));
        const double zoom = view.zoom();
        send_mouse(preview, QEvent::MouseButtonRelease, a + QPoint(110, 80), Qt::LeftButton, Qt::NoButton);
        CHECK(view.zoom() == zoom);
        CHECK(!view.navigating());
        CHECK(preview.cursor().shape() == Qt::ArrowCursor);
        // The next plain drag is the brush's again.
        CHECK(!liquify_push_button(dialog, "liquifyUndoButton")->isEnabled());
        drag(preview, a, a + QPoint(20, 0));
        CHECK(liquify_push_button(dialog, "liquifyUndoButton")->isEnabled());
        liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
      },
      /*fixed_preview=*/false, source);
  CHECK(mesh.has_value() && mesh->is_identity());
}

// Space is the Hand wherever the keyboard focus is in the window: a focused check box or
// button is not pressed by it. A field that is typed in keeps the key.
void ui_liquify_space_works_from_any_focus_but_typing() {
  const auto source = liquify_detail_source(1600, 1200);
  const auto mesh = drive_liquify(
      [&](QDialog& dialog, QWidget& preview) {
        auto& view = liquify_view(preview);
        const QPoint center = preview.rect().center();
        view.zoom_to(1.0, QPointF(center));
        auto* show_mesh = dialog.findChild<QCheckBox*>(QStringLiteral("liquifyShowMeshCheck"));
        auto* restore = liquify_push_button(dialog, "liquifyRestoreAllButton");
        auto* size = dialog.findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"));
        CHECK(show_mesh != nullptr && size != nullptr);
        for (QWidget* focused : {static_cast<QWidget*>(show_mesh), static_cast<QWidget*>(restore)}) {
          focused->setFocus();
          QApplication::processEvents();
          CHECK(QApplication::focusWidget() == focused);
          QTest::keyPress(focused, Qt::Key_Space);
          QApplication::processEvents();
          CHECK(view.navigating());
          CHECK(preview.cursor().shape() == Qt::OpenHandCursor);
          const auto rect = liquify_image_rect(preview);
          drag(preview, center, center + QPoint(30, -20));
          CHECK(liquify_image_rect(preview).topLeft() == rect.topLeft() + QPointF(30.0, -20.0));
          QTest::keyRelease(focused, Qt::Key_Space);
          QApplication::processEvents();
          CHECK(!view.navigating());
          // The key pressed nothing.
          CHECK(!show_mesh->isChecked());
        }
        CHECK(!liquify_push_button(dialog, "liquifyUndoButton")->isEnabled());

        // In the Size field Space is typed ("5 mm"), and the drag is the brush's.
        size->setFocus();
        QApplication::processEvents();
        QTest::keyPress(size, Qt::Key_Space);
        QApplication::processEvents();
        CHECK(!view.navigating());
        CHECK(preview.cursor().shape() == Qt::ArrowCursor);
        QTest::keyRelease(size, Qt::Key_Space);
        QApplication::processEvents();
        // The plain drag is the brush's: Space never stayed held.
        drag(preview, center, center + QPoint(12, 0));
        CHECK(liquify_push_button(dialog, "liquifyUndoButton")->isEnabled());
        liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
      },
      /*fixed_preview=*/false, source);
  CHECK(mesh.has_value() && mesh->is_identity());
}

// A stroke lands where the pointer is on the layer at any zoom and pan, Alt still turns
// Twirl around without Space, and a stroke that leaves the layer and the window goes on
// from where the pointer is, as one step.
void ui_liquify_pointer_maps_to_the_layer_when_zoomed_and_panned() {
  const auto source = liquify_detail_source(1600, 1200);
  const QSize layer(source.width(), source.height());
  const double brush = 300.0;  // the dialog's default for this layer
  const auto stroke = [brush](patchy::LiquifyMesh& mesh, QPointF from, QPointF to, patchy::LiquifyTool tool) {
    mesh.apply_stroke(tool, from.x(), from.y(), from.x(), from.y(), brush, 50.0, 50.0);
    mesh.apply_stroke(tool, from.x(), from.y(), to.x(), to.y(), brush, 50.0, 50.0);
  };
  auto expected = patchy::ui::liquify_workspace_mesh(layer.width(), layer.height());
  const auto mesh = drive_liquify(
      [&](QDialog& dialog, QWidget& preview) {
        auto& view = liquify_view(preview);
        CHECK(dialog.findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"))->value() == static_cast<int>(brush));
        const QPoint center = preview.rect().center();
        // At Fit.
        QPoint from = center + QPoint(-80, -40);
        QPoint to = center + QPoint(-20, -10);
        stroke(expected, liquify_layer_point(preview, QPointF(from), layer),
               liquify_layer_point(preview, QPointF(to), layer), patchy::LiquifyTool::ForwardWarp);
        drag(preview, from, to);
        // Zoomed to 200% about an off-center point, then panned.
        view.zoom_to(2.0, QPointF(center + QPoint(120, 70)));
        send_key_press(preview, Qt::Key_Space);
        drag(preview, center, center + QPoint(-57, 33));
        send_key_release(preview, Qt::Key_Space);
        from = center + QPoint(40, 30);
        to = center + QPoint(90, -25);
        const auto zoomed_from = liquify_layer_point(preview, QPointF(from), layer);
        const auto zoomed_to = liquify_layer_point(preview, QPointF(to), layer);
        // 200%: 50 widget pixels are 25 layer pixels.
        CHECK(liquify_close(zoomed_to.x() - zoomed_from.x(), 25.0, 1e-6));
        stroke(expected, zoomed_from, zoomed_to, patchy::LiquifyTool::ForwardWarp);
        drag(preview, from, to);
        // Alt reverses Twirl, with no Space (Rate 1: no dab from holding still).
        dialog.findChild<QSpinBox*>(QStringLiteral("liquifyRateSpin"))->setValue(1);
        QTest::mouseClick(liquify_tool_button(dialog, "liquifyTwirlTool"), Qt::LeftButton);
        from = center + QPoint(-60, 50);
        const auto twirl_at = liquify_layer_point(preview, QPointF(from), layer);
        stroke(expected, twirl_at, twirl_at, patchy::LiquifyTool::TwirlCounterClockwise);
        send_mouse(preview, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, Qt::AltModifier);
        send_mouse(preview, QEvent::MouseMove, from, Qt::NoButton, Qt::LeftButton, Qt::AltModifier);
        send_mouse(preview, QEvent::MouseButtonRelease, from, Qt::LeftButton, Qt::NoButton, Qt::AltModifier);
        QTest::mouseClick(liquify_tool_button(dialog, "liquifyWarpTool"), Qt::LeftButton);

        // Out of the layer and the window and back: the brush goes on from each place.
        view.zoom_to(1.0, QPointF(center));
        send_key_press(preview, Qt::Key_Space);
        drag(preview, center, center + QPoint(2000, 2000));  // the layer's top left corner in view
        send_key_release(preview, Qt::Key_Space);
        const auto rect = liquify_image_rect(preview);
        const QPoint inside = (rect.topLeft() + QPointF(60.0, 50.0)).toPoint();
        const QPoint outside_window(-140, -90);
        const QPoint back = inside + QPoint(30, 10);
        CHECK(!rect.contains(QPointF(outside_window)) && !preview.rect().contains(outside_window));
        const auto p0 = liquify_layer_point(preview, QPointF(inside), layer);
        const auto p1 = liquify_layer_point(preview, QPointF(outside_window), layer);
        const auto p2 = liquify_layer_point(preview, QPointF(back), layer);
        CHECK(p1.x() < 0.0 && p1.y() < 0.0);
        expected.apply_stroke(patchy::LiquifyTool::ForwardWarp, p0.x(), p0.y(), p0.x(), p0.y(), brush, 50.0, 50.0);
        expected.apply_stroke(patchy::LiquifyTool::ForwardWarp, p0.x(), p0.y(), p1.x(), p1.y(), brush, 50.0, 50.0);
        expected.apply_stroke(patchy::LiquifyTool::ForwardWarp, p1.x(), p1.y(), p2.x(), p2.y(), brush, 50.0, 50.0);
        const int steps_before = preview.property("liquifyUndoSteps").toInt();
        send_mouse(preview, QEvent::MouseButtonPress, inside, Qt::LeftButton, Qt::LeftButton);
        send_mouse(preview, QEvent::MouseMove, outside_window, Qt::NoButton, Qt::LeftButton);
        send_mouse(preview, QEvent::MouseMove, back, Qt::NoButton, Qt::LeftButton);
        send_mouse(preview, QEvent::MouseButtonRelease, back, Qt::LeftButton, Qt::NoButton);
        CHECK(preview.property("liquifyUndoSteps").toInt() == steps_before + 1);
        // A press beside the layer is no stroke and no step.
        const QPoint beside = (rect.topLeft() - QPointF(8.0, 8.0)).toPoint();
        CHECK(preview.rect().contains(beside));
        drag(preview, beside, beside + QPoint(3, 3));
        CHECK(preview.property("liquifyUndoSteps").toInt() == steps_before + 1);
      },
      /*fixed_preview=*/false, source);
  CHECK(liquify_meshes_equal(mesh, expected));
}

// Zoomed in on a layer larger than the proxy, the preview shows the layer's own pixels with
// the warp applied: at 100% each widget pixel is the pixel Apply writes there. Only the
// visible part renders, from the layer or from a half-size copy below 50%. The
// transparency checkerboard, Preview off, the freeze overlay, the mesh and an unselected
// area all sit where the pixels are.
void ui_liquify_zoomed_view_shows_layer_pixels_that_match_apply() {
  const auto source = liquify_detail_source(2400, 1800);
  const QSize layer(source.width(), source.height());
  // Selected: everything left of x = 1500.
  const QRegion selection(QRect(0, 0, 1500, 1800));
  QImage warped_shot, original_shot, tinted_shot, clear_mask_shot, meshed_shot, half_shot;
  QRectF rect_at_100, rect_at_400;
  QPointF frozen_layer_point;
  int level_at_fit = 0, level_at_100 = -9, level_at_50 = -9, level_at_75 = -9;
  QRect region_at_100, region_at_50, region_at_75;
  QSize widget_size;
  const auto mesh = drive_liquify(
      [&](QDialog& dialog, QWidget& preview) {
        auto& view = liquify_view(preview);
        widget_size = preview.size();
        const QPoint center = preview.rect().center();
        (void)liquify_preview_grab(preview);
        level_at_fit = preview.property("liquifyViewLevel").toInt();
        // A large warp at Fit, across the middle of the layer.
        drag(preview, center + QPoint(-60, -20), center + QPoint(0, 10));
        // 100% about the middle: the clear band and the selection's edge are in view.
        view.zoom_to(1.0, QPointF(center));
        send_key_press(preview, Qt::Key_Space);
        drag(preview, center, center + QPoint(-180, 0));
        send_key_release(preview, Qt::Key_Space);
        rect_at_100 = liquify_image_rect(preview);
        warped_shot = liquify_preview_grab(preview);
        level_at_100 = preview.property("liquifyViewLevel").toInt();
        region_at_100 = preview.property("liquifyViewRegion").toRect();
        dialog.findChild<QCheckBox*>(QStringLiteral("liquifyPreviewCheck"))->setChecked(false);
        original_shot = liquify_preview_grab(preview);
        dialog.findChild<QCheckBox*>(QStringLiteral("liquifyPreviewCheck"))->setChecked(true);

        // A frozen spot, with the overlay on and off.
        QTest::mouseClick(liquify_tool_button(dialog, "liquifyFreezeTool"), Qt::LeftButton);
        dialog.findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"))->setValue(60);
        dialog.findChild<QSpinBox*>(QStringLiteral("liquifyPressureSpin"))->setValue(100);
        const QPoint frozen_at = center + QPoint(-200, -150);
        frozen_layer_point = liquify_layer_point(preview, QPointF(frozen_at), layer);
        for (int dab = 0; dab < 4; ++dab) {
          drag(preview, frozen_at, frozen_at + QPoint(1, 0));
        }
        tinted_shot = liquify_preview_grab(preview);
        dialog.findChild<QCheckBox*>(QStringLiteral("liquifyShowMaskCheck"))->setChecked(false);
        clear_mask_shot = liquify_preview_grab(preview);

        // 400% on the layer's bottom right corner, which no stroke reached: a grid line
        // about every 16 px, on nodes.
        view.zoom_to(4.0, QPointF(center));
        send_key_press(preview, Qt::Key_Space);
        drag(preview, center, center + QPoint(-9000, -9000));
        send_key_release(preview, Qt::Key_Space);
        rect_at_400 = liquify_image_rect(preview);
        const auto plain = liquify_preview_grab(preview);
        dialog.findChild<QCheckBox*>(QStringLiteral("liquifyShowMeshCheck"))->setChecked(true);
        meshed_shot = liquify_preview_grab(preview);
        CHECK(meshed_shot != plain);
        dialog.findChild<QCheckBox*>(QStringLiteral("liquifyShowMeshCheck"))->setChecked(false);

        // 75% renders from the layer, 50% from its half-size copy; both stay near the
        // widget's own size.
        view.zoom_to(0.75, QPointF(center));
        (void)liquify_preview_grab(preview);
        level_at_75 = preview.property("liquifyViewLevel").toInt();
        region_at_75 = preview.property("liquifyViewRegion").toRect();
        view.zoom_to(0.5, QPointF(center));
        half_shot = liquify_preview_grab(preview);
        level_at_50 = preview.property("liquifyViewLevel").toInt();
        region_at_50 = preview.property("liquifyViewRegion").toRect();
      },
      /*fixed_preview=*/false, source, {}, selection);
  CHECK(mesh.has_value() && !mesh->is_identity());
  if (!mesh.has_value() || warped_shot.isNull()) {
    return;
  }
  std::filesystem::create_directories("test-artifacts/liquify");
  save_image_artifact("liquify/zoomed-100", warped_shot);
  save_image_artifact("liquify/zoomed-50", half_shot);
  CHECK(level_at_fit == -1);  // the proxy
  CHECK(level_at_100 == 0 && level_at_75 == 0 && level_at_50 == 1);
  // Bounded by the widget, never the layer.
  CHECK(region_at_100.width() <= widget_size.width() + 4 && region_at_100.height() <= widget_size.height() + 4);
  CHECK(region_at_75.width() <= widget_size.width() * 4 / 3 + 6);
  CHECK(region_at_50.width() <= widget_size.width() + 4 && region_at_50.height() <= widget_size.height() + 4);
  CHECK(region_at_100.width() < layer.width() / 2);

  // What Apply writes: the mesh rendered on the full layer, unselected pixels untouched.
  // The freeze strokes moved nothing, so the mesh at the end renders what the 100% shots show.
  const auto applied = mesh->render(source);
  CHECK(applied.has_value());
  if (!applied.has_value()) {
    return;
  }
  const int left = static_cast<int>(rect_at_100.left());
  const int top = static_cast<int>(rect_at_100.top());
  CHECK(rect_at_100.left() == left && rect_at_100.top() == top);
  int warped_pixels = 0, checker_pixels = 0, unselected_pixels = 0, changed_pixels = 0, mismatches = 0;
  for (int wy = 2; wy < warped_shot.height() - 2; ++wy) {
    for (int wx = 2; wx < warped_shot.width() - 2; ++wx) {
      const int lx = wx - left;
      const int ly = wy - top;
      if (lx < 0 || ly < 0 || lx >= layer.width() || ly >= layer.height()) {
        continue;
      }
      const bool selected = lx < 1500;
      const auto* expected = selected ? applied->pixel(lx, ly) : source.pixel(lx, ly);
      const auto actual = warped_shot.pixelColor(wx, wy);
      if (expected[3] == 255U) {
        const bool same = actual == QColor(expected[0], expected[1], expected[2]);
        mismatches += same ? 0 : 1;
        ++(selected ? warped_pixels : unselected_pixels);
        const auto* untouched = source.pixel(lx, ly);
        changed_pixels += selected && !std::equal(expected, expected + 4, untouched) ? 1 : 0;
      } else if (expected[3] == 0U) {
        // The checkerboard: 8 px squares from the layer's corner.
        const bool dark = ((lx / 8) + (ly / 8)) % 2 == 0;
        const auto square = dark ? patchy::ui::checkerboard_dark_square() : patchy::ui::checkerboard_light_square();
        mismatches += actual == square ? 0 : 1;
        ++checker_pixels;
      }
      // Preview off: the layer's own pixel.
      const auto* plain = source.pixel(lx, ly);
      if (plain[3] == 255U) {
        mismatches += original_shot.pixelColor(wx, wy) == QColor(plain[0], plain[1], plain[2]) ? 0 : 1;
      }
    }
  }
  std::printf("[INFO] liquify 100%%: %d warped, %d changed by the warp, %d unselected, %d checkerboard, %d mismatches\n",
              warped_pixels, changed_pixels, unselected_pixels, checker_pixels, mismatches);
  CHECK(mismatches == 0);
  CHECK(warped_pixels > 100000 && changed_pixels > 5000 && unselected_pixels > 5000 && checker_pixels > 500);

  // The freeze overlay sits on the frozen spot (bluer there, the same elsewhere), and
  // goes with its check box.
  const QPoint frozen_widget(static_cast<int>(std::lround(frozen_layer_point.x())) + left,
                             static_cast<int>(std::lround(frozen_layer_point.y())) + top);
  CHECK(tinted_shot.pixelColor(frozen_widget).blue() > warped_shot.pixelColor(frozen_widget).blue() + 40);
  CHECK(tinted_shot.pixelColor(frozen_widget + QPoint(120, 0)) == warped_shot.pixelColor(frozen_widget + QPoint(120, 0)));
  CHECK(clear_mask_shot == warped_shot);

  // The mesh's lines run along nodes: at 400% a line on every node column that is a
  // multiple of the line step (the first step that is 16 px or more), and nothing drawn
  // halfway between two lines.
  const auto workspace = patchy::ui::liquify_workspace_mesh(layer.width(), layer.height());
  const double node_step = (layer.width() - 1.0) / (workspace.columns() - 1);
  const double node_pixels = node_step * 4.0;
  const int line_step = static_cast<int>(std::ceil(16.0 / node_pixels));
  const int first_node =
      (static_cast<int>(std::ceil((0.0 - rect_at_400.left()) / node_pixels / line_step)) + 6) * line_step;
  const double line_x = rect_at_400.left() + (first_node * node_step + 0.5) * 4.0;
  const double gap_x = line_x + node_pixels * line_step / 2.0;
  const auto column_ink = [&](double x) {
    // How light the column is on average: a drawn line pulls it toward the light pen.
    long long sum = 0;
    int count = 0;
    for (int y = 40; y < meshed_shot.height() - 40; ++y) {
      const auto color = meshed_shot.pixelColor(static_cast<int>(std::floor(x)), y);
      sum += color.red() + color.green() + color.blue();
      ++count;
    }
    return static_cast<double>(sum) / std::max(1, count);
  };
  // Compare a line with the gap beside it.
  std::printf("[INFO] liquify mesh column ink: line %.1f gap %.1f\n", column_ink(line_x), column_ink(gap_x));
  CHECK(std::abs(column_ink(line_x) - column_ink(gap_x)) > 20.0);
}

// After a brush move only the part of the preview the move changed renders again, a pan
// renders only the strips that came into view, and the fitted view's image is brought up
// to date for strokes made while zoomed in. Each of those must show exactly what a render
// of everything shows: at 100%, at 50% (the half-size copy) and at Fit (the proxy).
void ui_liquify_partial_renders_match_a_full_render() {
  const auto source = liquify_detail_source(2400, 1800);
  const QRegion selection(QRect(0, 0, 1500, 1800));
  int compared = 0;
  const auto mesh = drive_liquify(
      [&](QDialog& dialog, QWidget& preview) {
        auto& view = liquify_view(preview);
        auto* show_mask = dialog.findChild<QCheckBox*>(QStringLiteral("liquifyShowMaskCheck"));
        auto* size = dialog.findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"));
        const QPoint center = preview.rect().center();
        // What is on screen now against the same view rendered from nothing (the check
        // box drops both images).
        const auto matches_full_render = [&](const char* what) {
          const auto partial = liquify_preview_grab(preview);
          show_mask->setChecked(false);
          (void)liquify_preview_grab(preview);
          show_mask->setChecked(true);
          const auto full = liquify_preview_grab(preview);
          if (partial != full) {
            save_image_artifact("ui_liquify_partial_actual", partial);
            save_image_artifact("ui_liquify_partial_expected", full);
            patchy::test::report_failure(std::string("partial render differs from a full one: ") + what);
          }
          ++compared;
        };
        const auto stroke = [&](const char* tool, int brush, QPoint from, QPoint to) {
          QTest::mouseClick(liquify_tool_button(dialog, tool), Qt::LeftButton);
          size->setValue(brush);
          send_mouse(preview, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
          (void)liquify_preview_grab_keeping_the_stroke(preview);
          const QPoint mid = (from + to) / 2;
          send_mouse(preview, QEvent::MouseMove, mid, Qt::NoButton, Qt::LeftButton);
          (void)liquify_preview_grab_keeping_the_stroke(preview);
          send_mouse(preview, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
          send_mouse(preview, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        };
        dialog.findChild<QSpinBox*>(QStringLiteral("liquifyRateSpin"))->setValue(1);
        (void)liquify_preview_grab(preview);  // the proxy's image exists before any stroke

        view.zoom_to(1.0, QPointF(center));
        (void)liquify_preview_grab(preview);
        stroke("liquifyWarpTool", 120, center + QPoint(-80, -30), center + QPoint(-20, 10));
        matches_full_render("a warp at 100%");
        stroke("liquifyFreezeTool", 70, center + QPoint(60, 40), center + QPoint(90, 60));
        stroke("liquifyTwirlTool", 160, center + QPoint(40, 20), center + QPoint(48, 26));
        stroke("liquifyBloatTool", 90, center + QPoint(-120, 80), center + QPoint(-110, 84));
        matches_full_render("freeze, twirl and bloat at 100%");
        // A stroke out of the view on one side, then pans that bring new strips in.
        stroke("liquifyWarpTool", 200, center + QPoint(150, -100), QPoint(preview.width() + 60, 40));
        send_key_press(preview, Qt::Key_Space);
        drag(preview, center, center + QPoint(-90, 35));
        (void)liquify_preview_grab(preview);
        drag(preview, center, center + QPoint(37, -120));
        send_key_release(preview, Qt::Key_Space);
        matches_full_render("after pans at 100%");
        // Zooming in keeps the level and shrinks the region; out again widens it.
        view.zoom_to(1.5, QPointF(center + QPoint(30, 20)));
        (void)liquify_preview_grab(preview);
        view.zoom_to(1.0, QPointF(center));
        matches_full_render("after a zoom in and out");

        // The half-size copy, with strokes of its own.
        view.zoom_to(0.5, QPointF(center));
        (void)liquify_preview_grab(preview);
        CHECK(preview.property("liquifyViewLevel").toInt() == 1);
        stroke("liquifyWarpTool", 150, center + QPoint(-40, -60), center + QPoint(10, -20));
        stroke("liquifySmoothTool", 200, center + QPoint(-10, -30), center + QPoint(10, -20));
        matches_full_render("strokes at 50%");

        // Fit: the proxy's image takes every stroke made since it was last shown.
        view.zoom_to_fit();
        matches_full_render("the proxy after strokes made zoomed in");
        stroke("liquifyPuckerTool", 300, center + QPoint(-30, 30), center + QPoint(-20, 34));
        stroke("liquifyThawTool", 120, center + QPoint(20, 10), center + QPoint(40, 22));
        matches_full_render("strokes at Fit");
        // Undo and redo change the field a tile at a time.
        liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
        liquify_key(preview, Qt::Key_Z, Qt::ControlModifier);
        matches_full_render("after two undos");
        view.zoom_to(1.0, QPointF(center));
        liquify_key(preview, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
        matches_full_render("after a redo at 100%");
      },
      /*fixed_preview=*/false, source, {}, selection);
  CHECK(mesh.has_value() && !mesh->is_identity());
  CHECK(compared == 9);
}

// A compositor that delivers every motion of a fast mouse (Wayland) queues many moves a
// frame, and on the workspace's fine grid a large brush's dab is no longer free. Moves that
// arrive one a pass are each applied, as before; of a burst only those a dab spacing (a
// tenth of the brush) from the last applied point and the newest; a move still waiting
// is applied before the release, and the stroke is one step.
void ui_liquify_stroke_applies_queued_moves_by_dab_spacing() {
  const auto source = liquify_detail_source(1600, 1200);
  const QSize layer(source.width(), source.height());
  const double brush = 300.0;  // dabs 30 px apart
  auto expected = patchy::ui::liquify_workspace_mesh(layer.width(), layer.height());
  const auto mesh = drive_liquify(
      [&](QDialog&, QWidget& preview) {
        auto& view = liquify_view(preview);
        const QPoint center = preview.rect().center();
        view.zoom_to(1.0, QPointF(center));
        const auto at = [&](QPoint widget) { return liquify_layer_point(preview, QPointF(widget), layer); };
        const auto segment = [&](QPoint from, QPoint to) {
          const auto a = at(from);
          const auto b = at(to);
          expected.apply_stroke(patchy::LiquifyTool::ForwardWarp, a.x(), a.y(), b.x(), b.y(), brush, 50.0, 50.0);
        };
        const auto deliver = [&preview](QPoint position) {
          QMouseEvent event(QEvent::MouseMove, QPointF(position), QPointF(preview.mapToGlobal(position)),
                            Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
          QApplication::sendEvent(&preview, &event);
        };
        const QPoint start = center + QPoint(-150, -40);
        segment(start, start);
        send_mouse(preview, QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        // Thirty moves of 4 px in one pass: applied at 32, 64 and 96 px, and the newest.
        for (int step = 1; step <= 30; ++step) {
          deliver(start + QPoint(step * 4, 0));
        }
        QApplication::processEvents();
        segment(start, start + QPoint(32, 0));
        segment(start + QPoint(32, 0), start + QPoint(64, 0));
        segment(start + QPoint(64, 0), start + QPoint(96, 0));
        segment(start + QPoint(96, 0), start + QPoint(120, 0));
        CHECK(preview.property("liquifyStrokePointsSkipped").toInt() == 26);
        // One move a pass: applied, however short.
        send_mouse(preview, QEvent::MouseMove, start + QPoint(122, 3), Qt::NoButton, Qt::LeftButton);
        segment(start + QPoint(120, 0), start + QPoint(122, 3));
        CHECK(preview.property("liquifyStrokePointsSkipped").toInt() == 26);
        // Two moves and the release before the pass ends: the first is under the spacing
        // and skipped, the newest lands before the stroke closes.
        deliver(start + QPoint(125, 6));
        deliver(start + QPoint(131, 12));
        send_mouse(preview, QEvent::MouseButtonRelease, start + QPoint(131, 12), Qt::LeftButton, Qt::NoButton);
        segment(start + QPoint(122, 3), start + QPoint(131, 12));
        CHECK(preview.property("liquifyStrokePointsSkipped").toInt() == 27);
        CHECK(preview.property("liquifyUndoSteps").toInt() == 1);
      },
      /*fixed_preview=*/false, source);
  CHECK(liquify_meshes_equal(mesh, expected));
}

// A 5 px brush changes a 4000 px layer where it is dragged, zoomed in: on the grid the
// workspace used to edit (one node every 44 px of this layer) it did nothing.
void ui_liquify_small_brush_changes_a_large_layer() {
  const auto source = liquify_detail_source(4000, 3000);
  const QSize layer(source.width(), source.height());
  QPointF from_layer, to_layer;
  const auto mesh = drive_liquify(
      [&](QDialog& dialog, QWidget& preview) {
        auto& view = liquify_view(preview);
        auto* size = dialog.findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"));
        size->setValue(5);
        dialog.findChild<QSpinBox*>(QStringLiteral("liquifyPressureSpin"))->setValue(100);
        const QPoint center = preview.rect().center();
        view.zoom_to(4.0, QPointF(center));
        const QPoint from = center + QPoint(-37, 13);
        const QPoint to = from + QPoint(48, 0);  // 12 layer pixels
        from_layer = liquify_layer_point(preview, QPointF(from), layer);
        to_layer = liquify_layer_point(preview, QPointF(to), layer);
        // The brush outline is the brush at this zoom: 5 px on the layer, 20 px across here.
        const auto clean = liquify_preview_grab(preview);
        send_mouse(preview, QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
        const auto hovering = preview.grab().toImage();
        const auto ring = [&](int radius) {
          return hovering.pixelColor(from + QPoint(radius, 0)) != clean.pixelColor(from + QPoint(radius, 0)) ||
                 hovering.pixelColor(from + QPoint(0, radius)) != clean.pixelColor(from + QPoint(0, radius));
        };
        CHECK(ring(10) && !ring(4) && !ring(17));
        drag(preview, from, to);
        CHECK(preview.property("liquifyUndoSteps").toInt() == 1);
        // A stroke this small is a few kilobytes of history, not a copy of the grid.
        CHECK(preview.property("liquifyHistoryBytes").toULongLong() < (128ULL << 10));
      },
      /*fixed_preview=*/false, source);
  CHECK(mesh.has_value() && !mesh->is_identity());
  if (!mesh.has_value()) {
    return;
  }
  CHECK(mesh->columns() == 1335 && mesh->rows() == 1001);  // a node every 3 px
  const auto applied = mesh->render(source);
  CHECK(applied.has_value());
  if (!applied.has_value()) {
    return;
  }
  // Pixels changed along the stroke, and nowhere 20 px from it.
  int near_changed = 0, far_changed = 0;
  const int y0 = static_cast<int>(std::lround(from_layer.y()));
  const int x0 = static_cast<int>(std::lround(from_layer.x()));
  const int x1 = static_cast<int>(std::lround(to_layer.x()));
  for (int y = y0 - 60; y <= y0 + 60; ++y) {
    for (int x = x0 - 60; x <= x1 + 60; ++x) {
      // The layer is opaque here but for its clear band, whose pixels carry no color once rendered.
      const bool changed = applied->pixel(x, y)[3] != source.pixel(x, y)[3] ||
                           (source.pixel(x, y)[3] != 0U &&
                            !std::equal(applied->pixel(x, y), applied->pixel(x, y) + 3, source.pixel(x, y)));
      const bool near = y >= y0 - 4 && y <= y0 + 4 && x >= x0 - 4 && x <= x1 + 4;
      const bool far = y < y0 - 20 || y > y0 + 20 || x < x0 - 20 || x > x1 + 20;
      near_changed += changed && near ? 1 : 0;
      far_changed += changed && far ? 1 : 0;
    }
  }
  std::printf("[INFO] liquify 5 px brush on 4000x3000: %d pixels changed along the stroke, %d far from it\n",
              near_changed, far_changed);
  CHECK(near_changed > 30);
  CHECK(far_changed == 0);
}

// The history holds node tiles, so strokes on the fine grid of a large layer stay small;
// whole-field steps (Restore All) are megabytes there and the byte budget drops the
// oldest first, never the newest. A small layer keeps its 100 steps.
void ui_liquify_history_stays_within_its_byte_budget() {
  const auto source = liquify_detail_source(4000, 3000);
  const auto mesh = drive_liquify(
      [&](QDialog& dialog, QWidget& preview) {
        const QPoint center = preview.rect().center();
        auto* restore = liquify_push_button(dialog, "liquifyRestoreAllButton");
        auto* undo = liquify_push_button(dialog, "liquifyUndoButton");
        const auto bytes = [&] { return preview.property("liquifyHistoryBytes").toULongLong(); };
        const auto steps = [&] { return preview.property("liquifyUndoSteps").toInt(); };
        dialog.findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"))->setValue(40);
        drag(preview, center, center + QPoint(10, 4));
        const auto stroke_bytes = bytes();
        CHECK(steps() == 1);
        CHECK(stroke_bytes > 0U && stroke_bytes < (2ULL << 20));
        QTest::mouseClick(restore, Qt::LeftButton);
        const auto whole_bytes = bytes() - stroke_bytes;
        // One whole-field step of this grid: 9 bytes a node.
        const auto grid = patchy::ui::liquify_workspace_mesh(source.width(), source.height());
        CHECK(whole_bytes >= static_cast<unsigned long long>(grid.columns()) * grid.rows() * 9ULL);
        CHECK(whole_bytes > (8ULL << 20));
        const int rounds = static_cast<int>(patchy::ui::kLiquifyHistoryByteBudget / whole_bytes) + 4;
        for (int round = 0; round < rounds; ++round) {
          drag(preview, center + QPoint(round, 0), center + QPoint(round + 10, 4));
          QTest::mouseClick(restore, Qt::LeftButton);
          CHECK(bytes() <= patchy::ui::kLiquifyHistoryByteBudget);
        }
        std::printf("[INFO] liquify history on 4000x3000: stroke %llu bytes, Restore All %llu bytes, %d steps kept of %d\n",
                    static_cast<unsigned long long>(stroke_bytes), static_cast<unsigned long long>(whole_bytes),
                    steps(), 2 + 2 * rounds);
        CHECK(steps() < 2 + 2 * rounds);
        CHECK(steps() >= 8);
        // The steps that are kept still undo: the newest is the last Restore All.
        QTest::mouseClick(undo, Qt::LeftButton);
        const int kept = steps();
        for (int step = 0; step < kept; ++step) {
          QTest::mouseClick(undo, Qt::LeftButton);
        }
        CHECK(!undo->isEnabled());
        CHECK(bytes() <= patchy::ui::kLiquifyHistoryByteBudget);
        // Back at the last undone step's state: redo everything, ending on a reset mesh.
        auto* redo = liquify_push_button(dialog, "liquifyRedoButton");
        while (redo->isEnabled()) {
          QTest::mouseClick(redo, Qt::LeftButton);
        }
      },
      /*fixed_preview=*/false, source);
  CHECK(mesh.has_value() && mesh->is_identity());
}

// A 4000x3000 layer with fine detail (thin rings, a hatch, small lettering): what a zoomed
// view has to show sharply.
patchy::PixelBuffer liquify_zoom_shot_source() {
  QImage image(4000, 3000, QImage::Format_RGBA8888);
  QPainter painter(&image);
  QLinearGradient sky(0.0, 0.0, 0.0, image.height());
  sky.setColorAt(0.0, QColor(46, 58, 110));
  sky.setColorAt(0.55, QColor(196, 104, 92));
  sky.setColorAt(1.0, QColor(238, 190, 120));
  painter.fillRect(image.rect(), sky);
  painter.setRenderHint(QPainter::Antialiasing, true);
  const QPointF center(2000.0, 1500.0);
  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(250, 236, 200));
  painter.drawEllipse(center, 420.0, 420.0);
  painter.setBrush(Qt::NoBrush);
  for (int ring = 0; ring < 40; ++ring) {
    painter.setPen(QPen(QColor(60, 40, 70, 200), ring % 5 == 0 ? 3.0 : 1.0));
    painter.drawEllipse(center, 60.0 + ring * 9.0, 60.0 + ring * 9.0);
  }
  painter.setPen(QPen(QColor(30, 30, 40, 160), 1.0));
  for (int line = -3000; line < 4000; line += 12) {
    painter.drawLine(QPointF(line, 2300.0), QPointF(line + 700.0, 3000.0));
  }
  QFont font(QStringLiteral("Arial"));
  painter.setPen(QColor(24, 26, 34));
  for (int row = 0; row < 6; ++row) {
    font.setPixelSize(64 - row * 9);
    painter.setFont(font);
    painter.drawText(QPointF(1560.0, 1330.0 + row * 70.0), QStringLiteral("Liquify zoom 100% 200% 400%"));
  }
  painter.end();
  return patchy::ui::pixels_from_image_rgba(image);
}

// Issue 867 shot: the workspace zoomed to 200% on a 4000x3000 layer, a small brush over
// the lettering, the zoom row under the preview, in Dark and Light.
void ui_liquify_zoomed_dialog_captures_in_both_schemes() {
  const auto source = liquify_zoom_shot_source();
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer restorer(scheme);
    const auto name = std::string(scheme == patchy::ui::ColorSchemePreference::Dark ? "liquify/after-zoom-dark"
                                                                                        : "liquify/after-zoom-light");
    (void)drive_liquify(
        [&](QDialog& dialog, QWidget& preview) {
          auto& view = liquify_view(preview);
          const QPoint center = preview.rect().center();
          view.zoom_to(2.0, QPointF(center));
          dialog.findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"))->setValue(40);
          dialog.findChild<QSpinBox*>(QStringLiteral("liquifyPressureSpin"))->setValue(100);
          drag(preview, center + QPoint(-150, -40), center + QPoint(-110, -70));
          drag(preview, center + QPoint(-20, 30), center + QPoint(20, 60));
          QTest::mouseClick(liquify_tool_button(dialog, "liquifyBloatTool"), Qt::LeftButton);
          dialog.findChild<QSpinBox*>(QStringLiteral("liquifySizeSpin"))->setValue(90);
          for (int dab = 0; dab < 6; ++dab) {
            drag(preview, center + QPoint(130, -60), center + QPoint(131, -60));
          }
          send_mouse(preview, QEvent::MouseMove, center + QPoint(130, -60), Qt::NoButton, Qt::NoButton);
          QApplication::processEvents();
          CHECK(view.zoom() == 2.0);
          CHECK(preview.property("liquifyViewLevel").toInt() == 0);
          std::filesystem::create_directories("test-artifacts/liquify");
          save_widget_artifact(name, dialog);
          dialog.reject();
        },
        /*fixed_preview=*/false, source);
  }
}

// Dialog previews (the Filter Gallery, filter dialogs, Develop Raw) show transparency with
// the canvas's light checkerboard in both schemes; Dark once drew darkened squares.
void ui_dialog_preview_checkerboard_matches_the_canvas_in_both_schemes() {
  for (const auto scheme : {patchy::ui::ColorSchemePreference::Dark, patchy::ui::ColorSchemePreference::Light}) {
    ColorSchemeRestorer restorer(scheme);
    patchy::ui::ZoomableImagePreview preview;
    preview.resize(200, 160);
    QImage clear(96, 64, QImage::Format_ARGB32_Premultiplied);
    clear.fill(Qt::transparent);
    {
      QPainter ink(&clear);
      ink.fillRect(QRect(4, 8, 20, 48), Qt::black);  // a stroke, clear of the sampled center
    }
    preview.set_image(clear);
    preview.show();
    QApplication::processEvents();
    const auto shot = preview.grab().toImage();
    std::filesystem::create_directories("test-artifacts/liquify");
    save_image_artifact(scheme == patchy::ui::ColorSchemePreference::Dark ? "liquify/dialog-preview-dark"
                                                                          : "liquify/dialog-preview-light",
                        shot);
    const auto center = QPoint(shot.width() / 2, shot.height() / 2);
    std::set<QRgb> squares;
    for (int dx = -12; dx <= 12; dx += 12) {
      const auto color = shot.pixelColor(center + QPoint(dx, 0));
      CHECK(color.red() == color.green() && color.green() == color.blue());
      CHECK(color.red() == 188 || color.red() == 236);
      squares.insert(color.rgb());
    }
    CHECK(squares.size() == 2U);
    CHECK(shot.pixelColor(2, 2) == patchy::ui::theme().canvas_backdrop);
  }
}

void ui_liquify_preview_selection_preserves_sample_mapping() {
  for (const auto size : {QSize(83, 61), QSize(1001, 773), QSize(1024, 1), QSize(1, 1024)}) {
    auto proxy_size = size;
    if (std::max(size.width(), size.height()) > 720) {
      proxy_size.scale(QSize(720, 720), Qt::KeepAspectRatio);
      proxy_size = proxy_size.expandedTo(QSize(1, 1));
    }
    patchy::PixelBuffer source(size.width(), size.height(), patchy::PixelFormat::rgba8());
    for (int y = 0; y < source.height(); ++y) {
      for (int x = 0; x < source.width(); ++x) {
        auto* pixel = source.pixel(x, y);
        pixel[0] = static_cast<std::uint8_t>((x * 17 + y * 3) % 256);
        pixel[1] = static_cast<std::uint8_t>((x * 5 + y * 19) % 256);
        pixel[2] = 90;
        pixel[3] = 255;
      }
    }
    const patchy::Rect bounds{-13, 7, size.width(), size.height()};
    const QRegion selection = QRegion(QRect(bounds.x - 5, bounds.y - 3,
                                            5 + std::max(1, size.width() / 2),
                                            3 + std::max(1, size.height() / 2)))
                                  .united(QRect(bounds.x + size.width() - 1,
                                                bounds.y + size.height() - 1, 3, 3));
    QImage actual;
    QSize widget_size;
    std::exception_ptr driver_error;
    QTimer::singleShot(0, [&] {
      auto* dialog = find_top_level_dialog(QStringLiteral("liquifyDialog"));
      try {
        CHECK(dialog != nullptr);
        auto* preview = dialog->findChild<QWidget*>(QStringLiteral("liquifyPreview"));
        auto* bloat = dialog->findChild<QToolButton*>(QStringLiteral("liquifyBloatTool"));
        CHECK(preview != nullptr && bloat != nullptr);
        // Inspect proxy pixels at 1:1. QWidget's backing store and an ARGB32
        // QImage take different rounding paths when resampling for display.
        preview->setFixedSize(proxy_size + QSize(24, 24));
        QTest::mouseClick(bloat, Qt::LeftButton);
        QTest::mouseClick(preview, Qt::LeftButton, Qt::NoModifier,
                          QPoint(12 + proxy_size.width() / 3, 12 + proxy_size.height() / 3));
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(preview, &leave);
        widget_size = preview->size();
        actual = preview->grab().toImage().convertToFormat(QImage::Format_ARGB32);
        dialog->accept();
      } catch (...) {
        driver_error = std::current_exception();
        if (dialog != nullptr) {
          dialog->reject();
        }
      }
    });
    const auto mesh = patchy::ui::request_liquify(nullptr, source, bounds, selection);
    if (driver_error) {
      std::rethrow_exception(driver_error);
    }
    CHECK(mesh.has_value());
    CHECK(!actual.isNull());
    const auto original = patchy::ui::qimage_from_pixel_buffer(source).scaled(
        proxy_size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const auto rendered = mesh->render(patchy::ui::pixels_from_image_rgba(original));
    CHECK(rendered.has_value());
    auto expected_preview = patchy::ui::qimage_from_pixel_buffer(*rendered);
    // Independent scalar oracle for the historical document-coordinate samples.
    for (int y = 0; y < proxy_size.height(); ++y) {
      for (int x = 0; x < proxy_size.width(); ++x) {
        const QPoint point(bounds.x + x * (size.width() - 1) / std::max(1, proxy_size.width() - 1),
                           bounds.y + y * (size.height() - 1) / std::max(1, proxy_size.height() - 1));
        if (!selection.contains(point)) {
          expected_preview.setPixelColor(x, y, original.pixelColor(x, y));
        }
      }
    }
    QImage expected(actual.size(), actual.format());
    expected.setDevicePixelRatio(actual.devicePixelRatio());
    expected.fill(patchy::ui::theme().canvas_backdrop);
    const double scale = std::min((widget_size.width() - 24.0) / proxy_size.width(),
                                  (widget_size.height() - 24.0) / proxy_size.height());
    const QSizeF drawn_size(proxy_size.width() * scale, proxy_size.height() * scale);
    const QRectF target(QPointF((widget_size.width() - drawn_size.width()) * 0.5,
                                (widget_size.height() - drawn_size.height()) * 0.5), drawn_size);
    QPainter painter(&expected);
    QPixmap tile(16, 16);
    tile.fill(patchy::ui::checkerboard_light_square());
    {
      QPainter tile_painter(&tile);
      tile_painter.fillRect(0, 0, 8, 8, patchy::ui::checkerboard_dark_square());
      tile_painter.fillRect(8, 8, 8, 8, patchy::ui::checkerboard_dark_square());
    }
    QBrush checkerboard(tile);
    checkerboard.setTransform(QTransform::fromTranslate(target.x(), target.y()));
    painter.fillRect(target, checkerboard);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, target.width() < proxy_size.width());
    painter.drawImage(target, expected_preview);
    painter.setPen(QPen(patchy::ui::theme().canvas_document_border, 1));
    painter.drawRect(target.adjusted(0, 0, -1, -1));
    painter.end();
    if (actual != expected) {
      save_image_artifact("ui_liquify_selection_actual", actual);
      save_image_artifact("ui_liquify_selection_expected", expected);
      int differences = 0;
      for (int y = 0; y < actual.height(); ++y) {
        for (int x = 0; x < actual.width(); ++x) {
          if (actual.pixel(x, y) != expected.pixel(x, y)) {
            if (differences == 0) {
              std::cout << "  Liquify " << size.width() << 'x' << size.height()
                        << " first mismatch at " << x << ',' << y << ": "
                        << actual.pixelColor(x, y).name().toStdString() << " vs "
                        << expected.pixelColor(x, y).name().toStdString() << '\n';
            }
            ++differences;
          }
        }
      }
      std::cout << "  Liquify preview pixel differences: " << differences << '\n';
      CHECK(differences == 0);
    }
  }
}

void check_liquify_action_applies_selection_as_one_undo_step(bool fragmented) {
  const int width = fragmented ? 960 : 80;
  const int height = fragmented ? 640 : 60;
  patchy::Document built(width + 20, height + 20, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(width, height, patchy::PixelFormat::rgba8());
  for (int y = 0; y < pixels.height(); ++y) {
    for (int x = 0; x < pixels.width(); ++x) {
      auto* pixel = pixels.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>((x * 17 + y * 3) % 256);
      pixel[1] = static_cast<std::uint8_t>((x * 5 + y * 19) % 256);
      pixel[2] = static_cast<std::uint8_t>((x * 11 + y * 7) % 256);
      pixel[3] = 255;
    }
  }
  const auto original_pixels = pixels;
  patchy::Layer layer(built.allocate_layer_id(), "Liquify Subject",
                      std::move(pixels));
  const auto layer_id = layer.id();
  const patchy::Rect bounds{10, 8, width, height};
  layer.set_bounds(bounds);
  built.add_layer(std::move(layer));
  built.set_active_layer(layer_id);

  patchy::ui::MainWindow window;
  window.add_document_session(std::move(built), QStringLiteral("Liquify Apply"));
  show_window(window);
  auto* canvas = require_canvas(window);
  patchy::PixelBuffer selection(width + 20, height + 20, patchy::PixelFormat::gray8());
  selection.clear(0U);
  const QRect selected_rect = fragmented ? QRect(11, 9, width - 2, height - 2) : QRect(30, 23, 40, 30);
  for (int y = selected_rect.top(); y <= selected_rect.bottom(); ++y) {
    for (int x = selected_rect.left(); x <= selected_rect.right(); ++x) {
      if (!fragmented || (x % 2 == 0 && y % 2 == 0)) {
        selection.pixel(x, y)[0] = 255U;
      }
    }
  }
  canvas->replace_selection_from_grayscale(
      selection, QStringLiteral("Liquify selection"));
  QApplication::processEvents();
  const auto undo_before =
      patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);

  bool accepted = false;
  std::exception_ptr driver_error;
  QTimer::singleShot(0, [&] {
    auto* dialog = find_top_level_dialog(QStringLiteral("liquifyDialog"));
    try {
      CHECK(dialog != nullptr);
      auto* bloat = dialog->findChild<QToolButton*>(
          QStringLiteral("liquifyBloatTool"));
      auto* preview =
          dialog->findChild<QWidget*>(QStringLiteral("liquifyPreview"));
      CHECK(bloat != nullptr && preview != nullptr);
      QTest::mouseClick(bloat, Qt::LeftButton);
      QTest::mouseClick(preview, Qt::LeftButton, Qt::NoModifier,
                        preview->rect().center());
      accepted = true;
      dialog->accept();
    } catch (...) {
      driver_error = std::current_exception();
      if (dialog != nullptr) {
        dialog->reject();
      }
    }
  });
  QElapsedTimer timer;
  timer.start();
  require_action(window, "filterLiquifyAction")->trigger();
  QApplication::processEvents();
  if (driver_error) {
    std::rethrow_exception(driver_error);
  }
  CHECK(accepted);
  if (fragmented) {
    std::cout << "  fragmented selection Liquify open, preview and apply " << timer.elapsed() << " ms\n";
    CHECK(timer.elapsed() < 120000);
  }

  const auto* applied = std::as_const(
      patchy::ui::MainWindowTestAccess::document(window)).find_layer(layer_id);
  CHECK(applied != nullptr);
  CHECK(applied->bounds().x == bounds.x && applied->bounds().y == bounds.y &&
        applied->bounds().width == bounds.width &&
        applied->bounds().height == bounds.height);
  bool changed_inside = false;
  for (int y = 0; y < original_pixels.height(); ++y) {
    for (int x = 0; x < original_pixels.width(); ++x) {
      const bool equal = std::equal(original_pixels.pixel(x, y),
                                    original_pixels.pixel(x, y) + 4,
                                    applied->pixels().pixel(x, y));
      if (*std::as_const(selection).pixel(bounds.x + x, bounds.y + y) != 0U) {
        changed_inside = changed_inside || !equal;
      } else {
        CHECK(equal);
      }
    }
  }
  CHECK(changed_inside);
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) ==
        undo_before + 1U);
  require_hotkey_action(window, QStringLiteral("edit.undo"))->trigger();
  QApplication::processEvents();
  const auto* restored = std::as_const(
      patchy::ui::MainWindowTestAccess::document(window)).find_layer(layer_id);
  CHECK(restored != nullptr);
  CHECK(std::equal(restored->pixels().data().begin(),
                   restored->pixels().data().end(),
                   original_pixels.data().begin()));

  require_action(window, "filterConvertForSmartFiltersAction")->trigger();
  QApplication::processEvents();
  const auto* smart_layer = std::as_const(
      patchy::ui::MainWindowTestAccess::document(window)).find_layer(layer_id);
  CHECK(smart_layer != nullptr && patchy::layer_is_smart_object(*smart_layer));
  const auto smart_undo_depth =
      patchy::ui::MainWindowTestAccess::active_session_undo_depth(window);
  require_action(window, "filterLiquifyAction")->trigger();
  QApplication::processEvents();
  CHECK(window.statusBar()->currentMessage() ==
        QStringLiteral("Rasterize the Smart Object before using Liquify"));
  CHECK(patchy::ui::MainWindowTestAccess::active_session_undo_depth(window) ==
        smart_undo_depth);
}

void ui_liquify_action_applies_selection_as_one_undo_step() {
  check_liquify_action_applies_selection_as_one_undo_step(false);
}

void ui_liquify_fragmented_selection_preview_and_apply() {
  check_liquify_action_applies_selection_as_one_undo_step(true);
}

void ui_filter_progress_callback_can_cancel_heavy_filter() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto pixels =
      solid_pixels(96, 96, patchy::PixelFormat::rgb8(), QColor(120, 70, 210));
  bool saw_progress = false;
  bool saw_blurring = false;
  patchy::ui::FilterProgress progress{[&](int completed, int total, patchy::FilterProgressStage stage) {
    saw_progress = true;
    saw_blurring = saw_blurring || stage == patchy::FilterProgressStage::Blurring;
    CHECK(total == 96);
    return completed < 4;
  }};

  auto invocation = filter_invocation(registry, "patchy.filters.box_blur");
  set_filter_integer(invocation, "radius", 12);

  bool cancelled = false;
  try {
    (void)patchy::ui::build_filter_preview_pixels(
        pixels, QRegion(), patchy::Rect{0, 0, 96, 96}, registry,
        patchy::ui::FilterPreviewSettings{true, std::move(invocation)}, &progress);
  } catch (const patchy::ui::FilterCancelled&) {
    cancelled = true;
  }

  CHECK(saw_progress);
  CHECK(saw_blurring);
  CHECK(cancelled);
}

void ui_filter_progress_callback_can_cancel_simple_filter() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto pixels = solid_pixels(32, 32, patchy::PixelFormat::rgb8(), QColor(120, 70, 210));
  bool saw_progress = false;
  bool saw_filtering_detail = false;
  patchy::ui::FilterProgress progress{[&](int completed, int total, patchy::FilterProgressStage stage) {
    saw_progress = true;
    saw_filtering_detail = saw_filtering_detail || stage == patchy::FilterProgressStage::Filtering;
    CHECK(total > 0);
    return completed < 2;
  }};

  auto invocation = filter_invocation(registry, "patchy.filters.sepia");

  bool cancelled = false;
  try {
    (void)patchy::ui::build_filter_preview_pixels(
        pixels, QRegion(), patchy::Rect{0, 0, 32, 32}, registry,
        patchy::ui::FilterPreviewSettings{true, std::move(invocation)}, &progress);
  } catch (const patchy::ui::FilterCancelled&) {
    cancelled = true;
  }

  CHECK(saw_progress);
  CHECK(saw_filtering_detail);
  CHECK(cancelled);
}

void ui_all_builtin_filters_report_progress() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  for (const auto& filter : registry.filters()) {
    auto invocation = registry.default_invocation(filter.identifier);

    const auto pixels = solid_pixels(24, 24, patchy::PixelFormat::rgb8(), QColor(120, 70, 210));
    bool saw_progress = false;
    patchy::ui::FilterProgress progress{[&](int completed, int total, patchy::FilterProgressStage) {
      saw_progress = true;
      CHECK(total > 0);
      CHECK(completed >= 0);
      return false;
    }};

    bool cancelled = false;
    try {
      (void)patchy::ui::build_filter_preview_pixels(
          pixels, QRegion(), patchy::Rect{0, 0, 24, 24}, registry,
          patchy::ui::FilterPreviewSettings{true, std::move(invocation)}, &progress);
    } catch (const patchy::ui::FilterCancelled&) {
      cancelled = true;
    }

    CHECK(saw_progress);
    CHECK(cancelled);
  }
}

void ui_all_builtin_filters_complete_progress_monotonically() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const std::array stages = {patchy::FilterProgressStage::Filtering,       patchy::FilterProgressStage::Blurring,
                             patchy::FilterProgressStage::Sharpening,      patchy::FilterProgressStage::DetectingEdges,
                             patchy::FilterProgressStage::Distorting,      patchy::FilterProgressStage::Twisting,
                             patchy::FilterProgressStage::Embossing,       patchy::FilterProgressStage::GeneratingClouds,
                             patchy::FilterProgressStage::Pixelating,      patchy::FilterProgressStage::RenderingHalftone,
                             patchy::FilterProgressStage::AddingGrain,     patchy::FilterProgressStage::ApplyingVignette};
  for (const auto stage : stages) {
    CHECK(!patchy::ui::filter_progress_stage_text(stage).isEmpty());
  }

  for (const auto& filter : registry.filters()) {
    const auto pixels = solid_pixels(24, 24, patchy::PixelFormat::rgb8(), QColor(120, 70, 210));
    auto invocation = registry.default_invocation(filter.identifier);
    int last_completed = -1;
    int expected_total = -1;
    int callback_count = 0;
    patchy::ui::FilterProgress progress{[&](int completed, int total, patchy::FilterProgressStage stage) {
      CHECK(total > 0);
      CHECK(completed >= 0);
      CHECK(completed <= total);
      CHECK(completed >= last_completed);
      CHECK(expected_total < 0 || total == expected_total);
      CHECK(!patchy::ui::filter_progress_stage_text(stage).isEmpty());
      last_completed = completed;
      expected_total = total;
      ++callback_count;
      return true;
    }};
    const auto result = registry.render(invocation, pixels, patchy::Rect{0, 0, 24, 24}, false, &progress);
    CHECK(!result.pixels.empty());
    CHECK(callback_count > 0);
    CHECK(last_completed == expected_total);
  }
}

void ui_adjustment_pixel_progress_callback_can_cancel() {
  auto pixels = solid_pixels(32, 32, patchy::PixelFormat::rgb8(), QColor(120, 70, 210));
  bool saw_progress = false;
  patchy::ui::FilterProgress progress{[&](int completed, int total, patchy::FilterProgressStage stage) {
    saw_progress = true;
    CHECK(total > 0);
    CHECK(completed >= 0);
    CHECK(stage == patchy::FilterProgressStage::Filtering);
    return false;
  }};

  bool cancelled = false;
  try {
    patchy::ui::apply_hue_saturation_to_pixels(pixels, patchy::Rect{0, 0, 32, 32}, QRegion(),
                                               patchy::ui::HueSaturationSettings{120, 0, 0}, &progress);
  } catch (const patchy::ui::FilterCancelled&) {
    cancelled = true;
  }

  CHECK(saw_progress);
  CHECK(cancelled);
}

void ui_filter_settings_dialog_shows_before_initial_preview() {
  bool preview_ran = false;
  bool preview_saw_visible_dialog = false;
  const patchy::ui::FilterDialogSpec spec{QStringLiteral("patchy.filters.sepia"), QStringLiteral("Deferred Preview"),
                                          {{QStringLiteral("Amount"), QStringLiteral("filterAmount"), 0, 100, 100,
                                            QStringLiteral("%"), "amount", patchy::FilterParameterKind::Integer,
                                            std::int64_t{100}}}};

  const auto settings = patchy::ui::request_filter_settings(nullptr, spec, [&](patchy::ui::FilterPreviewSettings) {
    preview_ran = true;
    for (auto* widget : QApplication::topLevelWidgets()) {
      if (widget->objectName() != QStringLiteral("patchyFilterDialog")) {
        continue;
      }
      auto* dialog = qobject_cast<QDialog*>(widget);
      CHECK(dialog != nullptr);
      preview_saw_visible_dialog = dialog->isVisible();
      // Without a preview source the dialog stays lightweight: no in-dialog
      // proxy preview surface is created.
      CHECK(dialog->findChild<QWidget*>(QStringLiteral("filterDialogPreview")) ==
            nullptr);
      dialog->accept();
      return;
    }
  });

  CHECK(preview_ran);
  CHECK(preview_saw_visible_dialog);
  CHECK(settings.has_value());
  CHECK(settings->filter_id == "patchy.filters.sepia");
  CHECK(filter_integer(*settings, "amount") == 100);
}

void ui_filter_settings_dialog_coalesces_rapid_slider_preview_callbacks() {
  int preview_calls = 0;
  int latest_preview_value = -1;
  const patchy::ui::FilterDialogSpec spec{QStringLiteral("patchy.filters.sepia"), QStringLiteral("Coalesced Preview"),
                                          {{QStringLiteral("Amount"), QStringLiteral("filterAmount"), 0, 100, 0,
                                            QStringLiteral("%"), "amount", patchy::FilterParameterKind::Integer,
                                            std::int64_t{0}}}};

  QTimer::singleShot(0, guarded([] {
    auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
    CHECK(dialog != nullptr);
    auto* amount = dialog->findChild<QSpinBox*>(QStringLiteral("filterAmountSpin"));
    CHECK(amount != nullptr);
    for (int value = 1; value <= 24; ++value) {
      amount->setValue(value);
    }
    QTimer::singleShot(120, dialog, [dialog] { dialog->accept(); });
  }));

  const auto settings = patchy::ui::request_filter_settings(
      nullptr, spec, [&](patchy::ui::FilterPreviewSettings preview) {
        ++preview_calls;
        latest_preview_value = filter_integer(preview.invocation, "amount");
      });

  CHECK(settings.has_value());
  CHECK(filter_integer(*settings, "amount") == 24);
  CHECK(latest_preview_value == 24);
  CHECK(preview_calls > 0);
  CHECK(preview_calls < 8);
}

void ui_filter_settings_dialog_delivers_latest_after_slow_preview_callback() {
  int preview_calls = 0;
  bool queued_changes = false;
  std::vector<int> preview_values;
  const patchy::ui::FilterDialogSpec spec{QStringLiteral("patchy.filters.sepia"), QStringLiteral("Latest Preview"),
                                          {{QStringLiteral("Amount"), QStringLiteral("filterAmount"), 0, 100, 0,
                                            QStringLiteral("%"), "amount", patchy::FilterParameterKind::Integer,
                                            std::int64_t{0}}}};

  const auto settings = patchy::ui::request_filter_settings(
      nullptr, spec, [&](patchy::ui::FilterPreviewSettings preview) {
        ++preview_calls;
        preview_values.push_back(filter_integer(preview.invocation, "amount"));
        if (queued_changes) {
          return;
        }
        queued_changes = true;
        QTimer::singleShot(0, guarded([] {
          auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
          CHECK(dialog != nullptr);
          auto* amount = dialog->findChild<QSpinBox*>(QStringLiteral("filterAmountSpin"));
          CHECK(amount != nullptr);
          for (int value = 1; value <= 18; ++value) {
            amount->setValue(value);
          }
          QTimer::singleShot(120, dialog, [dialog] { dialog->accept(); });
        }));
        QElapsedTimer slow_preview;
        slow_preview.start();
        while (slow_preview.elapsed() < 45) {
        }
      });

  CHECK(settings.has_value());
  CHECK(filter_integer(*settings, "amount") == 18);
  CHECK(queued_changes);
  CHECK(preview_calls >= 2);
  CHECK(preview_calls < 8);
  CHECK(!preview_values.empty());
  CHECK(preview_values.back() == 18);
}

void ui_filter_settings_dialog_reset_restores_named_defaults_and_colors() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto* clouds = registry.find("patchy.filters.clouds");
  CHECK(clouds != nullptr);
  const auto spec = patchy::ui::filter_dialog_spec_for(*clouds);
  auto initial = registry.default_invocation(clouds->identifier, patchy::RgbColor{240, 30, 20},
                                             patchy::RgbColor{10, 40, 230});
  set_filter_integer(initial, "scale", 48);
  set_filter_integer(initial, "detail", 3);
  set_filter_integer(initial, "contrast", 65);
  set_filter_integer(initial, "seed", 77);

  int preview_calls = 0;
  patchy::ui::FilterPreviewSettings last_preview;
  QTimer::singleShot(0, guarded([] {
    auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
    CHECK(dialog != nullptr);
    auto* scale = dialog->findChild<QSpinBox*>(QStringLiteral("filterScaleSpin"));
    auto* detail = dialog->findChild<QSpinBox*>(QStringLiteral("filterDetailSpin"));
    auto* contrast = dialog->findChild<QSpinBox*>(QStringLiteral("filterContrastSpin"));
    auto* seed = dialog->findChild<QSpinBox*>(QStringLiteral("filterSeedSpin"));
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    CHECK(scale != nullptr);
    CHECK(detail != nullptr);
    CHECK(contrast != nullptr);
    CHECK(seed != nullptr);
    CHECK(buttons != nullptr);
    CHECK(scale->value() == 48);
    CHECK(detail->value() == 3);
    CHECK(contrast->value() == 65);
    CHECK(seed->value() == 77);
    scale->setValue(220);
    detail->setValue(8);
    buttons->button(QDialogButtonBox::Reset)->click();
    QApplication::processEvents();
    CHECK(scale->value() == 96);
    CHECK(detail->value() == 6);
    CHECK(contrast->value() == 40);
    CHECK(seed->value() == 1);
    dialog->accept();
  }));

  const auto settings = patchy::ui::request_filter_settings(
      nullptr, spec,
      [&](patchy::ui::FilterPreviewSettings preview) {
        ++preview_calls;
        last_preview = std::move(preview);
      },
      initial);
  CHECK(settings.has_value());
  CHECK(preview_calls > 0);
  CHECK(filter_integer(*settings, "scale") == 96);
  CHECK(filter_integer(*settings, "detail") == 6);
  CHECK(filter_integer(*settings, "contrast") == 40);
  CHECK(filter_integer(*settings, "seed") == 1);
  const patchy::RgbColor expected_foreground{240, 30, 20};
  const patchy::RgbColor expected_background{10, 40, 230};
  CHECK(filter_rgb_equal(settings->foreground, expected_foreground));
  CHECK(filter_rgb_equal(settings->background, expected_background));
  CHECK(filter_rgb_equal(last_preview.invocation.foreground, settings->foreground));
  CHECK(filter_rgb_equal(last_preview.invocation.background, settings->background));
}

// GitHub issue 667: with Preview off the dialog sends one request that puts the original
// back, then nothing while values change (Reset included, which leaves Preview off); turning
// Preview on sends the current values.
void ui_filter_settings_dialog_preview_off_sends_no_canvas_requests() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto* clouds = registry.find("patchy.filters.clouds");
  CHECK(clouds != nullptr);
  const auto spec = patchy::ui::filter_dialog_spec_for(*clouds);
  const auto initial = registry.default_invocation(clouds->identifier, patchy::RgbColor{240, 30, 20},
                                                   patchy::RgbColor{10, 40, 230});
  std::vector<patchy::ui::FilterPreviewSettings> requests;
  bool drove_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
    CHECK(dialog != nullptr);
    auto* preview = dialog->findChild<QCheckBox*>(QStringLiteral("filterPreviewCheck"));
    auto* scale = dialog->findChild<QSpinBox*>(QStringLiteral("filterScaleSpin"));
    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    CHECK(preview != nullptr && scale != nullptr && buttons != nullptr);
    CHECK(process_events_until([&] { return !requests.empty(); }, 3000));
    CHECK(requests.back().preview_enabled);

    preview->setChecked(false);
    QApplication::processEvents();
    const auto after_off = requests.size();
    CHECK(!requests.back().preview_enabled);
    for (int value = 120; value <= 200; value += 20) {
      scale->setValue(value);
    }
    buttons->button(QDialogButtonBox::Reset)->click();
    scale->setValue(150);
    process_events_for(250);
    CHECK(!preview->isChecked());
    CHECK(requests.size() == after_off);

    preview->setChecked(true);
    QApplication::processEvents();
    CHECK(requests.size() == after_off + 1);
    CHECK(requests.back().preview_enabled);
    CHECK(filter_integer(requests.back().invocation, "scale") == 150);
    drove_dialog = true;
    dialog->reject();
  }));
  const auto settings = patchy::ui::request_filter_settings(
      nullptr, spec, [&](patchy::ui::FilterPreviewSettings preview) { requests.push_back(std::move(preview)); },
      initial);
  CHECK(drove_dialog);
  CHECK(!settings.has_value());
}

// GitHub issue 667 follow-up: Preview sits in the button row just right of Reset (About,
// when a filter has one, follows it), starts as the user last left it in any filter dialog
// (on when never set; key filters/dialogPreview), Reset leaves it, and the in-dialog preview
// is at least 220 px tall. A dialog that opens with Preview off sends no canvas request at
// all while values change.
void ui_filter_settings_dialog_preview_beside_reset_and_remembered() {
  const auto key = QLatin1String(patchy::ui::kFilterDialogPreviewSettingsKey);
  CHECK(key == QLatin1String("filters/dialogPreview"));
  patchy::ui::app_settings().remove(key);
  const auto clear_setting = qScopeGuard([key] { patchy::ui::app_settings().remove(key); });

  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto* clouds = registry.find("patchy.filters.clouds");
  const auto* blur = registry.find("patchy.filters.gaussian_blur");
  CHECK(clouds != nullptr && blur != nullptr);
  if (clouds == nullptr || blur == nullptr) {
    return;
  }
  const auto pixels = solid_pixels(320, 200, patchy::PixelFormat::rgba8(), QColor(90, 140, 200));
  const patchy::ui::FilterDialogPreviewSource source{&pixels, patchy::Rect{0, 0, 320, 200}, QRegion(), &registry};

  struct Opened {
    QDialog* dialog{nullptr};
    QCheckBox* preview{nullptr};
    QDialogButtonBox* buttons{nullptr};
  };
  const auto run_dialog = [&](const patchy::FilterDefinition& filter, const patchy::ui::FilterDialogSpec& spec,
                              const patchy::ui::FilterDialogPreviewSource* preview_source,
                              std::vector<patchy::ui::FilterPreviewSettings>& requests,
                              const std::function<void(const Opened&)>& drive) {
    bool drove = false;
    QTimer::singleShot(0, guarded([&] {
      Opened opened;
      opened.dialog = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
      CHECK(opened.dialog != nullptr);
      if (opened.dialog == nullptr) {
        return;
      }
      opened.preview = opened.dialog->findChild<QCheckBox*>(QStringLiteral("filterPreviewCheck"));
      opened.buttons = opened.dialog->findChild<QDialogButtonBox*>();
      CHECK(opened.preview != nullptr && opened.buttons != nullptr);
      if (opened.preview != nullptr && opened.buttons != nullptr) {
        drive(opened);
        drove = true;
      }
      opened.dialog->reject();
    }));
    const auto initial = registry.default_invocation(filter.identifier, patchy::RgbColor{240, 30, 20},
                                                     patchy::RgbColor{10, 40, 230});
    (void)patchy::ui::request_filter_settings(
        nullptr, spec, [&](patchy::ui::FilterPreviewSettings preview) { requests.push_back(std::move(preview)); },
        initial, preview_source);
    CHECK(drove);
  };
  const auto left_of = [](const QDialog& dialog, const QWidget& a, const QWidget& b) {
    return a.mapTo(&dialog, QPoint(a.width(), 0)).x() <= b.mapTo(&dialog, QPoint(0, 0)).x();
  };
  // Every visible button-row item fits the row, on one line, and none overlaps another.
  const auto check_button_row = [](const QDialogButtonBox& buttons) {
    CHECK(buttons.minimumSizeHint().width() <= buttons.width());
    QList<QWidget*> items;
    for (auto* child : buttons.findChildren<QAbstractButton*>(Qt::FindDirectChildrenOnly)) {
      if (child->isVisible()) {
        items << child;
      }
    }
    for (int a = 0; a < items.size(); ++a) {
      CHECK(buttons.rect().contains(items[a]->geometry()));
      for (int b = a + 1; b < items.size(); ++b) {
        CHECK(!items[a]->geometry().intersects(items[b]->geometry()));
        CHECK(std::abs(items[a]->geometry().center().y() - items[b]->geometry().center().y()) <= 2);
      }
    }
  };

  // First dialog: on by default, just before (left of) Reset, outside the button box so no
  // platform's button order moves it; turned off, and Reset leaves it off.
  std::vector<patchy::ui::FilterPreviewSettings> first_requests;
  run_dialog(*clouds, patchy::ui::filter_dialog_spec_for(*clouds), &source, first_requests, [&](const Opened& opened) {
    auto* reset = opened.buttons->button(QDialogButtonBox::Reset);
    auto* ok = opened.buttons->button(QDialogButtonBox::Ok);
    CHECK(reset != nullptr && ok != nullptr);
    CHECK(opened.preview->isChecked());
    CHECK(opened.preview->parentWidget() != opened.buttons);
    if (reset != nullptr && ok != nullptr) {
      CHECK(left_of(*opened.dialog, *opened.preview, *reset));
      CHECK(left_of(*opened.dialog, *reset, *ok));
      const auto gap = reset->mapTo(opened.dialog, QPoint(0, 0)).x() -
                       opened.preview->mapTo(opened.dialog, QPoint(opened.preview->width(), 0)).x();
      CHECK(gap >= 0 && gap <= 24);
      CHECK(std::abs(opened.preview->mapTo(opened.dialog, opened.preview->rect().center()).y() -
                     reset->mapTo(opened.dialog, reset->rect().center()).y()) <= 2);
    }
    check_button_row(*opened.buttons);
    auto* preview_widget = opened.dialog->findChild<QWidget*>(QStringLiteral("filterDialogPreview"));
    CHECK(preview_widget != nullptr && preview_widget->minimumHeight() == 220);
    // Nothing above the preview any more: it is the dialog's first row.
    if (preview_widget != nullptr) {
      CHECK(preview_widget->mapTo(opened.dialog, QPoint(0, 0)).y() < 30);
    }
    CHECK(process_events_until([&] { return !first_requests.empty(); }, 3000));
    CHECK(preview_widget != nullptr && process_events_until(
                                           [&] {
                                             return preview_widget->property("filterDialogRenderedFilterId").toString() ==
                                                    QStringLiteral("patchy.filters.clouds");
                                           },
                                           5000));
    save_widget_artifact("ui_filter_settings_dialog_preview_beside_reset", *opened.dialog);
    opened.preview->setChecked(false);
    QApplication::processEvents();
    CHECK(!patchy::ui::app_settings().value(key, true).toBool());
    if (reset != nullptr) {
      reset->click();
    }
    QApplication::processEvents();
    CHECK(!opened.preview->isChecked());
  });
  CHECK(!patchy::ui::app_settings().value(key, true).toBool());

  // Second dialog, another filter: opens with Preview off and sends nothing while values
  // change (the canvas keeps the original: no render, no progress notice); turning Preview
  // on sends the current values and is remembered.
  std::vector<patchy::ui::FilterPreviewSettings> second_requests;
  run_dialog(*blur, patchy::ui::filter_dialog_spec_for(*blur), &source, second_requests, [&](const Opened& opened) {
    CHECK(!opened.preview->isChecked());
    const auto spins = opened.dialog->findChildren<QDoubleSpinBox*>();
    CHECK(!spins.isEmpty());
    if (!spins.isEmpty()) {
      for (int value = 4; value <= 20; value += 4) {
        spins.front()->setValue(value);
        process_events_for(20);
      }
    }
    process_events_for(250);
    CHECK(second_requests.empty());
    opened.preview->setChecked(true);
    QApplication::processEvents();
    CHECK(second_requests.size() == 1U);
    CHECK(!second_requests.empty() && second_requests.back().preview_enabled);
  });
  CHECK(patchy::ui::app_settings().value(key, false).toBool());

  // Third: a filter with an About button and no preview source (the narrow Smart Filter
  // form): Preview, Reset, About in that order, on one row that fits.
  auto about_spec = patchy::ui::filter_dialog_spec_for(*clouds);
  about_spec.about_text = QStringLiteral("About GEGL");
  about_spec.show_about = [](QWidget*) {};
  std::vector<patchy::ui::FilterPreviewSettings> third_requests;
  run_dialog(*clouds, about_spec, nullptr, third_requests, [&](const Opened& opened) {
    CHECK(opened.preview->isChecked());
    auto* reset = opened.buttons->button(QDialogButtonBox::Reset);
    auto* about = opened.dialog->findChild<QPushButton*>(QStringLiteral("filterDialogAboutButton"));
    CHECK(reset != nullptr && about != nullptr);
    if (reset != nullptr && about != nullptr) {
      CHECK(left_of(*opened.dialog, *opened.preview, *reset));
      CHECK(left_of(*opened.dialog, *reset, *about));
    }
    check_button_row(*opened.buttons);
    save_widget_artifact("ui_filter_settings_dialog_preview_beside_reset_about", *opened.dialog);
  });
}

// GitHub issue 667 follow-up: a built-in filter opened from the menu with Preview left off
// never touches the canvas while its values change: no preview render (so no "Rendering
// preview..." notice), no canvas refresh (so no "Processing..." notice), and the layer keeps
// its pixels. Before, the dialog always opened with Preview on, and a preview-off dialog
// still put the original pixels back once.
void ui_filter_dialog_opened_with_preview_off_never_touches_canvas() {
  const auto key = QLatin1String(patchy::ui::kFilterDialogPreviewSettingsKey);
  patchy::ui::app_settings().setValue(key, false);
  const auto clear_setting = qScopeGuard([key] { patchy::ui::app_settings().remove(key); });

  constexpr int kWidth = 900;
  constexpr int kHeight = 600;
  const auto format = patchy::PixelFormat::rgba8();
  patchy::Document built(kWidth, kHeight, format);
  built.add_pixel_layer("Background", solid_pixels(kWidth, kHeight, format, QColor(Qt::white)));
  patchy::Layer layer(built.allocate_layer_id(), "Shape",
                      solid_pixels(kWidth / 2, kHeight / 2, format, QColor(60, 120, 220)));
  layer.set_bounds(patchy::Rect{kWidth / 4, kHeight / 4, kWidth / 2, kHeight / 2});
  const auto layer_id = layer.id();
  built.add_layer(std::move(layer));
  built.set_active_layer(layer_id);
  patchy::ui::MainWindow window;
  window.add_document_session(std::move(built), QStringLiteral("Preview Off"));
  show_window(window);
  auto* canvas = require_canvas(window);
  canvas->force_refresh();
  process_events_for(100);
  const auto* original_layer = std::as_const(patchy::ui::MainWindowTestAccess::document(window)).find_layer(layer_id);
  CHECK(original_layer != nullptr);
  if (original_layer == nullptr) {
    return;
  }
  const auto original_pixels = original_layer->pixels();
  const auto original_bounds = original_layer->bounds();
  const auto before = canvas->render_cache_diagnostics();

  bool exercised = false;
  int most_renders_in_flight = 0;
  bool layer_kept_pixels = false;
  patchy::ui::CanvasRenderCacheDiagnostics at_reject{};
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* preview = dialog->findChild<QCheckBox*>(QStringLiteral("filterPreviewCheck"));
    const auto spins = dialog->findChildren<QDoubleSpinBox*>();
    CHECK(preview != nullptr && !preview->isChecked() && !spins.isEmpty());
    const auto settle = [&](int milliseconds) {
      QElapsedTimer timer;
      timer.start();
      while (timer.elapsed() < milliseconds) {
        QApplication::processEvents(QEventLoop::AllEvents, 5);
        most_renders_in_flight = std::max(most_renders_in_flight, canvas->preview_renders_in_flight());
      }
    };
    settle(150);
    if (!spins.isEmpty()) {
      for (int value = 3; value <= 30; value += 3) {
        spins.front()->setValue(value);
        settle(30);
      }
    }
    settle(300);
    const auto* shown = std::as_const(patchy::ui::MainWindowTestAccess::document(window)).find_layer(layer_id);
    layer_kept_pixels = shown != nullptr && shown->bounds().x == original_bounds.x &&
                        shown->bounds().y == original_bounds.y &&
                        shown->bounds().width == original_bounds.width &&
                        shown->bounds().height == original_bounds.height &&
                        patchy::ui::pixel_buffers_equal(shown->pixels(), original_pixels);
    // Measured before the reject: Cancel itself puts the layer back.
    at_reject = canvas->render_cache_diagnostics();
    exercised = true;
    QTimer::singleShot(0, dialog, [dialog] { dialog->reject(); });
  }));
  require_action(window, "filterAction_patchy_filters_gaussian_blur")->trigger();
  QApplication::processEvents();
  CHECK(exercised);
  CHECK(most_renders_in_flight == 0);
  CHECK(layer_kept_pixels);
  CHECK(at_reject.dirty_region_batches == before.dirty_region_batches);
  CHECK(at_reject.live_preview_async_refreshes == before.live_preview_async_refreshes);
  CHECK(at_reject.full_refreshes == before.full_refreshes);
  CHECK(at_reject.awaited_renders == before.awaited_renders);
}

// GitHub issue 667: the zoom row under the preview is Export for Web's ("Zoom:", the amount,
// then framed - + 100% Fit), centered under the preview; Randomize is a framed push button and
// OK is as wide as Cancel.
void ui_filter_settings_dialog_zoom_row_buttons_and_ok_width() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto* clouds = registry.find("patchy.filters.clouds");
  CHECK(clouds != nullptr);
  const auto spec = patchy::ui::filter_dialog_spec_for(*clouds);
  const auto pixels = solid_pixels(320, 200, patchy::PixelFormat::rgba8(), QColor(90, 140, 200));
  const patchy::ui::FilterDialogPreviewSource source{&pixels, patchy::Rect{0, 0, 320, 200}, QRegion(), &registry};
  bool drove_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QDialog*>(find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
    CHECK(dialog != nullptr);
    if (dialog == nullptr) {
      return;
    }
    auto* preview_widget = dialog->findChild<QWidget*>(QStringLiteral("filterDialogPreview"));
    auto* preview = dynamic_cast<patchy::ui::ZoomableImagePreview*>(preview_widget);
    CHECK(preview_widget != nullptr && process_events_until(
                                           [&] {
                                             return preview_widget->property("filterDialogRenderedFilterId").toString() ==
                                                    QStringLiteral("patchy.filters.clouds");
                                           },
                                           5000));
    save_widget_artifact("ui_filter_settings_dialog_zoom_row", *dialog);
    auto* caption = dialog->findChild<QLabel*>(QStringLiteral("filterDialogZoomCaption"));
    auto* amount = dialog->findChild<QLabel*>(QStringLiteral("filterDialogZoomLabel"));
    QList<QPushButton*> zoom;
    for (const auto* name : {"filterDialogZoomOut", "filterDialogZoomIn", "filterDialogZoom100", "filterDialogZoomFit"}) {
      zoom << dialog->findChild<QPushButton*>(QLatin1String(name));
    }
    CHECK(preview != nullptr && caption != nullptr && amount != nullptr && !zoom.contains(nullptr));
    if (preview == nullptr || caption == nullptr || amount == nullptr || zoom.contains(nullptr)) {
      dialog->reject();
      return;
    }
    CHECK(caption->text() == QStringLiteral("Zoom:"));
    CHECK(zoom[0]->text() == QStringLiteral("-") && zoom[1]->text() == QStringLiteral("+") &&
          zoom[2]->text() == QStringLiteral("100%") && zoom[3]->text() == QStringLiteral("Fit"));
    // Left to right: Zoom:, the amount, -, +, 100%, Fit; framed and never the default button.
    const auto left_of = [dialog](QWidget* a, QWidget* b) {
      return a->mapTo(dialog, QPoint(a->width() - 1, 0)).x() < b->mapTo(dialog, QPoint(0, 0)).x();
    };
    CHECK(left_of(caption, amount) && left_of(amount, zoom[0]));
    for (int index = 1; index < zoom.size(); ++index) {
      CHECK(left_of(zoom[index - 1], zoom[index]));
    }
    for (auto* button : zoom) {
      CHECK(!button->isFlat() && !button->autoDefault() && button->focusPolicy() == Qt::NoFocus);
    }
    // - and + share one width (GitHub issue 667 follow-up: "-" was narrower).
    CHECK(zoom[0]->width() == zoom[1]->width());
    CHECK(zoom[0]->sizeHint().width() == zoom[1]->sizeHint().width());
    // Centered under the preview.
    const auto preview_left = preview->mapTo(dialog, QPoint(0, 0)).x();
    const auto preview_right = preview_left + preview->width();
    const auto row_left = caption->mapTo(dialog, QPoint(0, 0)).x();
    const auto row_right = zoom[3]->mapTo(dialog, QPoint(zoom[3]->width(), 0)).x();
    CHECK(std::abs((row_left - preview_left) - (preview_right - row_right)) <= 2);
    // The amount is a plain percent; Fit is checked while the preview fits.
    CHECK(process_events_until([&] { return amount->text().endsWith(QLatin1Char('%')); }, 3000));
    CHECK(zoom[3]->isCheckable() && zoom[3]->isChecked());
    zoom[2]->click();
    QApplication::processEvents();
    CHECK(amount->text() == QStringLiteral("100%") && !zoom[3]->isChecked());
    zoom[1]->click();
    QApplication::processEvents();
    CHECK(preview->property("previewZoomPercent").toInt() > 100);
    zoom[0]->click();
    QApplication::processEvents();
    CHECK(preview->property("previewZoomPercent").toInt() == 100);
    zoom[3]->click();
    QApplication::processEvents();
    CHECK(zoom[3]->isChecked() && preview->fit_mode());

    auto* randomize = dialog->findChild<QPushButton*>(QStringLiteral("filterSeedRandomize"));
    auto* seed = dialog->findChild<QSpinBox*>(QStringLiteral("filterSeedSpin"));
    CHECK(randomize != nullptr && seed != nullptr);
    if (randomize != nullptr && seed != nullptr) {
      CHECK(!randomize->isFlat() && !randomize->autoDefault());
      const auto before = seed->value();
      randomize->click();
      CHECK(seed->value() != before);
    }

    auto* buttons = dialog->findChild<QDialogButtonBox*>();
    CHECK(buttons != nullptr);
    if (buttons != nullptr) {
      auto* ok = buttons->button(QDialogButtonBox::Ok);
      auto* cancel = buttons->button(QDialogButtonBox::Cancel);
      CHECK(ok != nullptr && cancel != nullptr && ok->width() == cancel->width());
    }
    drove_dialog = true;
    dialog->reject();
  }));
  // Under the app theme, as the main window gives it.
  const auto parent = make_themed_dialog_parent();
  (void)patchy::ui::request_filter_settings(parent.get(), spec, {}, registry.default_invocation(clouds->identifier),
                                            &source);
  CHECK(drove_dialog);
}

void ui_filter_parameter_panel_round_trips_catalog_and_legacy_specs() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  // Catalog spec with companions: Wave carries the three wave presentation
  // roles, so the waveform companion appears and spins stay authoritative.
  const auto* wave = registry.find("patchy.filters.wave");
  CHECK(wave != nullptr);
  const auto wave_spec = patchy::ui::filter_dialog_spec_for(*wave);
  auto initial = registry.default_invocation(wave->identifier);
  set_filter_integer(initial, "amplitude", 20);

  patchy::ui::FilterParameterPanel panel;
  patchy::ui::FilterParameterPanelOptions options;
  options.build_companions = true;
  panel.rebuild(wave_spec, initial, options);

  std::vector<patchy::ui::FilterParameterPanel::ValueChanges> changes;
  panel.set_values_changed_callback(
      [&](const patchy::ui::FilterParameterPanel::ValueChanges& batch) {
        changes.push_back(batch);
      });

  auto* amplitude =
      panel.findChild<QSpinBox*>(QStringLiteral("filterAmplitudeSpin"));
  CHECK(amplitude != nullptr);
  CHECK(amplitude->value() == 20);
  CHECK(panel.findChild<QWidget*>(QStringLiteral("filterWaveformControl")) !=
        nullptr);
  CHECK(panel.findChild<QWidget*>(QStringLiteral("filterAngleDial")) ==
        nullptr);

  amplitude->setValue(24);
  CHECK(changes.size() == 1);
  CHECK(changes.back().size() == 1);
  CHECK(changes.back().front().first == "amplitude");

  auto read = initial;
  panel.read_into(read);
  CHECK(filter_integer(read, "amplitude") == 24);
  CHECK(filter_integer(read, "wavelength") == 48);
  CHECK(filter_integer(read, "phase") == 0);

  panel.reset_to_defaults();
  auto defaults_read = initial;
  panel.read_into(defaults_read);
  CHECK(filter_integer(defaults_read, "amplitude") == 12);
  CHECK(filter_integer(defaults_read, "wavelength") == 48);
  CHECK(filter_integer(defaults_read, "phase") == 0);

  // The angle dial companion appears for filters carrying the Angle role.
  const auto* motion = registry.find("patchy.filters.motion_blur");
  CHECK(motion != nullptr);
  panel.rebuild(patchy::ui::filter_dialog_spec_for(*motion),
                registry.default_invocation(motion->identifier), options);
  CHECK(panel.findChild<QWidget*>(QStringLiteral("filterAngleDial")) !=
        nullptr);
  CHECK(panel.findChild<QWidget*>(QStringLiteral("filterWaveformControl")) ==
        nullptr);

  // Legacy hand-built spec: the stable key derives from the control object
  // name and the reset value comes from the aggregate control.value.
  const patchy::ui::FilterDialogSpec legacy_spec{
      QStringLiteral("patchy.filters.sepia"),
      QStringLiteral("Legacy"),
      {{QStringLiteral("Amount"), QStringLiteral("filterAmount"), 0, 100, 80,
        QStringLiteral("%")},
       {QStringLiteral("Block Size"), QStringLiteral("filterBlockSize"), 1, 64,
        4, QString()}}};
  patchy::ui::FilterParameterPanel legacy_panel;
  legacy_panel.rebuild(legacy_spec, patchy::FilterInvocation{},
                       patchy::ui::FilterParameterPanelOptions{});
  auto* legacy_amount =
      legacy_panel.findChild<QSpinBox*>(QStringLiteral("filterAmountSpin"));
  CHECK(legacy_amount != nullptr);
  CHECK(legacy_amount->value() == 80);
  patchy::FilterInvocation legacy_read;
  legacy_panel.read_into(legacy_read);
  CHECK(filter_integer(legacy_read, "amount") == 80);
  CHECK(filter_integer(legacy_read, "block_size") == 4);
}

void ui_filter_settings_dialog_angle_dial_and_waveform_sync_numeric_controls() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);

  // Motion Blur: the direct dialog now carries the gallery's angle dial, and
  // dial gestures drive the numeric angle control (and the accepted result).
  {
    const auto* motion = registry.find("patchy.filters.motion_blur");
    CHECK(motion != nullptr);
    const auto spec = patchy::ui::filter_dialog_spec_for(*motion);
    bool drove_dialog = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = qobject_cast<QDialog*>(
          find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
      CHECK(dialog != nullptr);
      auto* dial =
          dialog->findChild<QWidget*>(QStringLiteral("filterAngleDial"));
      auto* angle_spin =
          dialog->findChild<QSpinBox*>(QStringLiteral("filterAngleSpin"));
      CHECK(dial != nullptr && angle_spin != nullptr);
      CHECK(dial->property("filterAngleDegrees").toInt() == 0);
      angle_spin->setValue(-180);
      QApplication::processEvents();
      CHECK(dial->property("filterAngleDegrees").toInt() == -180);
      const QPoint dial_top(dial->width() / 2, 10);
      send_mouse(*dial, QEvent::MouseButtonPress, dial_top, Qt::LeftButton,
                 Qt::LeftButton);
      send_mouse(*dial, QEvent::MouseButtonRelease, dial_top, Qt::LeftButton,
                 Qt::NoButton);
      QApplication::processEvents();
      CHECK(angle_spin->value() >= 88 && angle_spin->value() <= 92);
      CHECK(dial->property("filterAngleDegrees").toInt() ==
            angle_spin->value());
      drove_dialog = true;
      dialog->accept();
    }));
    const auto settings = patchy::ui::request_filter_settings(nullptr, spec, {});
    CHECK(drove_dialog);
    CHECK(settings.has_value());
    const auto angle = filter_integer(*settings, "angle");
    CHECK(angle >= 88 && angle <= 92);
  }

  // Wave: the waveform graph follows the three numeric controls, and a graph
  // drag/wheel drives them back (same gesture semantics as the gallery).
  {
    const auto* wave = registry.find("patchy.filters.wave");
    CHECK(wave != nullptr);
    const auto spec = patchy::ui::filter_dialog_spec_for(*wave);
    bool drove_dialog = false;
    QTimer::singleShot(0, guarded([&] {
      auto* dialog = qobject_cast<QDialog*>(
          find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
      CHECK(dialog != nullptr);
      auto* waveform =
          dialog->findChild<QWidget*>(QStringLiteral("filterWaveformControl"));
      auto* amplitude =
          dialog->findChild<QSpinBox*>(QStringLiteral("filterAmplitudeSpin"));
      auto* wavelength =
          dialog->findChild<QSpinBox*>(QStringLiteral("filterWavelengthSpin"));
      auto* phase =
          dialog->findChild<QSpinBox*>(QStringLiteral("filterPhaseSpin"));
      CHECK(waveform != nullptr && amplitude != nullptr &&
            wavelength != nullptr && phase != nullptr);
      CHECK(waveform->property("filterWaveAmplitude").toInt() == 12);
      CHECK(waveform->property("filterWaveWavelength").toInt() == 48);
      CHECK(waveform->property("filterWavePhase").toInt() == 0);
      amplitude->setValue(20);
      QApplication::processEvents();
      CHECK(waveform->property("filterWaveAmplitude").toInt() == 20);
      const auto wave_center = waveform->rect().center();
      drag(*waveform, wave_center,
           wave_center + QPoint(waveform->width() / 4, -waveform->height() / 4));
      QApplication::processEvents();
      CHECK(amplitude->value() > 20);
      CHECK(phase->value() > 0);
      CHECK(waveform->property("filterWaveAmplitude").toInt() ==
            amplitude->value());
      CHECK(waveform->property("filterWavePhase").toInt() == phase->value());
      const auto wavelength_before = wavelength->value();
      send_wheel(*waveform, waveform->rect().center(), 120);
      QApplication::processEvents();
      CHECK(wavelength->value() == wavelength_before + 1);
      drove_dialog = true;
      dialog->accept();
    }));
    const auto settings = patchy::ui::request_filter_settings(nullptr, spec, {});
    CHECK(drove_dialog);
    CHECK(settings.has_value());
    CHECK(filter_integer(*settings, "amplitude") > 20);
    CHECK(filter_integer(*settings, "phase") > 0);
  }
}

void ui_filter_settings_dialog_proxy_preview_renders_and_center_overlay_drag_syncs_spins() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto* twirl = registry.find("patchy.filters.twirl");
  CHECK(twirl != nullptr);
  const auto spec = patchy::ui::filter_dialog_spec_for(*twirl);
  const auto pixels =
      solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(90, 140, 200));
  const patchy::Rect bounds{0, 0, 96, 64};
  const patchy::ui::FilterDialogPreviewSource source{&pixels, bounds, QRegion(),
                                                     &registry};

  bool drove_dialog = false;
  double dragged_center_x = 0.0;
  double dragged_center_y = 0.0;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QDialog*>(
        find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
    CHECK(dialog != nullptr);
    auto* preview_widget =
        dialog->findChild<QWidget*>(QStringLiteral("filterDialogPreview"));
    auto* preview =
        dynamic_cast<patchy::ui::ZoomableImagePreview*>(preview_widget);
    auto* center_x =
        dialog->findChild<QDoubleSpinBox*>(QStringLiteral("filterCenterXSpin"));
    auto* center_y =
        dialog->findChild<QDoubleSpinBox*>(QStringLiteral("filterCenterYSpin"));
    CHECK(preview != nullptr && center_x != nullptr && center_y != nullptr);
    CHECK(process_events_until(
        [&] {
          return preview->property("filterDialogRenderedFilterId").toString() ==
                 QStringLiteral("patchy.filters.twirl");
        },
        5000));
    CHECK(process_events_until(
        [&] {
          return preview->property("filterSpatialOverlayVisible").toBool();
        },
        3000));
    CHECK(preview->property("filterSpatialRadiusVisible").toBool());
    CHECK(center_x->value() == 50.0 && center_y->value() == 50.0);

    const auto displayed_size =
        QSizeF(preview->image().width() * preview->zoom(),
               preview->image().height() * preview->zoom());
    const QRectF displayed(
        QPointF((preview->width() - displayed_size.width()) / 2.0,
                (preview->height() - displayed_size.height()) / 2.0),
        displayed_size);
    const QPointF overlay_center(
        displayed.left() +
            preview->property("filterCenterXNormalized").toDouble() *
                displayed.width(),
        displayed.top() +
            preview->property("filterCenterYNormalized").toDouble() *
                displayed.height());
    const auto moved_center =
        QPointF(displayed.left() + displayed.width() * 0.70,
                displayed.top() + displayed.height() * 0.30)
            .toPoint();
    send_mouse(*preview, QEvent::MouseButtonPress, overlay_center.toPoint(),
               Qt::LeftButton, Qt::LeftButton);
    send_mouse(*preview, QEvent::MouseMove, moved_center, Qt::NoButton,
               Qt::LeftButton);
    send_mouse(*preview, QEvent::MouseButtonRelease, moved_center,
               Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    CHECK(center_x->value() > 50.0 && center_x->value() <= 100.0);
    CHECK(center_y->value() < 50.0 && center_y->value() >= 0.0);
    // Against the whole pixel the press landed on, not the 70/30 target it was
    // rounded from: at the preview's 220 px minimum height one pixel is over 0.002.
    const auto sent_x = (moved_center.x() - displayed.left()) / displayed.width();
    const auto sent_y = (moved_center.y() - displayed.top()) / displayed.height();
    CHECK(std::abs(preview->property("filterCenterXNormalized").toDouble() -
                   sent_x) <= 0.002);
    CHECK(std::abs(preview->property("filterCenterYNormalized").toDouble() -
                   sent_y) <= 0.002);
    CHECK(std::abs(sent_x - 0.70) <= 0.01 && std::abs(sent_y - 0.30) <= 0.01);
    dragged_center_x = center_x->value();
    dragged_center_y = center_y->value();
    save_widget_artifact("ui_filter_settings_dialog_proxy_preview", *dialog);
    drove_dialog = true;
    dialog->accept();
  }));
  const auto settings =
      patchy::ui::request_filter_settings(nullptr, spec, {}, {}, &source);
  CHECK(drove_dialog);
  CHECK(settings.has_value());
  CHECK(std::abs(std::get<double>(settings->parameters.at("center_x")) -
                 dragged_center_x) < 0.000001);
  CHECK(std::abs(std::get<double>(settings->parameters.at("center_y")) -
                 dragged_center_y) < 0.000001);
}

void ui_filter_settings_dialog_tilt_shift_overlay_defers_proxy_adoption_until_release() {
  patchy::FilterRegistry registry;
  patchy::register_builtin_filters(registry);
  const auto* tilt = registry.find("patchy.filters.tilt_shift_blur");
  CHECK(tilt != nullptr);
  const auto spec = patchy::ui::filter_dialog_spec_for(*tilt);
  const auto pixels =
      solid_pixels(96, 64, patchy::PixelFormat::rgba8(), QColor(200, 120, 60));
  const patchy::Rect bounds{0, 0, 96, 64};
  const patchy::ui::FilterDialogPreviewSource source{&pixels, bounds, QRegion(),
                                                     &registry};

  bool drove_dialog = false;
  QTimer::singleShot(0, guarded([&] {
    auto* dialog = qobject_cast<QDialog*>(
        find_top_level_dialog(QStringLiteral("patchyFilterDialog")));
    CHECK(dialog != nullptr);
    auto* preview_widget =
        dialog->findChild<QWidget*>(QStringLiteral("filterDialogPreview"));
    auto* preview =
        dynamic_cast<patchy::ui::ZoomableImagePreview*>(preview_widget);
    auto* center_x =
        dialog->findChild<QDoubleSpinBox*>(QStringLiteral("filterCenterXSpin"));
    CHECK(preview != nullptr && center_x != nullptr);
    CHECK(process_events_until(
        [&] {
          return preview->property("filterDialogRenderedFilterId").toString() ==
                 QStringLiteral("patchy.filters.tilt_shift_blur");
        },
        5000));
    CHECK(process_events_until(
        [&] {
          return preview->property("filterTiltShiftOverlayVisible").toBool();
        },
        3000));

    const auto pending_size = preview->image().size();
    const auto handle =
        preview->property("filterTiltShiftCenterPoint").toPoint();
    send_mouse(*preview, QEvent::MouseButtonPress, handle, Qt::LeftButton,
               Qt::LeftButton);
    send_mouse(*preview, QEvent::MouseMove, handle + QPoint(14, 8),
               Qt::NoButton, Qt::LeftButton);
    process_events_for(120);
    // Mid-gesture the size-changing proxy must not be adopted, so the
    // overlay's coordinate system cannot jump under the pointer.
    CHECK(preview->image().size() == pending_size);
    CHECK(center_x->value() > 50.0);
    send_mouse(*preview, QEvent::MouseButtonRelease, handle + QPoint(14, 8),
               Qt::LeftButton, Qt::NoButton);
    QApplication::processEvents();
    drove_dialog = true;
    dialog->accept();
  }));
  const auto settings =
      patchy::ui::request_filter_settings(nullptr, spec, {}, {}, &source);
  CHECK(drove_dialog);
  CHECK(settings.has_value());
  CHECK(std::get<double>(settings->parameters.at("center_x")) > 50.0);
}

}  // namespace

std::vector<patchy::test::TestCase> filter_catalog_dialog_tests() {
  return {
      {"ui_filter_catalog_and_menu_contracts_are_stable", ui_filter_catalog_and_menu_contracts_are_stable},
      {"ui_filter_progress_callback_can_cancel_heavy_filter",
       ui_filter_progress_callback_can_cancel_heavy_filter},
      {"ui_filter_progress_callback_can_cancel_simple_filter",
       ui_filter_progress_callback_can_cancel_simple_filter},
      {"ui_all_builtin_filters_report_progress",
       ui_all_builtin_filters_report_progress},
      {"ui_all_builtin_filters_complete_progress_monotonically",
       ui_all_builtin_filters_complete_progress_monotonically},
      {"ui_adjustment_pixel_progress_callback_can_cancel",
       ui_adjustment_pixel_progress_callback_can_cancel},
      {"ui_filter_settings_dialog_shows_before_initial_preview",
       ui_filter_settings_dialog_shows_before_initial_preview},
      {"ui_filter_settings_dialog_coalesces_rapid_slider_preview_callbacks",
       ui_filter_settings_dialog_coalesces_rapid_slider_preview_callbacks},
      {"ui_filter_settings_dialog_delivers_latest_after_slow_preview_callback",
       ui_filter_settings_dialog_delivers_latest_after_slow_preview_callback},
      {"ui_filter_settings_dialog_reset_restores_named_defaults_and_colors",
       ui_filter_settings_dialog_reset_restores_named_defaults_and_colors},
      {"ui_filter_settings_dialog_preview_off_sends_no_canvas_requests",
       ui_filter_settings_dialog_preview_off_sends_no_canvas_requests},
      {"ui_filter_settings_dialog_zoom_row_buttons_and_ok_width", ui_filter_settings_dialog_zoom_row_buttons_and_ok_width},
      {"ui_filter_settings_dialog_preview_beside_reset_and_remembered",
       ui_filter_settings_dialog_preview_beside_reset_and_remembered},
      {"ui_filter_dialog_opened_with_preview_off_never_touches_canvas",
       ui_filter_dialog_opened_with_preview_off_never_touches_canvas},
      {"ui_filter_parameter_panel_round_trips_catalog_and_legacy_specs",
       ui_filter_parameter_panel_round_trips_catalog_and_legacy_specs},
      {"ui_filter_settings_dialog_angle_dial_and_waveform_sync_numeric_controls",
       ui_filter_settings_dialog_angle_dial_and_waveform_sync_numeric_controls},
      {"ui_filter_settings_dialog_proxy_preview_renders_and_center_overlay_drag_syncs_spins",
       ui_filter_settings_dialog_proxy_preview_renders_and_center_overlay_drag_syncs_spins},
      {"ui_filter_settings_dialog_tilt_shift_overlay_defers_proxy_adoption_until_release",
       ui_filter_settings_dialog_tilt_shift_overlay_defers_proxy_adoption_until_release},
      {"ui_liquify_dialog_exposes_manual_tools_and_brush_controls",
       ui_liquify_dialog_exposes_manual_tools_and_brush_controls},
      {"ui_liquify_action_applies_selection_as_one_undo_step",
       ui_liquify_action_applies_selection_as_one_undo_step},
      {"ui_liquify_fragmented_selection_preview_and_apply", ui_liquify_fragmented_selection_preview_and_apply},
      {"ui_liquify_preview_selection_preserves_sample_mapping", ui_liquify_preview_selection_preserves_sample_mapping},
      {"ui_liquify_undo_redo_steps_strokes_and_restore", ui_liquify_undo_redo_steps_strokes_and_restore},
      {"ui_liquify_keys_choose_tools_and_size_without_reaching_the_main_window",
       ui_liquify_keys_choose_tools_and_size_without_reaching_the_main_window},
      {"ui_liquify_rate_and_pen_pressure", ui_liquify_rate_and_pen_pressure},
      {"ui_liquify_mesh_preview_toggle_and_reconstruct_amount", ui_liquify_mesh_preview_toggle_and_reconstruct_amount},
      {"ui_liquify_dialog_captures_in_both_schemes", ui_liquify_dialog_captures_in_both_schemes},
      {"ui_liquify_preview_shows_transparency_checkerboard", ui_liquify_preview_shows_transparency_checkerboard},
      {"ui_liquify_zoom_row_and_keys_set_the_view", ui_liquify_zoom_row_and_keys_set_the_view},
      {"ui_liquify_wheel_zooms_at_the_pointer_and_pans_like_the_canvas",
       ui_liquify_wheel_zooms_at_the_pointer_and_pans_like_the_canvas},
      {"ui_liquify_space_drag_pans_and_ctrl_alt_drags_zoom", ui_liquify_space_drag_pans_and_ctrl_alt_drags_zoom},
      {"ui_liquify_hand_drag_switches_modes_with_the_keys", ui_liquify_hand_drag_switches_modes_with_the_keys},
      {"ui_liquify_space_works_from_any_focus_but_typing", ui_liquify_space_works_from_any_focus_but_typing},
      {"ui_liquify_pointer_maps_to_the_layer_when_zoomed_and_panned",
       ui_liquify_pointer_maps_to_the_layer_when_zoomed_and_panned},
      {"ui_liquify_zoomed_view_shows_layer_pixels_that_match_apply",
       ui_liquify_zoomed_view_shows_layer_pixels_that_match_apply},
      {"ui_liquify_partial_renders_match_a_full_render", ui_liquify_partial_renders_match_a_full_render},
      {"ui_liquify_stroke_applies_queued_moves_by_dab_spacing",
       ui_liquify_stroke_applies_queued_moves_by_dab_spacing},
      {"ui_liquify_small_brush_changes_a_large_layer", ui_liquify_small_brush_changes_a_large_layer},
      {"ui_liquify_history_stays_within_its_byte_budget", ui_liquify_history_stays_within_its_byte_budget},
      {"ui_liquify_zoomed_dialog_captures_in_both_schemes", ui_liquify_zoomed_dialog_captures_in_both_schemes},
      {"ui_dialog_preview_checkerboard_matches_the_canvas_in_both_schemes",
       ui_dialog_preview_checkerboard_matches_the_canvas_in_both_schemes},
  };
}
