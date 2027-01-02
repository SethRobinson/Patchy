#include "ui/filter_workflows.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/measurement_units.hpp"

#include "core/adjustment_deep.hpp"
#include "core/clarity.hpp"
#include "core/grain.hpp"
#include "core/light_adjustment.hpp"
#include "core/pixel_depth.hpp"
#include "core/rect_utils.hpp"
#include "core/worker_budget.hpp"
#include "filters/smart_filter_recipe_mapping.hpp"
#include "formats/acv_curves_io.hpp"
#include "ui/app_settings.hpp"
#include "ui/blend_mode_ui.hpp"
#include "ui/coalesced_preview_emitter.hpp"
#include "ui/curves_editor.hpp"
#include "ui/curves_presets.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/filter_overlay_sync.hpp"
#include "ui/filter_parameter_panel.hpp"
#include "ui/filter_dialog_detail_preview.hpp"
#include "ui/filter_preview_proxy.hpp"
#include "ui/filter_workflows_internal.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/zoomable_image_preview.hpp"
#include "ui/theme_qss.hpp"
#include "ui/localization.hpp"
#include "ui/ui_text_size.hpp"

#include <QAbstractItemView>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLinearGradient>
#include <QListView>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPixmap>
#include <QPolygonF>
#include <QPushButton>
#include <QRect>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QSlider>
#include <QSizePolicy>
#include <QSpinBox>
#include <QTimer>
#include <QValidator>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace patchy::ui {

// The record math (clamp_levels_record, levels_master_record,
// set_levels_master_record, levels_record_for_channel,
// set_levels_record_for_channel) comes from core/adjustment_layer.hpp.

// Shared with adjustment_dialogs.cpp via ui/filter_workflows_internal.hpp.
LevelsSettings clamp_levels_settings(LevelsSettings settings) {
  set_levels_master_record(settings, levels_master_record(settings));
  settings.red = clamp_levels_record(settings.red);
  settings.green = clamp_levels_record(settings.green);
  settings.blue = clamp_levels_record(settings.blue);
  return settings;
}

namespace {

// NOT the same function as core's levels_channel: this lrounds the DOUBLE
// while core rounds through a float (clamp_byte), and the results differ by
// 1/255 on real inputs (e.g. value 4, record {0,45,121%,0,255}: 34 here,
// 35 in core). Do not "dedupe" one into the other without accepting a
// behavior change on both the dialog path and the render path.
double map_levels_real(double value, LevelsRecord record) {
  record = clamp_levels_record(record);
  const auto input_range = static_cast<double>(record.white_input - record.black_input);
  const auto gamma = static_cast<double>(record.gamma_percent) / 100.0;
  const auto output_range = static_cast<double>(record.white_output - record.black_output);
  const auto normalized = std::clamp((value - static_cast<double>(record.black_input)) / input_range, 0.0, 1.0);
  const auto leveled = gamma <= 0.0 ? normalized : levels_gamma_curve(normalized, gamma);
  return static_cast<double>(record.black_output) + leveled * output_range;
}

std::uint8_t levels_byte(double value) {
  return static_cast<std::uint8_t>(std::clamp(std::lround(value), 0L, 255L));
}

bool levels_record_is_identity(LevelsRecord record) {
  record = clamp_levels_record(record);
  return record.black_input == 0 && record.white_input == 255 && record.gamma_percent == 100 &&
         record.black_output == 0 && record.white_output == 255;
}

struct LevelsLuts {
  std::array<std::uint8_t, 256> red;
  std::array<std::uint8_t, 256> green;
  std::array<std::uint8_t, 256> blue;
};

// Composed channel-then-master transfer (Photoshop's order, the channel result
// passed on unrounded; see core's apply_levels) evaluated through map_levels_real for
// every input byte, so the LUT path stays bit-identical to the per-pixel
// double math it replaced. Never build these from core's build_adjustment_lut:
// the 1/255 rounding difference above is a behavior contract.
LevelsLuts build_levels_luts(const LevelsSettings& settings) {
  const auto master = levels_master_record(settings);
  LevelsLuts luts;
  for (int value = 0; value < 256; ++value) {
    const auto index = static_cast<std::size_t>(value);
    const auto map = [&master, value](LevelsRecord record) {
      const auto staged = levels_record_is_identity(record) ? static_cast<double>(value)
                                                            : map_levels_real(static_cast<double>(value), record);
      return levels_byte(map_levels_real(staged, master));
    };
    luts.red[index] = map(settings.red);
    luts.green[index] = map(settings.green);
    luts.blue[index] = map(settings.blue);
  }
  return luts;
}

}  // namespace

QString filter_action_object_name(const QString& identifier) {
  auto object_name = QStringLiteral("filterAction_") + identifier;
  object_name.replace(QLatin1Char('.'), QLatin1Char('_'));
  return object_name;
}

namespace {

// Catalog strings are translated dynamically (translate_data_text) so the Qt-free
// filter library does not depend on Qt. These markers give lupdate the strings in
// the shared data context.
[[maybe_unused]] constexpr const char* kFilterTranslationMarkers[] = {
    QT_TRANSLATE_NOOP("QObject", "Invert"),
    QT_TRANSLATE_NOOP("QObject", "Brightness/Contrast"),
    QT_TRANSLATE_NOOP("QObject", "Grayscale"),
    QT_TRANSLATE_NOOP("QObject", "Desaturate"),
    QT_TRANSLATE_NOOP("QObject", "Auto Tone"),
    QT_TRANSLATE_NOOP("QObject", "Auto Contrast"),
    QT_TRANSLATE_NOOP("QObject", "Auto Color"),
    QT_TRANSLATE_NOOP("QObject", "Soft Glow"),
    QT_TRANSLATE_NOOP("QObject", "Punchy Color"),
    QT_TRANSLATE_NOOP("QObject", "Noir"),
    QT_TRANSLATE_NOOP("QObject", "Cinematic Matte"),
    QT_TRANSLATE_NOOP("QObject", "Vintage Fade"),
    QT_TRANSLATE_NOOP("QObject", "Vintage Sepia"),
    QT_TRANSLATE_NOOP("QObject", "Threshold"),
    QT_TRANSLATE_NOOP("QObject", "Posterize"),
    QT_TRANSLATE_NOOP("QObject", "Box Blur"),
    QT_TRANSLATE_NOOP("QObject", "Sharpen"),
    QT_TRANSLATE_NOOP("QObject", "Unsharp Mask"),
    QT_TRANSLATE_NOOP("QObject", "High Pass"),
    QT_TRANSLATE_NOOP("QObject", "Median"),
    QT_TRANSLATE_NOOP("QObject", "Dust & Scratches"),
    QT_TRANSLATE_NOOP("QObject", "Surface Blur"),
    QT_TRANSLATE_NOOP("QObject", "Lens Blur"),
    QT_TRANSLATE_NOOP("QObject", "Iris Blur"),
    QT_TRANSLATE_NOOP("QObject", "Tilt-Shift Blur"),
    QT_TRANSLATE_NOOP("QObject", "Plastic Wrap"),
    QT_TRANSLATE_NOOP("QObject", "Gaussian Blur"),
    QT_TRANSLATE_NOOP("QObject", "Motion Blur"),
    QT_TRANSLATE_NOOP("QObject", "Radial Blur"),
    QT_TRANSLATE_NOOP("QObject", "Edge Detect"),
    QT_TRANSLATE_NOOP("QObject", "Emboss"),
    QT_TRANSLATE_NOOP("QObject", "Glowing Edges"),
    QT_TRANSLATE_NOOP("QObject", "Twirl"),
    QT_TRANSLATE_NOOP("QObject", "Wave"),
    QT_TRANSLATE_NOOP("QObject", "Pinch/Bloat"),
    QT_TRANSLATE_NOOP("QObject", "Clouds"),
    QT_TRANSLATE_NOOP("QObject", "Pixel Mosaic"),
    QT_TRANSLATE_NOOP("QObject", "Color Halftone"),
    QT_TRANSLATE_NOOP("QObject", "Analog Grain"),
    QT_TRANSLATE_NOOP("QObject", "Lens Vignette"),
    QT_TRANSLATE_NOOP("QObject", "Diffuse"),
    QT_TRANSLATE_NOOP("QObject", "Extrude"),
    QT_TRANSLATE_NOOP("QObject", "Find Edges"),
    QT_TRANSLATE_NOOP("QObject", "Solarize"),
    QT_TRANSLATE_NOOP("QObject", "Tiles"),
    QT_TRANSLATE_NOOP("QObject", "Trace Contour"),
    QT_TRANSLATE_NOOP("QObject", "Wind"),
    QT_TRANSLATE_NOOP("QObject", "Difference Clouds"),
    QT_TRANSLATE_NOOP("QObject", "Fibers"),
    QT_TRANSLATE_NOOP("QObject", "Flame"),
    QT_TRANSLATE_NOOP("QObject", "Lens Flare"),
    QT_TRANSLATE_NOOP("QObject", "Other"),
    QT_TRANSLATE_NOOP("QObject", "Adjustments"),
    QT_TRANSLATE_NOOP("QObject", "Photo Looks"),
    QT_TRANSLATE_NOOP("QObject", "Blur"),
    QT_TRANSLATE_NOOP("QObject", "Sharpen"),
    QT_TRANSLATE_NOOP("QObject", "Distort"),
    QT_TRANSLATE_NOOP("QObject", "Noise"),
    QT_TRANSLATE_NOOP("QObject", "Pixelate"),
    QT_TRANSLATE_NOOP("QObject", "Stylize"),
    QT_TRANSLATE_NOOP("QObject", "Render"),
    QT_TRANSLATE_NOOP("QObject", "Artistic"),
    QT_TRANSLATE_NOOP("QObject", "Amount"),
    QT_TRANSLATE_NOOP("QObject", "Brightness"),
    QT_TRANSLATE_NOOP("QObject", "Contrast"),
    QT_TRANSLATE_NOOP("QObject", "Glow"),
    QT_TRANSLATE_NOOP("QObject", "Intensity"),
    QT_TRANSLATE_NOOP("QObject", "Fade"),
    QT_TRANSLATE_NOOP("QObject", "Levels"),
    QT_TRANSLATE_NOOP("QObject", "Radius"),
    QT_TRANSLATE_NOOP("QObject", "Blades"),
    QT_TRANSLATE_NOOP("QObject", "Blade Curvature"),
    QT_TRANSLATE_NOOP("QObject", "Rotation"),
    QT_TRANSLATE_NOOP("QObject", "Angle"),
    QT_TRANSLATE_NOOP("QObject", "Distance"),
    QT_TRANSLATE_NOOP("QObject", "Samples"),
    QT_TRANSLATE_NOOP("QObject", "Strength"),
    QT_TRANSLATE_NOOP("QObject", "Highlight Strength"),
    QT_TRANSLATE_NOOP("QObject", "Height"),
    QT_TRANSLATE_NOOP("QObject", "Edge Width"),
    QT_TRANSLATE_NOOP("QObject", "Smoothness"),
    QT_TRANSLATE_NOOP("QObject", "Amplitude"),
    QT_TRANSLATE_NOOP("QObject", "Wavelength"),
    QT_TRANSLATE_NOOP("QObject", "Phase"),
    QT_TRANSLATE_NOOP("QObject", "Scale"),
    QT_TRANSLATE_NOOP("QObject", "Detail"),
    QT_TRANSLATE_NOOP("QObject", "Seed"),
    QT_TRANSLATE_NOOP("QObject", "Block Size"),
    QT_TRANSLATE_NOOP("QObject", "Cell Size"),
    QT_TRANSLATE_NOOP("QObject", "Center X"),
    QT_TRANSLATE_NOOP("QObject", "Center Y"),
    QT_TRANSLATE_NOOP("QObject", "Iris Width"),
    QT_TRANSLATE_NOOP("QObject", "Iris Height"),
    QT_TRANSLATE_NOOP("QObject", "Focus"),
    QT_TRANSLATE_NOOP("QObject", "Focus Half-Width"),
    QT_TRANSLATE_NOOP("QObject", "Transition Width"),
    QT_TRANSLATE_NOOP("QObject", "Level"),
    QT_TRANSLATE_NOOP("QObject", "Edge"),
    QT_TRANSLATE_NOOP("QObject", "Lower"),
    QT_TRANSLATE_NOOP("QObject", "Upper"),
    QT_TRANSLATE_NOOP("QObject", "Mode"),
    QT_TRANSLATE_NOOP("QObject", "Normal"),
    QT_TRANSLATE_NOOP("QObject", "Darken Only"),
    QT_TRANSLATE_NOOP("QObject", "Lighten Only"),
    QT_TRANSLATE_NOOP("QObject", "Method"),
    QT_TRANSLATE_NOOP("QObject", "Blast"),
    QT_TRANSLATE_NOOP("QObject", "Stagger"),
    QT_TRANSLATE_NOOP("QObject", "Direction"),
    QT_TRANSLATE_NOOP("QObject", "From the Right"),
    QT_TRANSLATE_NOOP("QObject", "From the Left"),
    QT_TRANSLATE_NOOP("QObject", "Length"),
    QT_TRANSLATE_NOOP("QObject", "Number of Tiles"),
    QT_TRANSLATE_NOOP("QObject", "Maximum Offset"),
    QT_TRANSLATE_NOOP("QObject", "Fill Gaps With"),
    QT_TRANSLATE_NOOP("QObject", "Background Color"),
    QT_TRANSLATE_NOOP("QObject", "Foreground Color"),
    QT_TRANSLATE_NOOP("QObject", "Inverse Image"),
    QT_TRANSLATE_NOOP("QObject", "Unaltered Image"),
    QT_TRANSLATE_NOOP("QObject", "Transparency"),
    QT_TRANSLATE_NOOP("QObject", "Block Shape"),
    QT_TRANSLATE_NOOP("QObject", "Blocks"),
    QT_TRANSLATE_NOOP("QObject", "Pyramids"),
    QT_TRANSLATE_NOOP("QObject", "Size"),
    QT_TRANSLATE_NOOP("QObject", "Depth"),
    QT_TRANSLATE_NOOP("QObject", "Heights"),
    QT_TRANSLATE_NOOP("QObject", "Random"),
    QT_TRANSLATE_NOOP("QObject", "Level-Based"),
    QT_TRANSLATE_NOOP("QObject", "Solid Front Faces"),
    QT_TRANSLATE_NOOP("QObject", "Variance"),
    QT_TRANSLATE_NOOP("QObject", "Flare Type"),
    QT_TRANSLATE_NOOP("QObject", "Classic"),
    QT_TRANSLATE_NOOP("QObject", "Star"),
    QT_TRANSLATE_NOOP("QObject", "Halo Ring"),
    QT_TRANSLATE_NOOP("QObject", "Wide Streak"),
    QT_TRANSLATE_NOOP("QObject", "Colors"),
    QT_TRANSLATE_NOOP("QObject", "Blue Gas"),
    QT_TRANSLATE_NOOP("QObject", "Green"),
    QT_TRANSLATE_NOOP("QObject", "Foreground to Background"),
    QT_TRANSLATE_NOOP("QObject", "Width"),
    QT_TRANSLATE_NOOP("QObject", "Turbulence"),
    QT_TRANSLATE_NOOP("QObject", "Base X"),
    QT_TRANSLATE_NOOP("QObject", "Base Y"),
    QT_TRANSLATE_NOOP("QObject", "Preset"),
    QT_TRANSLATE_NOOP("QObject", "Campfire"),
    QT_TRANSLATE_NOOP("QObject", "Candle"),
    QT_TRANSLATE_NOOP("QObject", "Torch"),
    QT_TRANSLATE_NOOP("QObject", "Wildfire"),
    QT_TRANSLATE_NOOP("QObject", "Fire Wall"),
    QT_TRANSLATE_NOOP("QObject", "Fire Line"),
    QT_TRANSLATE_NOOP("QObject", "Embers"),
    QT_TRANSLATE_NOOP("QObject", "Smoky Fire"),
    QT_TRANSLATE_NOOP("QObject", "Green Magic"),
    QT_TRANSLATE_NOOP("QObject", "Purple Spirit"),
    QT_TRANSLATE_NOOP("QObject", "Cold Flame"),
    QT_TRANSLATE_NOOP("QObject", "Base Line"),
    QT_TRANSLATE_NOOP("QObject", "Follow Path"),
    QT_TRANSLATE_NOOP("QObject", "Rise"),
    QT_TRANSLATE_NOOP("QObject", "Straight Up"),
    QT_TRANSLATE_NOOP("QObject", "Away from the Path"),
    QT_TRANSLATE_NOOP("QObject", "Flicker Size"),
    QT_TRANSLATE_NOOP("QObject", "Density"),
    QT_TRANSLATE_NOOP("QObject", "Lean"),
    QT_TRANSLATE_NOOP("QObject", "Core Brightness"),
    QT_TRANSLATE_NOOP("QObject", "Smoke"),
    QT_TRANSLATE_NOOP("QObject", "Sparks"),
    QT_TRANSLATE_NOOP("QObject", "Opacity"),
    QT_TRANSLATE_NOOP("QObject", "Angle"),
};

double numeric_filter_value(const FilterParameterValue& value, double fallback = 0.0) {
  if (const auto* integer = std::get_if<std::int64_t>(&value); integer != nullptr) {
    return static_cast<double>(*integer);
  }
  if (const auto* number = std::get_if<double>(&value); number != nullptr) {
    return *number;
  }
  return fallback;
}

QString filter_parameter_suffix(FilterParameterUnit unit) {
  switch (unit) {
    case FilterParameterUnit::Percent:
      return percent_suffix();
    case FilterParameterUnit::Pixels:
      return pixel_suffix();
    case FilterParameterUnit::Degrees:
      return degree_suffix();
    case FilterParameterUnit::None:
      return {};
  }
  return {};
}

}  // namespace

QString filter_display_name(const FilterDefinition& filter) {
  // Photoshop's parameterless filters share labels with the categories
  // ("Blur"); their own translations carry a disambiguation.
  if (const auto kind = native_smart_filter_kind_for(filter.identifier);
      kind.has_value() && parameterless_smart_filter_native(*kind) != nullptr) {
    return parameterless_smart_filter_display_name(*kind);
  }
  return translate_data_text(filter.display_name);
}

QString parameterless_smart_filter_display_name(SmartFilterKind kind) {
  switch (kind) {
    case SmartFilterKind::Blur:
      return QObject::tr("Blur", "Smart Filter");
    case SmartFilterKind::BlurMore:
      return QObject::tr("Blur More", "Smart Filter");
    case SmartFilterKind::Sharpen:
      return QObject::tr("Sharpen", "Smart Filter");
    case SmartFilterKind::SharpenMore:
      return QObject::tr("Sharpen More", "Smart Filter");
    case SmartFilterKind::Invert:
      return QObject::tr("Invert", "Smart Filter");
    case SmartFilterKind::Average:
      return QObject::tr("Average", "Smart Filter");
    case SmartFilterKind::SharpenEdges:
      return QObject::tr("Sharpen Edges", "Smart Filter");
    default:
      return {};
  }
}

QString filter_category_display_name(FilterCategory category) {
  switch (category) {
    case FilterCategory::Uncategorized:
      return translate_data_text("Other");
    case FilterCategory::Adjustment:
      return translate_data_text("Adjustments");
    case FilterCategory::PhotoLooks:
      return translate_data_text("Photo Looks");
    case FilterCategory::Blur:
      return translate_data_text("Blur");
    case FilterCategory::Sharpen:
      return translate_data_text("Sharpen");
    case FilterCategory::Distort:
      return translate_data_text("Distort");
    case FilterCategory::Noise:
      return translate_data_text("Noise");
    case FilterCategory::Pixelate:
      return translate_data_text("Pixelate");
    case FilterCategory::Stylize:
      return translate_data_text("Stylize");
    case FilterCategory::Render:
      return translate_data_text("Render");
    case FilterCategory::Artistic:
      return translate_data_text("Artistic");
  }
  return translate_data_text("Other");
}

QString filter_progress_stage_text(FilterProgressStage stage) {
  switch (stage) {
    case FilterProgressStage::Filtering:
      return QObject::tr("Filtering pixels");
    case FilterProgressStage::Blurring:
      return QObject::tr("Blurring pixels");
    case FilterProgressStage::Sharpening:
      return QObject::tr("Sharpening pixels");
    case FilterProgressStage::DetectingEdges:
      return QObject::tr("Detecting edges");
    case FilterProgressStage::Distorting:
      return QObject::tr("Distorting pixels");
    case FilterProgressStage::Twisting:
      return QObject::tr("Twisting pixels");
    case FilterProgressStage::Embossing:
      return QObject::tr("Embossing pixels");
    case FilterProgressStage::GeneratingClouds:
      return QObject::tr("Generating clouds");
    case FilterProgressStage::Pixelating:
      return QObject::tr("Pixelating blocks");
    case FilterProgressStage::RenderingHalftone:
      return QObject::tr("Rendering halftone");
    case FilterProgressStage::AddingGrain:
      return QObject::tr("Adding grain");
    case FilterProgressStage::ApplyingVignette:
      return QObject::tr("Applying vignette");
  }
  return QObject::tr("Filtering pixels");
}

bool is_adjustment_only_filter(const FilterDefinition& filter) {
  return filter.catalog.adjustment_only;
}

FilterDialogSpec filter_dialog_spec_for(const FilterDefinition& filter) {
  FilterDialogSpec spec;
  spec.identifier = QString::fromStdString(filter.identifier);
  spec.display_name = filter_display_name(filter);
  spec.schema_version = filter.catalog.schema_version;
  spec.controls.reserve(filter.catalog.parameters.size());
  for (const auto& parameter : filter.catalog.parameters) {
    const auto default_number = numeric_filter_value(parameter.default_value);
    FilterControlSpec control{
        translate_data_text(parameter.display_name),
        QString::fromStdString(parameter.control_object_name),
        static_cast<int>(std::lround(parameter.practical_minimum.value_or(
            parameter.minimum.value_or(0.0)))),
        static_cast<int>(std::lround(parameter.practical_maximum.value_or(
            parameter.maximum.value_or(100.0)))),
        static_cast<int>(std::lround(default_number)),
        filter_parameter_suffix(parameter.unit)};
    control.parameter_key = parameter.key;
    control.kind = parameter.kind;
    control.default_value = parameter.default_value;
    control.typed_minimum = parameter.minimum;
    control.typed_maximum = parameter.maximum;
    control.step = parameter.step;
    control.options = parameter.options;
    control.presentation = parameter.presentation;
    if (parameter.kind == FilterParameterKind::Double) {
      control.slider_minimum = parameter.practical_minimum.value_or(parameter.minimum.value_or(0.0));
      control.slider_maximum = parameter.practical_maximum.value_or(parameter.maximum.value_or(100.0));
    }
    spec.controls.push_back(std::move(control));
  }
  return spec;
}

std::optional<FilterInvocation> request_filter_settings(
    QWidget* parent, const FilterDialogSpec& spec, const std::function<void(FilterPreviewSettings)>& preview_changed,
    FilterInvocation initial, const FilterDialogPreviewSource* preview_source,
    SmartFilterBlendingSettings* blending, const std::function<QString(const FilterInvocation&)>& notice,
    FilterDialogSelectionLink* selection_link) {
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("patchyFilterDialog"));
  dialog.setProperty("patchy.filterIdentifier", spec.identifier);
  dialog.setWindowTitle(spec.display_name);
  auto* layout = new QVBoxLayout(&dialog);

  // Preview sits in the button row before Reset (added there below) and starts as the user
  // last left it in any filter dialog; on until first turned off (GitHub issue 667).
  auto* preview = new QCheckBox(QObject::tr("Preview"), &dialog);
  preview->setObjectName(QStringLiteral("filterPreviewCheck"));
  preview->setChecked(app_settings().value(kFilterDialogPreviewSettingsKey, true).toBool());

  if (initial.filter_id.empty()) {
    initial.filter_id = spec.identifier.toStdString();
    initial.schema_version = spec.schema_version;
  }

  // A long filter (Flame) puts its preview on the left and its controls in
  // two columns on the right, so the dialog stays short enough for a 1080p
  // screen at 150 %; shorter filters keep the preview above one column.
  const auto wide_layout = spec.controls.size() >= kFilterDialogTwoColumnControls &&
                           preview_source != nullptr && preview_source->pixels != nullptr &&
                           !preview_source->pixels->empty();
  QBoxLayout* preview_column = layout;
  QBoxLayout* controls_column = layout;
  if (wide_layout) {
    auto* body = new QHBoxLayout();
    body->setSpacing(18);
    auto* left = new QVBoxLayout();
    auto* right = new QVBoxLayout();
    body->addLayout(left, 2);
    body->addLayout(right, 3);
    layout->addLayout(body, 1);
    preview_column = left;
    controls_column = right;
  }

  // Optional bounded proxy preview (the gallery's center-preview machinery).
  // The proxy is built once from the immutable source; the live canvas
  // preview stays gated by filterPreviewCheck while the in-dialog proxy
  // always renders.
  const auto has_preview_source =
      preview_source != nullptr && preview_source->pixels != nullptr &&
      !preview_source->pixels->empty() && preview_source->registry != nullptr;
  FilterPreviewProxy dialog_proxy;
  Rect current_proxy_bounds{};
  Rect rendered_input_bounds{};
  ZoomableImagePreview* proxy_preview = nullptr;
  // The preview's logical frame is full size (GitHub issue 846): a reduced proxy of a large
  // layer is drawn scaled up into it, so the zoom readout and 100% mean what they do on the
  // canvas. `current_frame` is the proxy result's bounds in source-local full-size pixels.
  Rect current_frame{};
  const auto full_size_frame = [&](Rect proxy_bounds) {
    if (!has_preview_source || dialog_proxy.original.empty() ||
        (dialog_proxy.original.width() == preview_source->pixels->width() &&
         dialog_proxy.original.height() == preview_source->pixels->height())) {
      return proxy_bounds;
    }
    const auto scale_x = static_cast<double>(dialog_proxy.original.width()) / preview_source->pixels->width();
    const auto scale_y = static_cast<double>(dialog_proxy.original.height()) / preview_source->pixels->height();
    const auto left = static_cast<int>(std::lround(proxy_bounds.x / scale_x));
    const auto top = static_cast<int>(std::lround(proxy_bounds.y / scale_y));
    const auto right = static_cast<int>(std::lround((proxy_bounds.x + proxy_bounds.width) / scale_x));
    const auto bottom = static_cast<int>(std::lround((proxy_bounds.y + proxy_bounds.height) / scale_y));
    return Rect{left, top, std::max(1, right - left), std::max(1, bottom - top)};
  };
  std::optional<FilterDialogDetailPreview> detail_preview;
  if (has_preview_source) {
    dialog_proxy = make_filter_preview_proxy(
        *preview_source->pixels, preview_source->bounds,
        preview_source->selection, kFilterProxyMaximumDimension);
    proxy_preview = new ZoomableImagePreview(&dialog);
    proxy_preview->setObjectName(QStringLiteral("filterDialogPreview"));
    proxy_preview->setProperty("filterDialogRenderedFilterId", QString());
    // Beside two columns of controls the preview may narrow, so the dialog
    // still fits a 1024 px wide screen.
    proxy_preview->setMinimumSize(wide_layout ? 300 : 380, kFilterDialogPreviewMinimumHeight);
    current_proxy_bounds = Rect::from_size(dialog_proxy.original.width(),
                                           dialog_proxy.original.height());
    rendered_input_bounds = current_proxy_bounds;
    current_frame = full_size_frame(current_proxy_bounds);
    proxy_preview->set_image(image_from_pixels(dialog_proxy.original),
                             QSize(current_frame.width, current_frame.height));
    // A reduced proxy gets its visible area rendered at full size at 100% and above, when
    // the caller lends the pixels to a worker.
    if (preview_source->shared_pixels != nullptr && preview_source->shared_pixels.get() == preview_source->pixels &&
        (current_frame.width != current_proxy_bounds.width || current_frame.height != current_proxy_bounds.height)) {
      detail_preview.emplace(*proxy_preview, preview_source->shared_pixels, preview_source->bounds,
                             preview_source->selection,
                             std::make_shared<const FilterRegistry>(*preview_source->registry));
      detail_preview->set_frame(current_frame);
      proxy_preview->set_view_changed_callback([&detail_preview] {
        if (detail_preview.has_value()) {
          detail_preview->view_changed();
        }
      });
    }
    preview_column->addWidget(proxy_preview, 1);

    // "Zoom: <amount> - + 100% Fit", centered under the preview (GitHub issue 667).
    auto* zoom_row = new QHBoxLayout();
    zoom_row->setSpacing(4);
    zoom_row->addStretch(1);
    const auto zoom_controls =
        add_preview_zoom_controls(*zoom_row, &dialog, QStringLiteral("filterDialog"));
    zoom_row->addStretch(1);
    preview_column->addLayout(zoom_row);
    connect_preview_zoom_controls(zoom_controls, proxy_preview);
  }

  std::function<void()> schedule_preview_callback;
  std::function<void()> schedule_proxy_render_callback;
  std::function<void()> refresh_notice_callback;
  QLabel* notice_label = nullptr;
  if (notice) {
    notice_label = new QLabel(&dialog);
    notice_label->setObjectName(QStringLiteral("filterDialogNotice"));
    notice_label->setWordWrap(true);
    controls_column->addWidget(notice_label);
  }
  auto* panel = new FilterParameterPanel(&dialog);
  FilterParameterPanelOptions panel_options;
  panel_options.build_companions = true;
  // Long filters (Flame's 17 controls) lay their controls out in two columns.
  panel_options.two_columns_from = kFilterDialogTwoColumnControls;
  panel->rebuild(spec, initial, panel_options);
  panel->set_values_changed_callback(
      [&schedule_preview_callback, &schedule_proxy_render_callback,
       &refresh_notice_callback](const FilterParameterPanel::ValueChanges&) {
        if (refresh_notice_callback) {
          refresh_notice_callback();
        }
        if (schedule_preview_callback) {
          schedule_preview_callback();
        }
        if (schedule_proxy_render_callback) {
          schedule_proxy_render_callback();
        }
      });
  controls_column->addWidget(panel);
  if (wide_layout) {
    controls_column->addStretch(1);
  }

  // Smart-filter callers pass per-entry blending; the settings dialog is the
  // one place that edits a Smart Filter, so Mode/Opacity live here instead of
  // a separate blending-only dialog.
  QComboBox* blend_mode_combo = nullptr;
  QSlider* opacity_slider = nullptr;
  QDoubleSpinBox* opacity_spin = nullptr;
  const auto initial_blending =
      blending != nullptr ? *blending : SmartFilterBlendingSettings{};
  if (blending != nullptr) {
    auto* blending_label = new QLabel(QObject::tr("Blending"), &dialog);
    blending_label->setObjectName(QStringLiteral("smartFilterBlendingLabel"));
    auto blending_font = blending_label->font();
    blending_font.setBold(true);
    blending_label->setFont(blending_font);
    layout->addWidget(blending_label);

    auto* blending_form = new QFormLayout();
    layout->addLayout(blending_form);

    blend_mode_combo = new QComboBox(&dialog);
    blend_mode_combo->setObjectName(QStringLiteral("smartFilterBlendModeCombo"));
    add_blend_mode_items(blend_mode_combo, BlendModeMenu::Filter);
    const auto blend_mode_index =
        blend_mode_combo->findData(static_cast<int>(initial_blending.blend_mode));
    blend_mode_combo->setCurrentIndex(
        blend_mode_index >= 0
            ? blend_mode_index
            : blend_mode_combo->findData(static_cast<int>(BlendMode::Normal)));
    blending_form->addRow(QObject::tr("Mode:"), blend_mode_combo);

    auto* opacity_row = new QWidget(&dialog);
    auto* opacity_layout = new QHBoxLayout(opacity_row);
    opacity_layout->setContentsMargins(0, 0, 0, 0);
    opacity_slider = new QSlider(Qt::Horizontal, opacity_row);
    opacity_slider->setObjectName(QStringLiteral("smartFilterOpacitySlider"));
    opacity_slider->setRange(0, 100);
    opacity_spin = new QDoubleSpinBox(opacity_row);
    opacity_spin->setObjectName(QStringLiteral("smartFilterOpacitySpin"));
    opacity_spin->setRange(0.0, 100.0);
    opacity_spin->setDecimals(0);
    opacity_spin->setSingleStep(1.0);
    opacity_spin->setSuffix(percent_suffix());
    configure_dialog_spinbox(opacity_spin, 90);
    const auto initial_opacity = std::clamp(initial_blending.opacity, 0.0, 1.0);
    opacity_spin->setValue(initial_opacity * 100.0);
    opacity_slider->setValue(static_cast<int>(std::lround(initial_opacity * 100.0)));
    opacity_layout->addWidget(opacity_slider, 1);
    opacity_layout->addWidget(opacity_spin);
    blending_form->addRow(QObject::tr("Opacity:"), opacity_row);
  }

  auto build_settings = [&] {
    auto invocation = initial;
    invocation.filter_id = spec.identifier.toStdString();
    invocation.schema_version = spec.schema_version;
    panel->read_into(invocation);
    FilterPreviewSettings settings{preview->isChecked(), std::move(invocation)};
    if (blend_mode_combo != nullptr && opacity_spin != nullptr) {
      settings.blending = SmartFilterBlendingSettings{
          static_cast<BlendMode>(blend_mode_combo->currentData().toInt()),
          std::clamp(opacity_spin->value() / 100.0, 0.0, 1.0)};
    }
    return settings;
  };

  // With Preview off the canvas shows the original layer: the first preview-off request after
  // a canvas preview puts it back and drops any render in flight, and later changes send
  // nothing until Preview is on again, so editing values never touches the canvas (GitHub
  // issue 667). The canvas shows the original when the dialog opens, so a dialog opened with
  // Preview off sends nothing at all.
  bool canvas_shows_original = true;
  CoalescedPreviewEmitter<FilterPreviewSettings> preview_emitter(
      dialog, [&](const FilterPreviewSettings& settings) {
        if (!settings.preview_enabled && canvas_shows_original) {
          return;
        }
        canvas_shows_original = !settings.preview_enabled;
        if (preview_changed) {
          preview_changed(settings);
        }
      });
  auto schedule_preview = [&] { preview_emitter.schedule(build_settings()); };
  if (notice_label != nullptr) {
    refresh_notice_callback = [&] {
      const auto text = notice(build_settings().invocation);
      notice_label->setText(text);
      notice_label->setVisible(!text.isEmpty());
    };
    refresh_notice_callback();
  }
  auto flush_preview = [&] { preview_emitter.flush(build_settings()); };
  schedule_preview_callback = schedule_preview;

  QObject::connect(preview, &QCheckBox::toggled, &dialog, [&flush_preview](bool checked) {
    app_settings().setValue(kFilterDialogPreviewSettingsKey, checked);
    flush_preview();
  });
  if (blend_mode_combo != nullptr && opacity_slider != nullptr && opacity_spin != nullptr) {
    QObject::connect(opacity_slider, &QSlider::valueChanged, opacity_spin,
                     [opacity_spin](int value) {
                       opacity_spin->setValue(static_cast<double>(value));
                     });
    QObject::connect(opacity_spin, qOverload<double>(&QDoubleSpinBox::valueChanged), opacity_slider,
                     [opacity_slider](double value) {
                       const QSignalBlocker blocker(opacity_slider);
                       opacity_slider->setValue(static_cast<int>(std::lround(value)));
                     });
    QObject::connect(opacity_spin, qOverload<double>(&QDoubleSpinBox::valueChanged), &dialog,
                     [&schedule_preview](double) { schedule_preview(); });
    QObject::connect(blend_mode_combo, qOverload<int>(&QComboBox::currentIndexChanged), &dialog,
                     [&schedule_preview](int) { schedule_preview(); });
  }

  std::shared_ptr<FilterProxyPreviewState> proxy_state;
  std::shared_ptr<const FilterRegistry> proxy_registry;
  std::function<void()> refresh_dialog_overlay;
  // apply below captures this frame by reference while its render completion is
  // posted to QCoreApplication, so an exception escaping run_non_modal_dialog's
  // nested loop must not leave the state armed. Captured by reference because
  // proxy_state is assigned inside the block below, and declared at function
  // scope so the guard outlives that block; being the last declaration here
  // also means it runs before refresh_dialog_overlay, which apply calls.
  // close_filter_proxy_preview is null-safe and idempotent, so this is a no-op
  // when the preview branch never ran and a repeat of the call below when it
  // did.
  const auto close_proxy_state =
      qScopeGuard([&proxy_state] { close_filter_proxy_preview(proxy_state); });
  if (has_preview_source && proxy_preview != nullptr) {
    proxy_registry =
        std::make_shared<const FilterRegistry>(*preview_source->registry);
    proxy_state = std::make_shared<FilterProxyPreviewState>();
    proxy_state->apply = [&](FilterProxyRender rendered, FilterRecipe,
                             std::vector<std::uint64_t>, std::uint64_t,
                             std::string filter_id) {
      // A result that grew or shrank (a blur's radius) keeps the zoom and the view, so a
      // preview zoomed to 100% stays there while a value changes (GitHub issue 846).
      const auto frame = full_size_frame(rendered.bounds);
      proxy_preview->replace_image(rendered.image, QSize(frame.width, frame.height),
                                   QPointF(frame.x - current_frame.x, frame.y - current_frame.y));
      current_frame = frame;
      if (detail_preview.has_value()) {
        detail_preview->set_frame(frame);
      }
      proxy_preview->setProperty("filterDialogRenderedFilterId",
                                 QString::fromStdString(filter_id));
      current_proxy_bounds = rendered.bounds;
      rendered_input_bounds =
          rendered.entry_input_bounds.empty()
              ? Rect::from_size(dialog_proxy.original.width(),
                                dialog_proxy.original.height())
              : rendered.entry_input_bounds.front();
      if (refresh_dialog_overlay) {
        refresh_dialog_overlay();
      }
    };
    proxy_state->fail = [](QString) {};
    proxy_state->start = make_filter_proxy_render_start(
        proxy_state, proxy_registry, dialog_proxy,
        Rect{preview_source->bounds.x, preview_source->bounds.y,
             preview_source->pixels->width(),
             preview_source->pixels->height()},
        {});
    auto* proxy_timer = new QTimer(&dialog);
    proxy_timer->setSingleShot(true);
    proxy_timer->setInterval(35);
    const auto render_current = [&] {
      FilterRecipe recipe;
      FilterRecipeEntry entry;
      entry.invocation = build_settings().invocation;
      recipe.entries.push_back(std::move(entry));
      enqueue_filter_proxy_preview(proxy_state, std::move(recipe), {0}, 0,
                                   spec.identifier.toStdString());
    };
    QObject::connect(proxy_timer, &QTimer::timeout, &dialog, render_current);
    schedule_proxy_render_callback = [&, proxy_timer] {
      cancel_filter_proxy_preview(proxy_state);
      proxy_timer->start();
      if (detail_preview.has_value()) {
        detail_preview->set_invocation(build_settings().invocation);
      }
    };

    refresh_dialog_overlay = [&, proxy_preview] {
      const auto value_for = [&](const FilterControlSpec& control) {
        return panel->control_numeric_value(control);
      };
      const auto state = overlay_state_for(
          spec, value_for,
          FilterOverlayGeometry{rendered_input_bounds, current_proxy_bounds});
      proxy_preview->set_tilt_shift_overlay(state.tilt_shift);
      proxy_preview->set_center_radius_overlay(state.center_radius);
    };
    // The size-changing proxy is adopted only after release (the gallery's
    // deferred-adoption rule), so the overlay's coordinate system cannot jump
    // under the pointer mid-gesture.
    const auto finish_overlay_gesture = [&, proxy_timer](
                                            bool gesture_finished) {
      refresh_dialog_overlay();
      if (gesture_finished) {
        proxy_timer->start();
      } else {
        proxy_timer->stop();
        cancel_filter_proxy_preview(proxy_state);
      }
      schedule_preview();
    };
    proxy_preview->set_center_radius_changed_callback(
        [&, finish_overlay_gesture](NormalizedCenterRadiusOverlay overlay,
                                    bool gesture_finished) {
          const FilterOverlayGeometry geometry{rendered_input_bounds,
                                               current_proxy_bounds};
          const auto sync_role = [&](FilterParameterPresentation role,
                                     double requested) {
            if (const auto* control = panel->control_for(role);
                control != nullptr) {
              (void)panel->sync_control(*control, requested);
            }
          };
          sync_role(FilterParameterPresentation::CenterXPercent,
                    overlay_source_percent(
                        overlay.center.x(), geometry.input_bounds.x,
                        geometry.input_bounds.width, geometry.result_bounds.x,
                        geometry.result_bounds.width));
          sync_role(FilterParameterPresentation::CenterYPercent,
                    overlay_source_percent(
                        overlay.center.y(), geometry.input_bounds.y,
                        geometry.input_bounds.height, geometry.result_bounds.y,
                        geometry.result_bounds.height));
          if (overlay.radius.has_value()) {
            sync_role(FilterParameterPresentation::EffectRadiusPercent,
                      overlay_width_percent_from_normalized(*overlay.radius,
                                                            geometry));
          }
          finish_overlay_gesture(gesture_finished);
        });
    proxy_preview->set_tilt_shift_changed_callback(
        [&, finish_overlay_gesture](NormalizedTiltShiftOverlay overlay,
                                    bool gesture_finished) {
          const FilterOverlayGeometry geometry{rendered_input_bounds,
                                               current_proxy_bounds};
          const auto sync_role = [&](FilterParameterPresentation role,
                                     double requested) {
            if (const auto* control = panel->control_for(role);
                control != nullptr) {
              (void)panel->sync_control(*control, requested);
            }
          };
          sync_role(FilterParameterPresentation::CenterXPercent,
                    overlay_source_percent(
                        overlay.center.x(), geometry.input_bounds.x,
                        geometry.input_bounds.width, geometry.result_bounds.x,
                        geometry.result_bounds.width));
          sync_role(FilterParameterPresentation::CenterYPercent,
                    overlay_source_percent(
                        overlay.center.y(), geometry.input_bounds.y,
                        geometry.input_bounds.height, geometry.result_bounds.y,
                        geometry.result_bounds.height));
          sync_role(FilterParameterPresentation::Angle, overlay.angle_degrees);
          sync_role(FilterParameterPresentation::TiltFocusHalfWidthPercent,
                    overlay_width_percent_from_normalized(
                        overlay.focus_half_width, geometry));
          sync_role(FilterParameterPresentation::TiltTransitionWidthPercent,
                    overlay_width_percent_from_normalized(
                        overlay.transition_width, geometry));
          finish_overlay_gesture(gesture_finished);
        });
    refresh_dialog_overlay();
    schedule_proxy_render_callback();
  }

  // A selection changed on the canvas while the dialog is open (local-028): the proxy is
  // rebuilt from the same immutable source for the new selection (bounded, once per
  // change) and the canvas preview is emitted again for it.
  if (selection_link != nullptr) {
    selection_link->selection_changed = [&](const FilterSelection& selection) {
      if (proxy_state != nullptr && proxy_registry != nullptr && has_preview_source) {
        dialog_proxy = make_filter_preview_proxy(*preview_source->pixels, preview_source->bounds, selection,
                                                 kFilterProxyMaximumDimension);
        if (detail_preview.has_value()) {
          detail_preview->set_selection(selection);
        }
        cancel_filter_proxy_preview(proxy_state);
        proxy_state->start = make_filter_proxy_render_start(
            proxy_state, proxy_registry, dialog_proxy,
            Rect{preview_source->bounds.x, preview_source->bounds.y, preview_source->pixels->width(),
                 preview_source->pixels->height()},
            {});
        if (schedule_proxy_render_callback) {
          schedule_proxy_render_callback();
        }
      }
      flush_preview();
    };
  }
  // Declared after everything the link's function captures, so it is cleared first.
  const auto clear_selection_link = qScopeGuard([selection_link] {
    if (selection_link != nullptr) {
      selection_link->selection_changed = {};
    }
  });

  if (!spec.credit.isEmpty()) {
    auto* credit = new QLabel(spec.credit, &dialog);
    credit->setObjectName(QStringLiteral("filterDialogCreditLabel"));
    credit->setWordWrap(true);
    set_themed_style(*credit, QStringLiteral("color: @text_secondary;"));
    layout->addWidget(credit);
  }
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Reset,
                                       &dialog);
  if (spec.show_about) {
    // Reset role so it sits just right of Reset on every platform: Qt lays out a role's
    // buttons in insertion order, and the standard Reset was added first.
    auto* about = buttons->addButton(spec.about_text, QDialogButtonBox::ResetRole);
    about->setObjectName(QStringLiteral("filterDialogAboutButton"));
    about->setAutoDefault(false);
    QObject::connect(about, &QPushButton::clicked, &dialog, [&dialog, show_about = spec.show_about] {
      show_about(&dialog);
    });
  }
  // OK as wide as Cancel in every language (GitHub issue 667); Reset and About keep their own.
  match_ok_cancel_widths(*buttons);
  // Preview sits at the left of the button row, before Reset, as in the other preview dialogs
  // (GitHub issue 667). Outside the box, so no platform's button order can move it.
  auto* footer = new QHBoxLayout();
  footer->addWidget(preview);
  footer->addWidget(buttons, 1);
  layout->addLayout(footer);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  if (auto* reset = buttons->button(QDialogButtonBox::Reset); reset != nullptr) {
    QObject::connect(reset, &QPushButton::clicked, &dialog, [&] {
      panel->reset_to_defaults();
      if (blend_mode_combo != nullptr && opacity_spin != nullptr) {
        // Reset restores the entry's stored blending, not a global default:
        // the dialog edits one existing filter and Reset means "as opened".
        const QSignalBlocker combo_blocker(blend_mode_combo);
        const auto blend_mode_index = blend_mode_combo->findData(
            static_cast<int>(initial_blending.blend_mode));
        blend_mode_combo->setCurrentIndex(
            blend_mode_index >= 0
                ? blend_mode_index
                : blend_mode_combo->findData(static_cast<int>(BlendMode::Normal)));
        opacity_spin->setValue(std::clamp(initial_blending.opacity, 0.0, 1.0) * 100.0);
      }
      // Reset restores the values only: Preview stays as the user set it (GitHub issue 667).
      flush_preview();
    });
  }

  if (blending != nullptr) {
    append_themed_style(dialog, dialog_spinbox_button_style());
  }
  QTimer::singleShot(0, &dialog, [&dialog, &flush_preview, buttons] {
    // Again once the theme's button padding is applied.
    match_ok_cancel_widths(*buttons);
    if (dialog.isVisible()) {
      flush_preview();
    }
  });
  const auto accepted = run_non_modal_dialog(dialog) == QDialog::Accepted;
  close_filter_proxy_preview(proxy_state);
  if (!accepted) {
    return std::nullopt;
  }

  auto settings = build_settings();
  if (blending != nullptr && settings.blending.has_value()) {
    *blending = *settings.blending;
  }
  return std::move(settings.invocation);
}

// These helpers are file-private. Without the anonymous namespace they had
// external linkage at patchy::ui scope with no header declaration — a silent
// ODR trap the moment any other patchy::ui TU defines a same-named helper
// (filter_engine.cpp already has anon-namespace twins of several).
namespace {

void report_filter_progress(const FilterProgress* progress, int completed, int total,
                            FilterProgressStage stage = FilterProgressStage::Filtering) {
  if (progress == nullptr || !progress->update) {
    return;
  }
  if (!progress->update(std::clamp(completed, 0, std::max(1, total)), std::max(1, total), stage)) {
    throw FilterCancelled();
  }
}

void report_filter_row_progress(const FilterProgress* progress, std::int32_t y, std::int32_t height) {
  report_filter_progress(progress, y, height);
}

void finish_filter_row_progress(const FilterProgress* progress, std::int32_t height) {
  report_filter_progress(progress, height, height);
}

QRegion layer_selection_region(const QRegion& selection, Rect bounds) {
  if (selection.isEmpty() || bounds.empty()) {
    return {};
  }
  return selection.intersected(QRegion(QRect(bounds.x, bounds.y, bounds.width, bounds.height)));
}

template <typename PixelFn>
void for_each_selected_pixel(PixelBuffer& pixels, Rect bounds, const QRegion& selection, const FilterProgress* progress,
                             PixelFn&& pixel_fn) {
  if (selection.isEmpty()) {
    for (std::int32_t y = 0; y < pixels.height(); ++y) {
      report_filter_row_progress(progress, y, pixels.height());
      for (std::int32_t x = 0; x < pixels.width(); ++x) {
        pixel_fn(x, y);
      }
    }
    finish_filter_row_progress(progress, pixels.height());
    return;
  }

  const auto selected = layer_selection_region(selection, bounds);
  int total_rows = 0;
  for (const auto& rect : selected) {
    const auto local_left = std::max(0, rect.x() - bounds.x);
    const auto local_top = std::max(0, rect.y() - bounds.y);
    const auto local_right = std::min<std::int32_t>(pixels.width(), rect.x() + rect.width() - bounds.x);
    const auto local_bottom = std::min<std::int32_t>(pixels.height(), rect.y() + rect.height() - bounds.y);
    if (local_left < local_right && local_top < local_bottom) {
      total_rows += local_bottom - local_top;
    }
  }
  int completed_rows = 0;
  for (const auto& rect : selected) {
    const auto local_left = std::max(0, rect.x() - bounds.x);
    const auto local_top = std::max(0, rect.y() - bounds.y);
    const auto local_right = std::min<std::int32_t>(pixels.width(), rect.x() + rect.width() - bounds.x);
    const auto local_bottom = std::min<std::int32_t>(pixels.height(), rect.y() + rect.height() - bounds.y);
    for (std::int32_t y = local_top; y < local_bottom; ++y) {
      report_filter_progress(progress, completed_rows, total_rows);
      for (std::int32_t x = local_left; x < local_right; ++x) {
        pixel_fn(x, y);
      }
      ++completed_rows;
    }
  }
  report_filter_progress(progress, total_rows, total_rows);
}

// Row-span twin of for_each_selected_pixel: one callback per contiguous row
// span, identical progress cadence and cancellation points. row_fn signature:
// void(std::int32_t y, std::int32_t x_begin, std::int32_t x_end).
template <typename RowFn>
void for_each_selected_row_span(PixelBuffer& pixels, Rect bounds, const QRegion& selection,
                                const FilterProgress* progress, RowFn&& row_fn) {
  if (selection.isEmpty()) {
    for (std::int32_t y = 0; y < pixels.height(); ++y) {
      report_filter_row_progress(progress, y, pixels.height());
      row_fn(y, 0, pixels.width());
    }
    finish_filter_row_progress(progress, pixels.height());
    return;
  }

  const auto selected = layer_selection_region(selection, bounds);
  int total_rows = 0;
  for (const auto& rect : selected) {
    const auto local_left = std::max(0, rect.x() - bounds.x);
    const auto local_top = std::max(0, rect.y() - bounds.y);
    const auto local_right = std::min<std::int32_t>(pixels.width(), rect.x() + rect.width() - bounds.x);
    const auto local_bottom = std::min<std::int32_t>(pixels.height(), rect.y() + rect.height() - bounds.y);
    if (local_left < local_right && local_top < local_bottom) {
      total_rows += local_bottom - local_top;
    }
  }
  int completed_rows = 0;
  for (const auto& rect : selected) {
    const auto local_left = std::max(0, rect.x() - bounds.x);
    const auto local_top = std::max(0, rect.y() - bounds.y);
    const auto local_right = std::min<std::int32_t>(pixels.width(), rect.x() + rect.width() - bounds.x);
    const auto local_bottom = std::min<std::int32_t>(pixels.height(), rect.y() + rect.height() - bounds.y);
    for (std::int32_t y = local_top; y < local_bottom; ++y) {
      report_filter_progress(progress, completed_rows, total_rows);
      row_fn(y, local_left, local_right);
      ++completed_rows;
    }
  }
  report_filter_progress(progress, total_rows, total_rows);
}

// Full-buffer strip fan-out for pure per-pixel span kernels. Engages only when
// there is no selection and no progress sink (preview requests): progress
// callbacks and FilterCancelled must never cross threads, and the selection
// walk's rect order is pinned by tests. Returns false when the caller must run
// the sequential span walk instead.
template <typename SpanFn>
bool apply_row_spans_in_parallel(PixelBuffer& pixels, const QRegion& selection, const FilterProgress* progress,
                                 const SpanFn& span_fn) {
#if defined(Q_OS_WASM)
  // Preview computes already run on a pooled worker thread; a nested fan-out
  // there can stall on a dry pthread pool (see core/worker_budget.hpp).
  Q_UNUSED(pixels);
  Q_UNUSED(selection);
  Q_UNUSED(progress);
  Q_UNUSED(span_fn);
  return false;
#else
  if (progress != nullptr || !selection.isEmpty()) {
    return false;
  }
  const auto area = static_cast<std::int64_t>(pixels.width()) * pixels.height();
  const auto hardware_threads = patchy::hardware_worker_threads();
  const auto workers = patchy::max_blocking_fanout_workers(
      std::clamp(std::min(pixels.height() / 128, hardware_threads), 1, 16));
  if (area < 1'000'000 || workers < 2 || qEnvironmentVariableIsSet("PATCHY_RENDER_SINGLE_THREADED")) {
    return false;
  }
  // Detach the copy-on-write storage on this thread before the fan-out: the
  // preview buffer shares bytes with the dialog's snapshot until the first
  // mutation, and concurrent detaches race.
  (void)pixels.data();
  std::vector<std::future<void>> strips;
  strips.reserve(static_cast<std::size_t>(workers));
  const auto width = pixels.width();
  const auto rows_per_strip = (pixels.height() + workers - 1) / workers;
  for (std::int32_t start = 0; start < pixels.height(); start += rows_per_strip) {
    const auto end = std::min<std::int32_t>(start + rows_per_strip, pixels.height());
    strips.push_back(std::async(std::launch::async, [&span_fn, width, start, end] {
      for (std::int32_t y = start; y < end; ++y) {
        span_fn(y, 0, width);
      }
    }));
  }
  for (auto& strip : strips) {
    strip.get();
  }
  return true;
#endif
}

void restore_pixels_outside_selection(PixelBuffer& pixels, const PixelBuffer& original, const QRegion& selection,
                                      Rect bounds) {
  if (selection.isEmpty() || pixels.format() != original.format() || pixels.width() != original.width() ||
      pixels.height() != original.height()) {
    return;
  }

  const auto selected = layer_selection_region(selection, bounds);
  if (selected.isEmpty()) {
    pixels = original;
    return;
  }

  auto filtered = std::move(pixels);
  pixels = original;
  const auto pixel_bytes = bytes_per_pixel(pixels.format());
  for (const auto& rect : selected) {
    const auto local_left = std::max(0, rect.x() - bounds.x);
    const auto local_top = std::max(0, rect.y() - bounds.y);
    const auto local_right = std::min<std::int32_t>(pixels.width(), rect.x() + rect.width() - bounds.x);
    const auto local_bottom = std::min<std::int32_t>(pixels.height(), rect.y() + rect.height() - bounds.y);
    const auto row_bytes = static_cast<std::size_t>(std::max(0, local_right - local_left)) * pixel_bytes;
    if (row_bytes == 0U) {
      continue;
    }
    for (std::int32_t y = local_top; y < local_bottom; ++y) {
      const auto* src = filtered.pixel(local_left, y);
      auto* dst = pixels.pixel(local_left, y);
      std::copy(src, src + row_bytes, dst);
    }
  }
}

PixelBuffer copy_buffer_rect(const PixelBuffer& src, Rect rect) {
  PixelBuffer out(rect.width, rect.height, src.format());
  const auto row_bytes = static_cast<std::size_t>(rect.width) * bytes_per_pixel(src.format());
  for (std::int32_t y = 0; y < rect.height; ++y) {
    const auto* source_row = src.pixel(rect.x, rect.y + y);
    auto* dest_row = out.pixel(0, y);
    std::copy(source_row, source_row + row_bytes, dest_row);
  }
  return out;
}

void blit_buffer_rect(PixelBuffer& dst, const PixelBuffer& src, std::int32_t dst_x, std::int32_t dst_y) {
  const auto row_bytes = static_cast<std::size_t>(src.width()) * bytes_per_pixel(src.format());
  for (std::int32_t y = 0; y < src.height(); ++y) {
    const auto* source_row = src.pixel(0, y);
    auto* dest_row = dst.pixel(dst_x, dst_y + y);
    std::copy(source_row, source_row + row_bytes, dest_row);
  }
}

}  // namespace

namespace {

template <typename Filter>
PixelBuffer build_filter_preview_pixels_impl(const PixelBuffer& original, const QRegion& selection, Rect bounds,
                                              const FilterRegistry& registry, const Filter& filter,
                                              const FilterProgress* progress, Rect* result_bounds) {
  if (result_bounds != nullptr) {
    *result_bounds = bounds;
  }
  if (!selection.isEmpty() && layer_selection_region(selection, bounds).isEmpty()) {
    return original;
  }

  if (selection.isEmpty()) {
    auto rendered = registry.render(filter, original, bounds, true, progress);
    if (result_bounds != nullptr) {
      *result_bounds = rendered.bounds;
    }
    return std::move(rendered.pixels);
  }

  auto pixels = original;
  if (const auto support = registry.translation_invariant_support(filter); support.has_value()) {
    const auto selected = layer_selection_region(selection, bounds);
    const QRect layer_rect(bounds.x, bounds.y, bounds.width, bounds.height);
    const auto work =
        selected.boundingRect().adjusted(-*support, -*support, *support, *support).intersected(layer_rect);
    if (!work.isEmpty() && work != layer_rect) {
      const Rect work_local{work.x() - bounds.x, work.y() - bounds.y, work.width(), work.height()};
      auto window = copy_buffer_rect(original, work_local);
      registry.apply(filter, window, progress);
      blit_buffer_rect(pixels, window, work_local.x, work_local.y);
      restore_pixels_outside_selection(pixels, original, selection, bounds);
      return pixels;
    }
  }

  registry.apply(filter, pixels, progress);
  restore_pixels_outside_selection(pixels, original, selection, bounds);
  return pixels;
}

}  // namespace

FilterSelection filter_selection(const CanvasWidget& canvas) {
  FilterSelection selection(canvas.selected_document_region());
  if (selection.region.isEmpty() || !canvas.selection_has_partial_alpha()) {
    return selection;
  }
  const auto rect = selection.region.boundingRect();
  selection.coverage_bounds = Rect{rect.x(), rect.y(), rect.width(), rect.height()};
  selection.coverage = selection_mask_pixels(canvas, rect);
  return selection;
}

void blend_by_selection_coverage(PixelBuffer& result, const PixelBuffer& original, Rect bounds,
                                 const FilterSelection& selection) {
  const auto& coverage = selection.coverage;
  if (coverage.empty() || result.empty() || result.format() != original.format() ||
      result.width() != original.width() || result.height() != original.height()) {
    return;
  }
  const QRect layer_rect(bounds.x, bounds.y, result.width(), result.height());
  const QRect coverage_rect(selection.coverage_bounds.x, selection.coverage_bounds.y, coverage.width(),
                            coverage.height());
  const auto area = layer_rect.intersected(coverage_rect);
  if (area.isEmpty()) {
    return;
  }
  const auto format = result.format();
  const auto pixel_bytes = bytes_per_pixel(format);
  const auto color = format.channels >= 3U;
  for (int y = area.top(); y <= area.bottom(); ++y) {
    const auto* cover_row = coverage.pixel(area.left() - coverage_rect.x(), y - coverage_rect.y());
    const auto* before = original.pixel(area.left() - layer_rect.x(), y - layer_rect.y());
    auto* after = result.pixel(area.left() - layer_rect.x(), y - layer_rect.y());
    for (int x = 0; x < area.width(); ++x, before += pixel_bytes, after += pixel_bytes) {
      const auto cover = cover_row[x];
      if (cover == 255U) {
        continue;
      }
      if (cover == 0U) {
        std::copy(before, before + pixel_bytes, after);
        continue;
      }
      const auto t = static_cast<float>(cover) / 255.0F;
      if (!color) {
        for (std::size_t c = 0; c < pixel_bytes; ++c) {
          after[c] = static_cast<std::uint8_t>(
              std::lround(static_cast<float>(before[c]) + (static_cast<float>(after[c]) - before[c]) * t));
        }
        continue;
      }
      // Straight RGBA mixed through premultiplied values, so a pixel the filter made
      // transparent never lends its hidden color to the blend.
      const auto from = load_pixel(format, before);
      auto to = load_pixel(format, after);
      const auto alpha = from[3] + (to[3] - from[3]) * t;
      for (std::size_t c = 0; c < 3U; ++c) {
        const auto premultiplied = from[c] * from[3] * (1.0F - t) + to[c] * to[3] * t;
        to[c] = alpha > 0.0F ? premultiplied / alpha : 0.0F;
      }
      to[3] = alpha;
      store_pixel(format, after, to);
    }
  }
}

PixelBuffer build_filter_preview_pixels(const PixelBuffer& original, const FilterSelection& selection, Rect bounds,
                                         const FilterRegistry& registry, const FilterPreviewSettings& settings,
                                         const FilterProgress* progress, Rect* result_bounds) {
  if (!settings.preview_enabled) {
    if (result_bounds != nullptr) {
      *result_bounds = bounds;
    }
    return original;
  }
  // With a selection the result keeps the layer's bounds, so a soft selection blends in place.
  auto pixels = build_filter_preview_pixels_impl(original, selection.region, bounds, registry, settings.invocation,
                                                 progress, result_bounds);
  blend_by_selection_coverage(pixels, original, bounds, selection);
  return pixels;
}

PixelBuffer build_filter_preview_pixels(const PixelBuffer& original, const FilterSelection& selection, Rect bounds,
                                         const FilterRegistry& registry, const FilterRecipe& recipe,
                                         const FilterProgress* progress, Rect* result_bounds) {
  auto pixels =
      build_filter_preview_pixels_impl(original, selection.region, bounds, registry, recipe, progress, result_bounds);
  blend_by_selection_coverage(pixels, original, bounds, selection);
  return pixels;
}

bool filter_recipe_fills_entire_canvas(const FilterRegistry& registry, const FilterRecipe& recipe) {
  for (const auto& entry : recipe.entries) {
    if (!entry.enabled || entry.opacity <= 0.0) {
      continue;
    }
    const auto* filter = registry.find(entry.invocation.filter_id);
    if (filter != nullptr && filter->catalog.fills_entire_canvas) {
      return true;
    }
  }
  return false;
}

std::optional<CanvasFilterSource> make_canvas_filling_filter_source(const PixelBuffer& original, Rect bounds,
                                                                    Rect canvas_bounds) {
  if (original.format().channels < 4 || canvas_bounds.empty() || bounds.empty()) {
    return std::nullopt;
  }
  const auto united = unite_rect(bounds, canvas_bounds);
  if (united.x == bounds.x && united.y == bounds.y && united.width == bounds.width &&
      united.height == bounds.height) {
    return std::nullopt;
  }
  CanvasFilterSource source;
  source.bounds = united;
  source.pixels = PixelBuffer(united.width, united.height, original.format());
  source.pixels.clear(0);
  blit_buffer_rect(source.pixels, original, bounds.x - united.x, bounds.y - united.y);
  return source;
}

bool pixel_buffers_equal(const PixelBuffer& lhs, const PixelBuffer& rhs) {
  return lhs.format() == rhs.format() && lhs.width() == rhs.width() && lhs.height() == rhs.height() &&
         lhs.data().size() == rhs.data().size() && std::equal(lhs.data().begin(), lhs.data().end(), rhs.data().begin());
}

bool editable_rgb8_layer(const Layer* layer) {
  return layer != nullptr && layer->kind() == LayerKind::Pixel && layer->pixels().format().bit_depth == BitDepth::UInt8 &&
         layer->pixels().format().channels >= 3;
}

bool editable_rgb_layer_any_depth(const Layer* layer) {
  return layer != nullptr && layer->kind() == LayerKind::Pixel && std::as_const(*layer).pixels().format().channels >= 3;
}

namespace {

// Runs an in-place adjustment, then blends it with the untouched pixels by a soft
// selection's coverage (the copy shares storage until the adjustment writes).
template <typename Apply>
void apply_with_selection_coverage(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection,
                                   Apply&& apply) {
  if (selection.coverage.empty()) {
    apply();
    return;
  }
  const auto original = pixels;
  apply();
  blend_by_selection_coverage(pixels, original, bounds, selection);
}

// 16/32-bit destructive adjustments (docs/high-bit-depth.md): the adjustment layer's
// Photoshop-calibrated deep transfer (DeepAdjuster) on every selected pixel, in the
// buffer's own domain (32-bit Levels and Curves work on linear values, as in Photoshop);
// alpha is left untouched.
void apply_adjustment_to_deep_pixels(PixelBuffer& pixels, Rect bounds, const QRegion& selection,
                                     const AdjustmentSettings& settings, const FilterProgress* progress) {
  const auto format = pixels.format();
  const DeepAdjuster adjuster(settings, format.bit_depth == BitDepth::Float32 ? DeepDomain::Linear
                                                                               : DeepDomain::Encoded);
  const auto pixel_bytes = bytes_per_pixel(format);
  const auto apply_span = [&](std::int32_t y, std::int32_t x_begin, std::int32_t x_end) {
    auto* px = pixels.row(y).data() + static_cast<std::size_t>(x_begin) * pixel_bytes;
    for (std::int32_t x = x_begin; x < x_end; ++x, px += pixel_bytes) {
      auto value = load_pixel(format, px);
      const auto adjusted = adjuster.apply({value[0], value[1], value[2]});
      value[0] = adjusted[0];
      value[1] = adjusted[1];
      value[2] = adjusted[2];
      store_pixel(format, px, value);
    }
  };
  if (apply_row_spans_in_parallel(pixels, selection, progress, apply_span)) {
    return;
  }
  for_each_selected_row_span(pixels, bounds, selection, progress, apply_span);
}

}  // namespace

static void apply_levels_to_pixels_hard(PixelBuffer& pixels, Rect bounds, const QRegion& selection, LevelsSettings settings,
                            const FilterProgress* progress) {
  settings = clamp_levels_settings(settings);
  if (pixels.format().bit_depth != BitDepth::UInt8) {
    AdjustmentSettings adjustment;
    adjustment.kind = AdjustmentKind::Levels;
    adjustment.levels = sanitized_levels_adjustment(settings);
    apply_adjustment_to_deep_pixels(pixels, bounds, selection, adjustment, progress);
    return;
  }
  const auto luts = build_levels_luts(settings);
  const auto pixel_bytes = bytes_per_pixel(pixels.format());

  const auto apply_span = [&](std::int32_t y, std::int32_t x_begin, std::int32_t x_end) {
    auto* px = pixels.row(y).data() + static_cast<std::size_t>(x_begin) * pixel_bytes;
    for (std::int32_t x = x_begin; x < x_end; ++x, px += pixel_bytes) {
      px[0] = luts.red[px[0]];
      px[1] = luts.green[px[1]];
      px[2] = luts.blue[px[2]];
      // alpha (px[3]) is left untouched
    }
  };
  if (apply_row_spans_in_parallel(pixels, selection, progress, apply_span)) {
    return;
  }
  for_each_selected_row_span(pixels, bounds, selection, progress, apply_span);
}

static void apply_curves_to_pixels_hard(PixelBuffer& pixels, Rect bounds, const QRegion& selection, CurvesSettings settings,
                            const FilterProgress* progress) {
  if (pixels.format().bit_depth != BitDepth::UInt8) {
    AdjustmentSettings adjustment;
    adjustment.kind = AdjustmentKind::Curves;
    adjustment.curves = settings;
    apply_adjustment_to_deep_pixels(pixels, bounds, selection, adjustment, progress);
    return;
  }
  const auto lut = build_curves_lut(settings);
  const auto pixel_bytes = bytes_per_pixel(pixels.format());

  // Row spans over the worker threads, as Levels does: the live preview redoes this for
  // every curve change, and a single thread lagged on a large photo (#687 follow-up).
  const auto apply_span = [&](std::int32_t y, std::int32_t x_begin, std::int32_t x_end) {
    auto* px = pixels.row(y).data() + static_cast<std::size_t>(x_begin) * pixel_bytes;
    for (std::int32_t x = x_begin; x < x_end; ++x, px += pixel_bytes) {
      px[0] = lut.red[px[0]];
      px[1] = lut.green[px[1]];
      px[2] = lut.blue[px[2]];
    }
  };
  if (apply_row_spans_in_parallel(pixels, selection, progress, apply_span)) {
    return;
  }
  for_each_selected_row_span(pixels, bounds, selection, progress, apply_span);
}

static void apply_hue_saturation_to_pixels_hard(PixelBuffer& pixels, Rect bounds, const QRegion& selection,
                                    HueSaturationSettings settings, const FilterProgress* progress) {
  // Route through the core math so the destructive filter matches an adjustment
  // layer with identical settings exactly, in master mode as well as colorize.
  // to_hue_saturation_adjustment already clamps every slider. No LUT is
  // possible (the transfer depends on the full RGB triple), but the per-pixel
  // function is pure, so the strip fan-out is byte-identical to the
  // sequential walk.
  AdjustmentSettings adjustment;
  adjustment.kind = AdjustmentKind::HueSaturation;
  adjustment.hue_saturation = to_hue_saturation_adjustment(settings);
  if (pixels.format().bit_depth != BitDepth::UInt8) {
    apply_adjustment_to_deep_pixels(pixels, bounds, selection, adjustment, progress);
    return;
  }
  const auto pixel_bytes = bytes_per_pixel(pixels.format());

  const auto apply_span = [&](std::int32_t y, std::int32_t x_begin, std::int32_t x_end) {
    auto* px = pixels.row(y).data() + static_cast<std::size_t>(x_begin) * pixel_bytes;
    for (std::int32_t x = x_begin; x < x_end; ++x, px += pixel_bytes) {
      const auto adjusted = apply_adjustment_to_color(RgbColor{px[0], px[1], px[2]}, adjustment);
      px[0] = adjusted.red;
      px[1] = adjusted.green;
      px[2] = adjusted.blue;
      // alpha (px[3]) is left untouched
    }
  };
  if (apply_row_spans_in_parallel(pixels, selection, progress, apply_span)) {
    return;
  }
  for_each_selected_row_span(pixels, bounds, selection, progress, apply_span);
}

static void apply_color_balance_to_pixels_hard(PixelBuffer& pixels, Rect bounds, const QRegion& selection,
                                   ColorBalanceSettings settings, const FilterProgress* progress) {
  // The core math, so the destructive command matches a Color Balance adjustment
  // layer with the same settings exactly. Without Preserve Luminosity the
  // transfer is per channel and collapses to a LUT; with it the channels mix.
  AdjustmentSettings adjustment;
  adjustment.kind = AdjustmentKind::ColorBalance;
  adjustment.color_balance = settings;
  if (pixels.format().bit_depth != BitDepth::UInt8) {
    apply_adjustment_to_deep_pixels(pixels, bounds, selection, adjustment, progress);
    return;
  }
  const auto lut = build_adjustment_lut(adjustment);
  const auto pixel_bytes = bytes_per_pixel(pixels.format());
  const auto apply_span = [&](std::int32_t y, std::int32_t x_begin, std::int32_t x_end) {
    auto* px = pixels.row(y).data() + static_cast<std::size_t>(x_begin) * pixel_bytes;
    for (std::int32_t x = x_begin; x < x_end; ++x, px += pixel_bytes) {
      if (lut.has_value()) {
        px[0] = lut->red[px[0]];
        px[1] = lut->green[px[1]];
        px[2] = lut->blue[px[2]];
        continue;
      }
      const auto adjusted = apply_adjustment_to_color(RgbColor{px[0], px[1], px[2]}, adjustment);
      px[0] = adjusted.red;
      px[1] = adjusted.green;
      px[2] = adjusted.blue;
    }
  };
  if (apply_row_spans_in_parallel(pixels, selection, progress, apply_span)) {
    return;
  }
  for_each_selected_row_span(pixels, bounds, selection, progress, apply_span);
}

// Grain on every selected pixel, at any depth: the offsets of the document pixels under the
// layer, as the compositor gives a Grain adjustment layer.
static void apply_grain_to_pixels_hard(PixelBuffer& pixels, Rect bounds, const QRegion& selection,
                                       const GrainAdjustment& grain, const GrainCanvas& canvas,
                                       const FilterProgress* progress) {
  const GrainField field(grain, canvas);
  const auto format = pixels.format();
  const auto domain = format.bit_depth == BitDepth::Float32 ? DeepDomain::Linear : DeepDomain::Encoded;
  const auto pixel_bytes = bytes_per_pixel(format);
  const auto apply_span = [&](std::int32_t y, std::int32_t x_begin, std::int32_t x_end) {
    std::vector<float> offsets(static_cast<std::size_t>(x_end - x_begin));
    field.fill(Rect{bounds.x + x_begin, bounds.y + y, x_end - x_begin, 1}, offsets);
    auto* px = pixels.row(y).data() + static_cast<std::size_t>(x_begin) * pixel_bytes;
    for (const auto offset : offsets) {
      if (format.bit_depth == BitDepth::UInt8) {
        const auto grained = apply_grain(RgbColor{px[0], px[1], px[2]}, offset);
        px[0] = grained.red;
        px[1] = grained.green;
        px[2] = grained.blue;
      } else {
        auto value = load_pixel(format, px);
        const auto grained = apply_grain_deep({value[0], value[1], value[2]}, offset, domain);
        value[0] = grained[0];
        value[1] = grained[1];
        value[2] = grained[2];
        store_pixel(format, px, value);
      }
      px += pixel_bytes;
    }
  };
  if (apply_row_spans_in_parallel(pixels, selection, progress, apply_span)) {
    return;
  }
  for_each_selected_row_span(pixels, bounds, selection, progress, apply_span);
}

// An adjustment that reads the picture around a pixel, on every selected one. `read_row(x, y,
// out)` gives what the picture says along a row, `deep(color, at)` the 16 and 32-bit transfer.
template <typename Transfer, typename ReadRow, typename Deep>
static void apply_picture_adjustment_hard(PixelBuffer& pixels, Rect bounds, const QRegion& selection,
                                          const Transfer& transfer, const ReadRow& read_row, const Deep& deep,
                                          const FilterProgress* progress) {
  const auto format = pixels.format();
  const auto pixel_bytes = bytes_per_pixel(format);
  const auto apply_span = [&](std::int32_t y, std::int32_t x_begin, std::int32_t x_end) {
    std::vector<LightMaskAt> values(static_cast<std::size_t>(x_end - x_begin));
    read_row(x_begin + 0.5, y + 0.5, values);
    auto* px = pixels.row(y).data() + static_cast<std::size_t>(x_begin) * pixel_bytes;
    for (const auto& at : values) {
      if (format.bit_depth == BitDepth::UInt8) {
        const auto adjusted = transfer.apply(RgbColor{px[0], px[1], px[2]}, at);
        px[0] = adjusted.red;
        px[1] = adjusted.green;
        px[2] = adjusted.blue;
      } else {
        auto value = load_pixel(format, px);
        const auto adjusted = deep(DeepChannels{value[0], value[1], value[2]}, at);
        value[0] = adjusted[0];
        value[1] = adjusted[1];
        value[2] = adjusted[2];
        store_pixel(format, px, value);
      }
      px += pixel_bytes;
    }
  };
  if (apply_row_spans_in_parallel(pixels, selection, progress, apply_span)) {
    return;
  }
  for_each_selected_row_span(pixels, bounds, selection, progress, apply_span);
}

// Brightness/Contrast's Light version. The layer's own pixels are the picture its sliders read,
// all of them, whatever is selected.
static void apply_light_to_pixels_hard(PixelBuffer& pixels, Rect bounds, const QRegion& selection,
                                       const LightAdjustment& light, const FilterProgress* progress) {
  if (pixels.format().bit_depth == BitDepth::Float32) {
    return;  // the dialog does not offer Light there
  }
  const auto picture = light_reads_picture(light) ? light_picture_from_pixels(pixels) : nullptr;
  const LightTransfer transfer(light, picture.get());
  apply_picture_adjustment_hard(
      pixels, bounds, selection, transfer,
      [&](double x, double y, std::span<LightMaskAt> out) {
        if (picture != nullptr && transfer.uses_mask()) {
          picture->mask_row(x, 1.0, y, out);
        }
      },
      [&](DeepChannels color, LightMaskAt at) { return transfer.apply_deep(color, at); }, progress);
}

// Clarity the same way; the blur's size goes by the document, as on an adjustment layer.
static void apply_clarity_to_pixels_hard(PixelBuffer& pixels, Rect bounds, const QRegion& selection,
                                         const ClarityAdjustment& clarity, const GrainCanvas& canvas,
                                         const FilterProgress* progress) {
  const auto picture = light_picture_from_pixels(pixels, std::max(canvas.width, canvas.height));
  const ClarityTransfer transfer(clarity);
  const auto domain = deep_domain_for(pixels.format().bit_depth);
  apply_picture_adjustment_hard(
      pixels, bounds, selection, transfer,
      [&](double x, double y, std::span<LightMaskAt> out) { picture->surround_row(x, 1.0, y, out); },
      [&](DeepChannels color, LightMaskAt at) { return transfer.apply_deep(color, at, domain); }, progress);
}

static void apply_adjustment_settings_to_pixels_hard(PixelBuffer& pixels, Rect bounds, const QRegion& selection,
                                                    const AdjustmentSettings& adjustment, const GrainCanvas& canvas,
                                                    const FilterProgress* progress) {
  // The same per-pixel functions the compositor runs for an adjustment layer of this kind,
  // so the destructive command matches the layer exactly (Color Balance's pattern).
  if (adjustment.kind == AdjustmentKind::Grain) {
    apply_grain_to_pixels_hard(pixels, bounds, selection, adjustment.grain, canvas, progress);
    return;
  }
  if (adjustment_is_light(adjustment)) {
    apply_light_to_pixels_hard(pixels, bounds, selection, *adjustment.brightness_contrast.light, progress);
    return;
  }
  if (adjustment.kind == AdjustmentKind::Clarity) {
    apply_clarity_to_pixels_hard(pixels, bounds, selection, adjustment.clarity, canvas, progress);
    return;
  }
  if (pixels.format().bit_depth != BitDepth::UInt8) {
    apply_adjustment_to_deep_pixels(pixels, bounds, selection, adjustment, progress);
    return;
  }
  const auto lut = build_adjustment_lut(adjustment);
  const auto pixel_bytes = bytes_per_pixel(pixels.format());
  const auto apply_span = [&](std::int32_t y, std::int32_t x_begin, std::int32_t x_end) {
    auto* px = pixels.row(y).data() + static_cast<std::size_t>(x_begin) * pixel_bytes;
    for (std::int32_t x = x_begin; x < x_end; ++x, px += pixel_bytes) {
      if (lut.has_value()) {
        px[0] = lut->red[px[0]];
        px[1] = lut->green[px[1]];
        px[2] = lut->blue[px[2]];
        continue;
      }
      const auto adjusted = apply_adjustment_to_color(RgbColor{px[0], px[1], px[2]}, adjustment);
      px[0] = adjusted.red;
      px[1] = adjusted.green;
      px[2] = adjusted.blue;
    }
  };
  if (apply_row_spans_in_parallel(pixels, selection, progress, apply_span)) {
    return;
  }
  for_each_selected_row_span(pixels, bounds, selection, progress, apply_span);
}

void apply_levels_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection, LevelsSettings settings,
                            const FilterProgress* progress) {
  apply_with_selection_coverage(pixels, bounds, selection,
                                [&] { apply_levels_to_pixels_hard(pixels, bounds, selection, settings, progress); });
}

void apply_curves_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection, CurvesSettings settings,
                            const FilterProgress* progress) {
  apply_with_selection_coverage(pixels, bounds, selection,
                                [&] { apply_curves_to_pixels_hard(pixels, bounds, selection, settings, progress); });
}

void apply_hue_saturation_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection, HueSaturationSettings settings,
                                    const FilterProgress* progress) {
  apply_with_selection_coverage(pixels, bounds, selection,
                                [&] { apply_hue_saturation_to_pixels_hard(pixels, bounds, selection, settings, progress); });
}

void apply_color_balance_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection, ColorBalanceSettings settings,
                                   const FilterProgress* progress) {
  apply_with_selection_coverage(pixels, bounds, selection,
                                [&] { apply_color_balance_to_pixels_hard(pixels, bounds, selection, settings, progress); });
}

void apply_adjustment_settings_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection,
                                         const AdjustmentSettings& settings, const GrainCanvas& canvas,
                                         const FilterProgress* progress) {
  apply_with_selection_coverage(pixels, bounds, selection, [&] {
    apply_adjustment_settings_to_pixels_hard(pixels, bounds, selection, settings, canvas, progress);
  });
}

void apply_camera_raw_filter_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection,
                                       const PhotoDevelopParams& params, const FilterProgress* progress) {
  const PhotoDeveloper developer(params);
  if (developer.is_identity()) {
    return;
  }
  apply_with_selection_coverage(pixels, bounds, selection, [&] {
    const auto apply_span = [&](std::int32_t y, std::int32_t x_begin, std::int32_t x_end) {
      developer.apply_row(pixels, y, x_begin, x_end);
    };
    if (apply_row_spans_in_parallel(pixels, selection.region, progress, apply_span)) {
      return;
    }
    for_each_selected_row_span(pixels, bounds, selection.region, progress, apply_span);
  });
}

}  // namespace patchy::ui
