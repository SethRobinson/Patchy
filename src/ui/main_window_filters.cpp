// MainWindow Filter-menu implementation, split out of main_window_adjustments.cpp:
// Smart Filter dialogs and stack editing, the Filter-menu apply flow, Liquify,
// and the visual filter gallery with its cancellable async pixel-preview
// machinery. Pure function moves; behavior must stay identical to the
// pre-split code.

#include "core/pixel_buffer.hpp"
#include "core/layer.hpp"
#include "filters/filter_registry.hpp"
#include "core/smart_filter.hpp"
#include "core/smart_filter_schema.hpp"
#include "core/smart_object.hpp"
#include "ui/hotkey_registry.hpp"
#include "ui/main_window.hpp"
#include "ui/vector_operations.hpp"
#include <QStatusBar>
#include "ui/canvas_widget.hpp"
#include "ui/main_window_shared.hpp"

#include "core/layer_metadata.hpp"
#include "core/rect_utils.hpp"
#include "core/palette.hpp"
#include "core/vector_shape.hpp"
#include "core/pixel_depth.hpp"
#include "filters/filter_engine.hpp"
#include "filters/smart_filter_recipe_mapping.hpp"
#include "filters/smart_filter_renderer.hpp"
#include "plugins/legacy_photoshop_adapter.hpp"
#include "psd/psd_filter_effects.hpp"
#include "psd/psd_smart_objects.hpp"
#include "ui/background_workers.hpp"
#include "ui/filter_dialog_memory.hpp"
#include "ui/filter_workflows.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/layer_list_widget.hpp"
#include "ui/liquify_dialog.hpp"
#include "ui/localization.hpp"
#include "ui/qt_geometry.hpp"
#include "ui/smart_filter_table_ui.hpp"
#include "ui/smart_filter_editing.hpp"
#include "ui/smart_object_render.hpp"
#include "ui/update_checker.hpp"
#include "ui/visual_filter_gallery_dialog.hpp"

#include <QColor>
#include <QCoreApplication>
#include <QFileInfo>
#include <QMessageBox>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QRect>
#include <QRegion>
#include <QScopeGuard>
#include <QString>
#include <QStringLiteral>
#include <QTimer>
#include <Qt>
#include <QtGlobal>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>


// Icon resources live in the static patchy_ui library; force registration before first use.
int qInitResources_icons();

namespace patchy::ui {

namespace {

// AsyncPixelPreviewState and its enqueue/close helpers moved to
// main_window_shared.hpp (the shape-appearance preview in
// main_window_vector.cpp uses them too).

// The direct adjustment dialogs (main_window_destructive_adjustments.cpp)
// predate cooperative cancellation: they coalesce requests and discard stale
// results, but let the current render finish.
// The gallery can generate several full-resolution looks in quick succession, so
// it also invalidates the running worker through FilterProgress. All fields other
// than `generation` are confined to the UI thread.
template <typename Request>
struct LatestCancellablePixelPreviewState {
  struct Work {
    std::uint64_t generation{0};
    Request request;
  };

  bool closed{false};
  bool in_flight{false};
  std::atomic<std::uint64_t> generation{0};
  std::optional<Work> pending;
  std::function<void(Work)> start;
};

template <typename Request>
void enqueue_latest_cancellable_pixel_preview(
    const std::shared_ptr<LatestCancellablePixelPreviewState<Request>>& state, Request request) {
  if (state == nullptr || state->closed || !state->start) {
    return;
  }
  const auto generation = state->generation.fetch_add(1, std::memory_order_acq_rel) + 1;
  typename LatestCancellablePixelPreviewState<Request>::Work work{generation, std::move(request)};
  if (state->in_flight) {
    state->pending = std::move(work);
    return;
  }
  state->start(std::move(work));
}

template <typename Request>
void cancel_latest_cancellable_pixel_preview(
    const std::shared_ptr<LatestCancellablePixelPreviewState<Request>>& state) {
  if (state == nullptr || state->closed) {
    return;
  }
  state->generation.fetch_add(1, std::memory_order_acq_rel);
  state->pending.reset();
}

template <typename Request>
void close_latest_cancellable_pixel_preview(
    const std::shared_ptr<LatestCancellablePixelPreviewState<Request>>& state) {
  if (state == nullptr) {
    return;
  }
  state->closed = true;
  state->generation.fetch_add(1, std::memory_order_acq_rel);
  state->pending.reset();
  state->start = {};
}

void snap_filter_result_to_palette(PixelBuffer& pixels, Rect bounds, const QRegion& selection,
                                   const PaletteSnapContext* palette_snap) {
  if (palette_snap == nullptr || palette_snap->lut == nullptr || palette_snap->lut->empty() || pixels.empty() ||
      pixels.format().bit_depth != BitDepth::UInt8 || pixels.format().channels < 3) {
    return;
  }
  const auto channels = pixels.format().channels;
  const auto snap_local_rect = [&](QRect local) {
    local = local.intersected(QRect(0, 0, pixels.width(), pixels.height()));
    for (int y = local.top(); y <= local.bottom(); ++y) {
      for (int x = local.left(); x <= local.right(); ++x) {
        snap_pixel_to_palette(pixels.pixel(x, y), channels, *palette_snap);
      }
    }
  };
  if (selection.isEmpty()) {
    snap_local_rect(QRect(0, 0, pixels.width(), pixels.height()));
    return;
  }
  const auto selected = selection.intersected(QRegion(to_qrect(bounds)));
  for (const auto& rect : selected) {
    snap_local_rect(rect.translated(-bounds.x, -bounds.y));
  }
}

double smart_filter_radius_from_invocation(const FilterInvocation& invocation,
                                           double fallback) {
  const auto found = invocation.parameters.find("radius");
  if (found == invocation.parameters.end()) {
    return fallback;
  }
  if (const auto* value = std::get_if<double>(&found->second); value != nullptr) {
    return std::clamp(*value, 0.1, 1000.0);
  }
  if (const auto* value = std::get_if<std::int64_t>(&found->second);
      value != nullptr) {
    return std::clamp(static_cast<double>(*value), 0.1, 1000.0);
  }
  return fallback;
}

double smart_filter_number_from_invocation(const FilterInvocation& invocation,
                                           std::string_view key,
                                           double fallback) {
  const auto found = invocation.parameters.find(key);
  if (found == invocation.parameters.end()) {
    return fallback;
  }
  if (const auto* value = std::get_if<double>(&found->second);
      value != nullptr && std::isfinite(*value)) {
    return *value;
  }
  if (const auto* value = std::get_if<std::int64_t>(&found->second);
      value != nullptr) {
    return static_cast<double>(*value);
  }
  return fallback;
}

std::string smart_filter_option_from_invocation(
    const FilterInvocation& invocation, std::string_view key,
    std::string_view fallback) {
  const auto found = invocation.parameters.find(key);
  if (found == invocation.parameters.end()) {
    return std::string(fallback);
  }
  const auto* value = std::get_if<std::string>(&found->second);
  return value != nullptr ? *value : std::string(fallback);
}

bool smart_filter_boolean_from_invocation(const FilterInvocation& invocation,
                                          std::string_view key,
                                          bool fallback) {
  const auto found = invocation.parameters.find(key);
  if (found == invocation.parameters.end()) {
    return fallback;
  }
  const auto* value = std::get_if<bool>(&found->second);
  return value != nullptr ? *value : fallback;
}

std::int32_t smart_filter_integer_from_invocation(
    const FilterInvocation& invocation, std::string_view key,
    std::int32_t fallback, std::int32_t minimum, std::int32_t maximum) {
  const auto found = invocation.parameters.find(std::string(key));
  if (found == invocation.parameters.end()) {
    return fallback;
  }
  const auto* value = std::get_if<std::int64_t>(&found->second);
  return value == nullptr
             ? fallback
             : static_cast<std::int32_t>(std::clamp(
                   *value, static_cast<std::int64_t>(minimum),
                   static_cast<std::int64_t>(maximum)));
}

// Table-described filters (core/smart_filter_schema.hpp): each field is one
// invocation parameter, an integer, an option key, or a boolean. Hidden fields
// (stored seeds) never reach the dialog and keep their stored value.
void put_schema_invocation_parameters(FilterInvocation& invocation,
                                      const SmartFilterSchema& schema,
                                      const SchemaSmartFilter& settings) {
  for (std::size_t index = 0; index < schema.fields.size(); ++index) {
    const auto& field = schema.fields[index];
    if (field.hidden || index >= settings.values.size()) {
      continue;
    }
    const auto value = settings.values[index];
    switch (field.type) {
      case SmartFilterFieldType::Integer:
        invocation.parameters[field.parameter_key] = static_cast<std::int64_t>(value);
        break;
      case SmartFilterFieldType::PointList:
        break;
      case SmartFilterFieldType::Boolean:
        invocation.parameters[field.parameter_key] = value != 0;
        break;
      case SmartFilterFieldType::Enum:
        if (value >= 0 && static_cast<std::size_t>(value) < field.options.size()) {
          invocation.parameters[field.parameter_key] =
              std::string(field.options[static_cast<std::size_t>(value)].parameter_value);
        }
        break;
    }
  }
}

SchemaSmartFilter schema_settings_from_invocation(const FilterInvocation& invocation,
                                                  const SmartFilterSchema& schema,
                                                  SchemaSmartFilter settings) {
  if (settings.values.size() != schema.fields.size()) {
    settings = default_schema_settings(schema);
  }
  for (std::size_t index = 0; index < schema.fields.size(); ++index) {
    const auto& field = schema.fields[index];
    if (field.hidden) {
      continue;
    }
    auto& value = settings.values[index];
    switch (field.type) {
      case SmartFilterFieldType::Integer:
        value = smart_filter_integer_from_invocation(invocation, field.parameter_key, value,
                                                     field.minimum, field.maximum);
        break;
      case SmartFilterFieldType::PointList:
        break;
      case SmartFilterFieldType::Boolean:
        value = smart_filter_boolean_from_invocation(invocation, field.parameter_key, value != 0)
                    ? 1
                    : 0;
        break;
      case SmartFilterFieldType::Enum: {
        const auto option = smart_filter_option_from_invocation(invocation, field.parameter_key, {});
        for (std::size_t option_index = 0; option_index < field.options.size(); ++option_index) {
          if (option == field.options[option_index].parameter_value) {
            value = static_cast<std::int32_t>(option_index);
          }
        }
        break;
      }
    }
  }
  return settings;
}

FilterDialogSpec schema_dialog_spec(const SmartFilterSchema& schema) {
  FilterDialogSpec spec;
  spec.identifier = QString::fromLatin1(schema.invocation_id);
  spec.display_name = translate_data_text(schema.display_name);
  for (const auto& field : schema.fields) {
    if (field.hidden) {
      continue;
    }
    FilterControlSpec control;
    control.label = translate_data_text(field.label);
    // "filter" + the camel-cased parameter key, like the hand-written specs
    // ("cell_size" -> "filterCellSize").
    control.object_name = QStringLiteral("filter");
    for (const auto& word : QString::fromLatin1(field.parameter_key).split(QLatin1Char('_'))) {
      control.object_name += word.left(1).toUpper() + word.mid(1);
    }
    control.parameter_key = field.parameter_key;
    switch (field.type) {
      case SmartFilterFieldType::Integer:
        control.kind = FilterParameterKind::Integer;
        control.minimum = field.slider_minimum;
        control.maximum = field.slider_maximum;
        control.value = field.default_value;
        control.default_value = static_cast<std::int64_t>(field.default_value);
        control.typed_minimum = static_cast<double>(field.minimum);
        control.typed_maximum = static_cast<double>(field.maximum);
        control.step = 1.0;
        if (field.suffix != nullptr) {
          control.suffix = translate_data_text(field.suffix);
        }
        if (field.angle) {
          control.presentation = FilterParameterPresentation::Angle;
        }
        break;
      case SmartFilterFieldType::PointList:
        break;
      case SmartFilterFieldType::Boolean:
        control.kind = FilterParameterKind::Boolean;
        control.default_value = field.default_value != 0;
        break;
      case SmartFilterFieldType::Enum:
        control.kind = FilterParameterKind::Option;
        control.default_value =
            std::string(field.options[static_cast<std::size_t>(field.default_value)].parameter_value);
        for (const auto& option : field.options) {
          control.options.push_back({option.parameter_value, option.label});
        }
        break;
    }
    spec.controls.push_back(std::move(control));
  }
  return spec;
}

FilterInvocation editable_smart_filter_invocation(SmartFilterKind kind) {
  if (const auto *table = smart_filter_table_spec(kind); table != nullptr) {
    return table_smart_filter_invocation(*table,
                                         default_table_smart_filter(*table));
  }
  FilterInvocation invocation;
  invocation.schema_version = 1U;
  if (const auto* schema = find_smart_filter_schema(kind); schema != nullptr) {
    invocation.filter_id = schema->invocation_id;
    put_schema_invocation_parameters(invocation, *schema, default_schema_settings(*schema));
    return invocation;
  }
  if (kind == SmartFilterKind::SmartSharpen) {
    invocation.filter_id = "patchy.smart_filters.smart_sharpen";
    invocation.parameters["amount"] = 100.0;
    invocation.parameters["radius"] = 1.0;
    return invocation;
  }
  if (parameterless_smart_filter_native(kind) != nullptr) {
    // No parameters: the dialog shows only its Blending section.
    invocation.filter_id =
        kind == SmartFilterKind::Blur       ? "patchy.smart_filters.blur"
        : kind == SmartFilterKind::BlurMore ? "patchy.smart_filters.blur_more"
        : kind == SmartFilterKind::Sharpen  ? "patchy.smart_filters.sharpen"
        : kind == SmartFilterKind::Invert   ? "patchy.smart_filters.invert"
        : kind == SmartFilterKind::Average  ? "patchy.smart_filters.average"
        : kind == SmartFilterKind::SharpenEdges ? "patchy.smart_filters.sharpen_edges"
                                            : "patchy.smart_filters.sharpen_more";
    return invocation;
  }
  if (kind == SmartFilterKind::SurfaceBlur) {
    invocation.filter_id = "patchy.smart_filters.surface_blur";
    invocation.parameters["radius"] = 5.0;
    invocation.parameters["threshold"] = std::int64_t{15};
  } else if (kind == SmartFilterKind::DustAndScratches) {
    invocation.filter_id = "patchy.smart_filters.dust_and_scratches";
    invocation.parameters["radius"] = std::int64_t{1};
    invocation.parameters["threshold"] = std::int64_t{0};
  } else if (kind == SmartFilterKind::Median) {
    invocation.filter_id = "patchy.smart_filters.median";
    invocation.parameters["radius"] = 1.0;
  } else if (kind == SmartFilterKind::HighPass) {
    invocation.filter_id = "patchy.smart_filters.high_pass";
    invocation.parameters["radius"] = 10.0;
  } else if (kind == SmartFilterKind::UnsharpMask) {
    invocation.filter_id = "patchy.smart_filters.unsharp_mask";
    invocation.parameters["amount"] = std::int64_t{150};
    invocation.parameters["radius"] = 2.0;
    invocation.parameters["threshold"] = std::int64_t{8};
  } else if (kind == SmartFilterKind::MotionBlur) {
    invocation.filter_id = "patchy.smart_filters.motion_blur";
    invocation.parameters["angle"] = std::int64_t{0};
    invocation.parameters["distance"] = std::int64_t{12};
  } else if (kind == SmartFilterKind::PlasticWrap) {
    invocation.filter_id = "patchy.smart_filters.plastic_wrap";
    invocation.parameters["highlight_strength"] = std::int64_t{9};
    invocation.parameters["detail"] = std::int64_t{7};
    invocation.parameters["smoothness"] = std::int64_t{5};
  } else if (kind == SmartFilterKind::Mosaic) {
    invocation.filter_id = "patchy.smart_filters.mosaic";
    invocation.parameters["cell_size"] = std::int64_t{8};
  } else if (kind == SmartFilterKind::Emboss) {
    invocation.filter_id = "patchy.smart_filters.emboss";
    invocation.parameters["angle"] = std::int64_t{135};
    invocation.parameters["height"] = std::int64_t{2};
    invocation.parameters["amount"] = std::int64_t{100};
  } else if (kind == SmartFilterKind::BoxBlur) {
    invocation.filter_id = "patchy.smart_filters.box_blur";
    invocation.parameters["radius"] = 1.0;
  } else if (kind == SmartFilterKind::RadialBlur) {
    invocation.filter_id = "patchy.smart_filters.radial_blur";
    invocation.parameters["amount"] = std::int64_t{10};
    invocation.parameters["quality"] = std::string("good");
  } else if (kind == SmartFilterKind::AddNoise) {
    invocation.filter_id = "patchy.smart_filters.add_noise";
    invocation.parameters["amount"] = 12.5;
    invocation.parameters["distribution"] = std::string("uniform");
    invocation.parameters["monochromatic"] = false;
    invocation.parameters["seed"] = std::int64_t{1};
  } else {
    invocation.filter_id = "patchy.smart_filters.gaussian_blur";
    invocation.parameters["radius"] = 2.0;
  }
  return invocation;
}

FilterDialogSpec editable_smart_filter_dialog_spec(SmartFilterKind kind) {
  if (const auto *table = smart_filter_table_spec(kind); table != nullptr) {
    return table_smart_filter_dialog_spec(*table);
  }
  if (const auto* schema = find_smart_filter_schema(kind); schema != nullptr) {
    return schema_dialog_spec(*schema);
  }
  const auto high_pass = kind == SmartFilterKind::HighPass;
  const auto median = kind == SmartFilterKind::Median;
  const auto dust = kind == SmartFilterKind::DustAndScratches;
  const auto surface = kind == SmartFilterKind::SurfaceBlur;
  const auto unsharp = kind == SmartFilterKind::UnsharpMask;
  const auto motion = kind == SmartFilterKind::MotionBlur;
  const auto plastic = kind == SmartFilterKind::PlasticWrap;
  const auto mosaic = kind == SmartFilterKind::Mosaic;
  const auto emboss = kind == SmartFilterKind::Emboss;
  const auto box = kind == SmartFilterKind::BoxBlur;
  const auto radial = kind == SmartFilterKind::RadialBlur;
  const auto noise = kind == SmartFilterKind::AddNoise;
  FilterDialogSpec spec;
  spec.identifier =
      QString::fromStdString(editable_smart_filter_invocation(kind).filter_id);
  if (parameterless_smart_filter_native(kind) != nullptr) {
    spec.display_name = parameterless_smart_filter_display_name(kind);
    return spec;
  }
  if (kind == SmartFilterKind::SmartSharpen) {
    // Legacy Gaussian Smart Sharpen: Amount and Radius only; the other
    // Photoshop options would leave the modeled case.
    spec.display_name = QObject::tr("Smart Sharpen");
    FilterControlSpec amount;
    amount.label = QObject::tr("Amount");
    amount.object_name = QStringLiteral("filterAmount");
    amount.minimum = 1;
    amount.maximum = 500;
    amount.value = 100;
    amount.suffix = QObject::tr("%");
    amount.parameter_key = "amount";
    amount.kind = FilterParameterKind::Double;
    amount.default_value = 100.0;
    amount.typed_minimum = 1.0;
    amount.typed_maximum = 500.0;
    amount.step = 1.0;
    spec.controls.push_back(std::move(amount));
    FilterControlSpec radius;
    radius.label = QObject::tr("Radius");
    radius.object_name = QStringLiteral("filterRadius");
    radius.minimum = 0;
    radius.maximum = 64;
    radius.value = 1;
    radius.suffix = QObject::tr(" px");
    radius.parameter_key = "radius";
    radius.kind = FilterParameterKind::Double;
    radius.default_value = 1.0;
    radius.typed_minimum = 0.1;
    radius.typed_maximum = 64.0;
    radius.step = 0.1;
    spec.controls.push_back(std::move(radius));
    return spec;
  }
  spec.display_name =
      radial   ? QObject::tr("Radial Blur")
      : noise    ? QObject::tr("Add Noise")
      : box      ? QObject::tr("Box Blur")
      : emboss   ? QObject::tr("Emboss")
      : mosaic   ? QObject::tr("Mosaic")
      : plastic  ? QObject::tr("Plastic Wrap")
      : unsharp  ? QObject::tr("Unsharp Mask")
      : motion ? QObject::tr("Motion Blur")
      : surface
          ? QObject::tr("Surface Blur")
          : (dust ? QObject::tr("Dust & Scratches")
                  : (median ? QObject::tr("Median")
                            : (high_pass ? QObject::tr("High Pass")
                                         : QObject::tr("Gaussian Blur"))));
  if (radial) {
    FilterControlSpec amount;
    amount.label = QObject::tr("Amount");
    amount.object_name = QStringLiteral("filterAmount");
    amount.minimum = 1;
    amount.maximum = 100;
    amount.value = 10;
    amount.parameter_key = "amount";
    amount.kind = FilterParameterKind::Integer;
    amount.default_value = std::int64_t{10};
    amount.typed_minimum = 1.0;
    amount.typed_maximum = 100.0;
    amount.step = 1.0;
    spec.controls.push_back(std::move(amount));
    FilterControlSpec quality;
    quality.label = QObject::tr("Quality");
    quality.object_name = QStringLiteral("filterQuality");
    quality.parameter_key = "quality";
    quality.kind = FilterParameterKind::Option;
    quality.default_value = std::string("good");
    quality.options = {{"draft", "Draft"}, {"good", "Good"}, {"best", "Best"}};
    spec.controls.push_back(std::move(quality));
    return spec;
  }
  if (noise) {
    FilterControlSpec amount;
    amount.label = QObject::tr("Amount");
    amount.object_name = QStringLiteral("filterAmount");
    amount.minimum = 1;
    amount.maximum = 100;
    amount.value = 12;
    amount.suffix = QObject::tr(" %");
    amount.parameter_key = "amount";
    amount.kind = FilterParameterKind::Double;
    amount.default_value = 12.5;
    amount.typed_minimum = 0.1;
    amount.typed_maximum = 400.0;
    amount.step = 0.1;
    spec.controls.push_back(std::move(amount));
    FilterControlSpec distribution;
    distribution.label = QObject::tr("Distribution");
    distribution.object_name = QStringLiteral("filterDistribution");
    distribution.parameter_key = "distribution";
    distribution.kind = FilterParameterKind::Option;
    distribution.default_value = std::string("uniform");
    distribution.options = {{"uniform", "Uniform"}, {"gaussian", "Gaussian"}};
    spec.controls.push_back(std::move(distribution));
    FilterControlSpec monochromatic;
    monochromatic.label = QObject::tr("Monochromatic");
    monochromatic.object_name = QStringLiteral("filterMonochromatic");
    monochromatic.parameter_key = "monochromatic";
    monochromatic.kind = FilterParameterKind::Boolean;
    monochromatic.default_value = false;
    spec.controls.push_back(std::move(monochromatic));
    return spec;
  }
  if (mosaic) {
    FilterControlSpec cell;
    cell.label = QObject::tr("Cell Size");
    cell.object_name = QStringLiteral("filterCellSize");
    cell.minimum = 2;
    cell.maximum = 64;
    cell.value = 8;
    cell.suffix = QObject::tr(" px");
    cell.parameter_key = "cell_size";
    cell.kind = FilterParameterKind::Integer;
    cell.default_value = std::int64_t{8};
    cell.typed_minimum = 2.0;
    cell.typed_maximum = 200.0;
    cell.step = 1.0;
    spec.controls.push_back(std::move(cell));
    return spec;
  }
  if (box) {
    FilterControlSpec radius_control;
    radius_control.label = QObject::tr("Radius");
    radius_control.object_name = QStringLiteral("filterRadius");
    radius_control.minimum = 1;
    radius_control.maximum = 100;
    radius_control.value = 1;
    radius_control.suffix = QObject::tr(" px");
    radius_control.parameter_key = "radius";
    radius_control.kind = FilterParameterKind::Double;
    radius_control.default_value = 1.0;
    radius_control.typed_minimum = 1.0;
    radius_control.typed_maximum = 2000.0;
    // Native descriptors retain fractional radius values; the renderer
    // floors them like Median.
    radius_control.step = 0.01;
    spec.controls.push_back(std::move(radius_control));
    return spec;
  }
  if (emboss) {
    FilterControlSpec angle;
    angle.label = QObject::tr("Angle");
    angle.object_name = QStringLiteral("filterAngle");
    angle.minimum = -180;
    angle.maximum = 180;
    angle.value = 135;
    angle.suffix = QObject::tr(" degrees");
    angle.parameter_key = "angle";
    angle.kind = FilterParameterKind::Integer;
    angle.default_value = std::int64_t{135};
    angle.typed_minimum = -360.0;
    angle.typed_maximum = 360.0;
    angle.step = 1.0;
    angle.presentation = FilterParameterPresentation::Angle;
    spec.controls.push_back(std::move(angle));

    FilterControlSpec height;
    height.label = QObject::tr("Height");
    height.object_name = QStringLiteral("filterHeight");
    height.minimum = 1;
    height.maximum = 24;
    height.value = 2;
    height.suffix = QObject::tr(" px");
    height.parameter_key = "height";
    height.kind = FilterParameterKind::Integer;
    height.default_value = std::int64_t{2};
    height.typed_minimum = 1.0;
    height.typed_maximum = 100.0;
    height.step = 1.0;
    spec.controls.push_back(std::move(height));

    FilterControlSpec amount;
    amount.label = QObject::tr("Amount");
    amount.object_name = QStringLiteral("filterDepth");
    amount.minimum = 1;
    amount.maximum = 300;
    amount.value = 100;
    amount.suffix = QObject::tr("%");
    amount.parameter_key = "amount";
    amount.kind = FilterParameterKind::Integer;
    amount.default_value = std::int64_t{100};
    amount.typed_minimum = 1.0;
    amount.typed_maximum = 500.0;
    amount.step = 1.0;
    spec.controls.push_back(std::move(amount));
    return spec;
  }
  if (plastic) {
    FilterControlSpec highlight;
    highlight.label = QObject::tr("Highlight Strength");
    highlight.object_name = QStringLiteral("filterHighlightStrength");
    highlight.minimum = 0;
    highlight.maximum = 20;
    highlight.value = 9;
    highlight.parameter_key = "highlight_strength";
    highlight.kind = FilterParameterKind::Integer;
    highlight.default_value = std::int64_t{9};
    highlight.typed_minimum = 0.0;
    highlight.typed_maximum = 20.0;
    highlight.step = 1.0;
    spec.controls.push_back(std::move(highlight));

    FilterControlSpec detail_control;
    detail_control.label = QObject::tr("Detail");
    detail_control.object_name = QStringLiteral("filterDetail");
    detail_control.minimum = 1;
    detail_control.maximum = 15;
    detail_control.value = 7;
    detail_control.parameter_key = "detail";
    detail_control.kind = FilterParameterKind::Integer;
    detail_control.default_value = std::int64_t{7};
    detail_control.typed_minimum = 1.0;
    detail_control.typed_maximum = 15.0;
    detail_control.step = 1.0;
    spec.controls.push_back(std::move(detail_control));

    FilterControlSpec smoothness_control;
    smoothness_control.label = QObject::tr("Smoothness");
    smoothness_control.object_name = QStringLiteral("filterSmoothness");
    smoothness_control.minimum = 1;
    smoothness_control.maximum = 15;
    smoothness_control.value = 5;
    smoothness_control.parameter_key = "smoothness";
    smoothness_control.kind = FilterParameterKind::Integer;
    smoothness_control.default_value = std::int64_t{5};
    smoothness_control.typed_minimum = 1.0;
    smoothness_control.typed_maximum = 15.0;
    smoothness_control.step = 1.0;
    spec.controls.push_back(std::move(smoothness_control));
    return spec;
  }
  if (unsharp) {
    FilterControlSpec amount;
    amount.label = QObject::tr("Amount");
    amount.object_name = QStringLiteral("filterAmount");
    amount.minimum = 1;
    amount.maximum = 500;
    amount.value = 150;
    amount.suffix = QObject::tr("%");
    amount.parameter_key = "amount";
    amount.kind = FilterParameterKind::Integer;
    amount.default_value = std::int64_t{150};
    amount.typed_minimum = 1.0;
    amount.typed_maximum = 500.0;
    amount.step = 1.0;
    spec.controls.push_back(std::move(amount));
  }
  if (motion) {
    FilterControlSpec angle;
    angle.label = QObject::tr("Angle");
    angle.object_name = QStringLiteral("filterAngle");
    angle.minimum = -180;
    angle.maximum = 180;
    angle.value = 0;
    angle.suffix = QObject::tr(" degrees");
    angle.parameter_key = "angle";
    angle.kind = FilterParameterKind::Integer;
    angle.default_value = std::int64_t{0};
    angle.typed_minimum = -360.0;
    angle.typed_maximum = 360.0;
    angle.step = 1.0;
    angle.presentation = FilterParameterPresentation::Angle;
    spec.controls.push_back(std::move(angle));

    FilterControlSpec distance;
    distance.label = QObject::tr("Distance");
    distance.object_name = QStringLiteral("filterDistance");
    distance.minimum = 1;
    distance.maximum = 64;
    distance.value = 12;
    distance.suffix = QObject::tr(" px");
    distance.parameter_key = "distance";
    distance.kind = FilterParameterKind::Integer;
    distance.default_value = std::int64_t{12};
    distance.typed_minimum = 1.0;
    distance.typed_maximum = 2000.0;
    distance.step = 1.0;
    spec.controls.push_back(std::move(distance));
    return spec;
  }

  FilterControlSpec radius;
  radius.label = QObject::tr("Radius");
  radius.object_name = QStringLiteral("filterRadius");
  radius.minimum = dust || median || surface ? 1 : 0;
  // Gaussian Blur, High Pass and Unsharp Mask sliders cover 0.1..100 px like
  // the destructive catalog; the spin box takes Photoshop's full 1000 px.
  radius.maximum = dust || median ? 500 : (surface ? 25 : 100);
  radius.value = surface ? 5 : (dust || median ? 1 : (high_pass ? 10 : 2));
  radius.suffix = QObject::tr(" px");
  radius.parameter_key = "radius";
  radius.kind = dust ? FilterParameterKind::Integer
                     : FilterParameterKind::Double;
  radius.default_value = dust
                             ? FilterParameterValue{std::int64_t{1}}
                             : FilterParameterValue{
                                   surface ? 5.0
                                           : (median ? 1.0 : (high_pass ? 10.0 : 2.0))};
  radius.typed_minimum = dust || median || surface ? 1.0 : 0.1;
  radius.typed_maximum =
      surface ? 100.0
              : (dust || median ? 500.0 : 1000.0);
  // Native descriptors retain fractional radius values. Gaussian Blur changes
  // at hundredths; Median currently floors for rendering but must not round a
  // value merely because the dialog was opened and accepted.
  radius.step = dust ? 1.0 : 0.01;
  spec.controls.push_back(std::move(radius));
  if (dust || surface || unsharp) {
    FilterControlSpec threshold;
    threshold.label = QObject::tr("Threshold");
    threshold.object_name = QStringLiteral("filterThreshold");
    threshold.minimum = surface ? 2 : 0;
    threshold.maximum = 255;
    threshold.value = surface ? 15 : (unsharp ? 8 : 0);
    threshold.parameter_key = "threshold";
    threshold.kind = FilterParameterKind::Integer;
    threshold.default_value =
        surface ? FilterParameterValue{std::int64_t{15}}
                : (unsharp ? FilterParameterValue{std::int64_t{8}}
                           : FilterParameterValue{std::int64_t{0}});
    threshold.typed_minimum = surface ? 2.0 : 0.0;
    threshold.typed_maximum = 255.0;
    threshold.step = 1.0;
    spec.controls.push_back(std::move(threshold));
  }
  return spec;
}

SmartFilterStack smart_filter_stack_with_invocation(
    SmartFilterStack stack, std::size_t index,
    const FilterInvocation& invocation) {
  auto& entry = stack.entries.at(index);
  if (const auto* schema = find_smart_filter_schema(entry.kind); schema != nullptr) {
    const auto* current = std::get_if<SchemaSmartFilter>(&entry.parameters);
    if (current == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    entry.parameters = schema_settings_from_invocation(invocation, *schema, *current);
    return stack;
  }
  if (parameterless_smart_filter_native(entry.kind) != nullptr) {
    return stack;
  }
  if (auto *sharpen = std::get_if<SmartSharpenSmartFilter>(&entry.parameters);
      entry.kind == SmartFilterKind::SmartSharpen && sharpen != nullptr) {
    sharpen->amount_percent = std::clamp(
        smart_filter_number_from_invocation(invocation, "amount",
                                            sharpen->amount_percent),
        1.0, 500.0);
    sharpen->radius_pixels = std::clamp(
        smart_filter_radius_from_invocation(invocation, sharpen->radius_pixels),
        0.1, 64.0);
    return stack;
  }
  const auto radius = smart_filter_radius_from_invocation(invocation, 1.0);
  if (entry.kind == SmartFilterKind::GaussianBlur) {
    auto* gaussian =
        std::get_if<GaussianBlurSmartFilter>(&entry.parameters);
    if (gaussian == nullptr) {
      throw std::invalid_argument("Smart Filter radius is unavailable");
    }
    gaussian->radius_pixels = std::clamp(radius, 0.1, 1000.0);
  } else if (entry.kind == SmartFilterKind::HighPass) {
    auto* high_pass = std::get_if<HighPassSmartFilter>(&entry.parameters);
    if (high_pass == nullptr) {
      throw std::invalid_argument("Smart Filter radius is unavailable");
    }
    high_pass->radius_pixels = std::clamp(radius, 0.1, 1000.0);
  } else if (entry.kind == SmartFilterKind::Median) {
    auto* median = std::get_if<MedianSmartFilter>(&entry.parameters);
    if (median == nullptr) {
      throw std::invalid_argument("Smart Filter radius is unavailable");
    }
    median->radius_pixels = std::clamp(radius, 1.0, 500.0);
  } else if (entry.kind == SmartFilterKind::DustAndScratches) {
    auto* dust =
        std::get_if<DustAndScratchesSmartFilter>(&entry.parameters);
    if (dust == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    dust->radius_pixels = smart_filter_integer_from_invocation(
        invocation, "radius", dust->radius_pixels, 1, 500);
    dust->threshold = smart_filter_integer_from_invocation(
        invocation, "threshold", dust->threshold, 0, 255);
  } else if (entry.kind == SmartFilterKind::SurfaceBlur) {
    auto* surface = std::get_if<SurfaceBlurSmartFilter>(&entry.parameters);
    if (surface == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    surface->radius_pixels = std::clamp(radius, 1.0, 100.0);
    surface->threshold = smart_filter_integer_from_invocation(
        invocation, "threshold", surface->threshold, 2, 255);
  } else if (entry.kind == SmartFilterKind::UnsharpMask) {
    auto *unsharp = std::get_if<UnsharpMaskSmartFilter>(&entry.parameters);
    if (unsharp == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    unsharp->amount_percent = smart_filter_integer_from_invocation(
        invocation, "amount",
        static_cast<std::int32_t>(unsharp->amount_percent), 1, 500);
    unsharp->radius_pixels = std::clamp(radius, 0.1, 1000.0);
    unsharp->threshold = smart_filter_integer_from_invocation(
        invocation, "threshold", unsharp->threshold, 0, 255);
  } else if (entry.kind == SmartFilterKind::MotionBlur) {
    auto *motion = std::get_if<MotionBlurSmartFilter>(&entry.parameters);
    if (motion == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    motion->angle_degrees = smart_filter_integer_from_invocation(
        invocation, "angle", motion->angle_degrees, -360, 360);
    motion->distance_pixels = smart_filter_integer_from_invocation(
        invocation, "distance", motion->distance_pixels, 1, 2000);
  } else if (smart_filter_dialog_kind(entry) == SmartFilterKind::PlasticWrap) {
    // A Plastic Wrap entry, or a Filter Gallery entry holding one Plastic Wrap.
    auto *plastic = editable_plastic_wrap(entry);
    if (plastic == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    plastic->highlight_strength = smart_filter_integer_from_invocation(
        invocation, "highlight_strength", plastic->highlight_strength, 0,
        20);
    plastic->detail = smart_filter_integer_from_invocation(
        invocation, "detail", plastic->detail, 1, 15);
    plastic->smoothness = smart_filter_integer_from_invocation(
        invocation, "smoothness", plastic->smoothness, 1, 15);
  } else if (entry.kind == SmartFilterKind::Mosaic) {
    auto *mosaic = std::get_if<MosaicSmartFilter>(&entry.parameters);
    if (mosaic == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    mosaic->cell_size_pixels = smart_filter_integer_from_invocation(
        invocation, "cell_size", mosaic->cell_size_pixels, 2, 200);
  } else if (entry.kind == SmartFilterKind::Emboss) {
    auto *emboss = std::get_if<EmbossSmartFilter>(&entry.parameters);
    if (emboss == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    emboss->angle_degrees = smart_filter_integer_from_invocation(
        invocation, "angle", emboss->angle_degrees, -360, 360);
    emboss->height_pixels = smart_filter_integer_from_invocation(
        invocation, "height", emboss->height_pixels, 1, 100);
    emboss->amount_percent = smart_filter_integer_from_invocation(
        invocation, "amount", emboss->amount_percent, 1, 500);
  } else if (entry.kind == SmartFilterKind::BoxBlur) {
    auto *box = std::get_if<BoxBlurSmartFilter>(&entry.parameters);
    if (box == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    box->radius_pixels = std::clamp(radius, 1.0, 2000.0);
  } else if (entry.kind == SmartFilterKind::RadialBlur) {
    auto *radial = std::get_if<RadialBlurSmartFilter>(&entry.parameters);
    if (radial == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    radial->amount = smart_filter_integer_from_invocation(
        invocation, "amount", radial->amount, 1, 100);
    const auto quality = smart_filter_option_from_invocation(
        invocation, "quality",
        radial->quality == RadialBlurQuality::Draft
            ? "draft"
            : (radial->quality == RadialBlurQuality::Good ? "good" : "best"));
    radial->quality = quality == "draft"
                          ? RadialBlurQuality::Draft
                          : (quality == "best" ? RadialBlurQuality::Best
                                               : RadialBlurQuality::Good);
  } else if (entry.kind == SmartFilterKind::AddNoise) {
    auto *noise = std::get_if<AddNoiseSmartFilter>(&entry.parameters);
    if (noise == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    noise->amount_percent = std::clamp(
        smart_filter_number_from_invocation(invocation, "amount",
                                            noise->amount_percent),
        0.1, 400.0);
    noise->gaussian = smart_filter_option_from_invocation(
                          invocation, "distribution",
                          noise->gaussian ? "gaussian" : "uniform") ==
                      "gaussian";
    noise->monochromatic = smart_filter_boolean_from_invocation(
        invocation, "monochromatic", noise->monochromatic);
    // The seed has no dialog control; the imported/authored value persists.
    noise->seed = std::clamp(
        smart_filter_integer_from_invocation(invocation, "seed", noise->seed,
                                             0, 999999999),
        0, 999999999);
  } else if (const auto *table = smart_filter_table_spec(entry.kind);
             table != nullptr) {
    auto *values = std::get_if<TableSmartFilter>(&entry.parameters);
    if (values == nullptr) {
      throw std::invalid_argument("Smart Filter settings are unavailable");
    }
    *values = table_smart_filter_from_invocation(*table, invocation, *values);
  } else {
    throw std::invalid_argument("Smart Filter radius is unavailable");
  }
  return stack;
}

// The settings of `entry` as the invocation its settings dialog edits (the dialog's
// starting values); nullopt for an entry with no settings dialog (adjustments, a
// multi-effect Filter Gallery entry, an unmodeled filter). The script bindings read
// and edit Smart Filter settings through it (smart_filter_editing.hpp).
std::optional<FilterInvocation> smart_filter_entry_dialog_invocation(
    const SmartFilterEntry &entry) {
  const auto kind = smart_filter_dialog_kind(entry);
  if (!native_smart_filter_kind_supported(kind) ||
      kind == SmartFilterKind::Adjustment ||
      kind == SmartFilterKind::FilterGallery) {
    return std::nullopt;
  }
  auto invocation = editable_smart_filter_invocation(kind);
  if (const auto *table = smart_filter_table_spec(kind); table != nullptr) {
    const auto *values = std::get_if<TableSmartFilter>(
        &entry.parameters);
    if (values == nullptr) {
      return std::nullopt;
    }
    invocation = table_smart_filter_invocation(*table, *values);
  } else if (const auto* schema = find_smart_filter_schema(kind); schema != nullptr) {
    const auto* settings = std::get_if<SchemaSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    put_schema_invocation_parameters(invocation, *schema, *settings);
  } else if (kind == SmartFilterKind::SmartSharpen) {
    const auto *settings = std::get_if<SmartSharpenSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["amount"] = settings->amount_percent;
    invocation.parameters["radius"] = settings->radius_pixels;
  } else if (parameterless_smart_filter_native(kind) != nullptr) {
    // No parameters: only the Blending section edits this entry.
  } else if (kind == SmartFilterKind::GaussianBlur) {
    const auto* gaussian = std::get_if<GaussianBlurSmartFilter>(
        &entry.parameters);
    if (gaussian == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["radius"] = gaussian->radius_pixels;
  } else if (kind == SmartFilterKind::HighPass) {
    const auto* radius = std::get_if<HighPassSmartFilter>(
        &entry.parameters);
    if (radius == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["radius"] = radius->radius_pixels;
  } else if (kind == SmartFilterKind::Median) {
    const auto* radius = std::get_if<MedianSmartFilter>(
        &entry.parameters);
    if (radius == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["radius"] = radius->radius_pixels;
  } else if (kind == SmartFilterKind::DustAndScratches) {
    const auto* settings = std::get_if<DustAndScratchesSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["radius"] =
        static_cast<std::int64_t>(settings->radius_pixels);
    invocation.parameters["threshold"] =
        static_cast<std::int64_t>(settings->threshold);
  } else if (kind == SmartFilterKind::SurfaceBlur) {
    const auto *settings = std::get_if<SurfaceBlurSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["radius"] = settings->radius_pixels;
    invocation.parameters["threshold"] =
        static_cast<std::int64_t>(settings->threshold);
  } else if (kind == SmartFilterKind::UnsharpMask) {
    const auto *settings = std::get_if<UnsharpMaskSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["amount"] =
        static_cast<std::int64_t>(std::lround(settings->amount_percent));
    invocation.parameters["radius"] = settings->radius_pixels;
    invocation.parameters["threshold"] =
        static_cast<std::int64_t>(settings->threshold);
  } else if (kind == SmartFilterKind::MotionBlur) {
    const auto *settings = std::get_if<MotionBlurSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["angle"] =
        static_cast<std::int64_t>(settings->angle_degrees);
    invocation.parameters["distance"] =
        static_cast<std::int64_t>(settings->distance_pixels);
  } else if (kind == SmartFilterKind::Mosaic) {
    const auto *settings = std::get_if<MosaicSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["cell_size"] =
        static_cast<std::int64_t>(settings->cell_size_pixels);
  } else if (kind == SmartFilterKind::Emboss) {
    const auto *settings = std::get_if<EmbossSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["angle"] =
        static_cast<std::int64_t>(settings->angle_degrees);
    invocation.parameters["height"] =
        static_cast<std::int64_t>(settings->height_pixels);
    invocation.parameters["amount"] =
        static_cast<std::int64_t>(settings->amount_percent);
  } else if (kind == SmartFilterKind::BoxBlur) {
    const auto *settings = std::get_if<BoxBlurSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["radius"] = settings->radius_pixels;
  } else if (kind == SmartFilterKind::RadialBlur) {
    const auto *settings = std::get_if<RadialBlurSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["amount"] =
        static_cast<std::int64_t>(settings->amount);
    invocation.parameters["quality"] = std::string(
        settings->quality == RadialBlurQuality::Draft
            ? "draft"
            : (settings->quality == RadialBlurQuality::Good ? "good"
                                                            : "best"));
  } else if (kind == SmartFilterKind::AddNoise) {
    const auto *settings = std::get_if<AddNoiseSmartFilter>(
        &entry.parameters);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["amount"] = settings->amount_percent;
    invocation.parameters["distribution"] =
        std::string(settings->gaussian ? "gaussian" : "uniform");
    invocation.parameters["monochromatic"] = settings->monochromatic;
    invocation.parameters["seed"] =
        static_cast<std::int64_t>(settings->seed);
  } else {
    const auto *settings = editable_plastic_wrap(entry);
    if (settings == nullptr) {
      return std::nullopt;
    }
    invocation.parameters["highlight_strength"] =
        static_cast<std::int64_t>(settings->highlight_strength);
    invocation.parameters["detail"] =
        static_cast<std::int64_t>(settings->detail);
    invocation.parameters["smoothness"] =
        static_cast<std::int64_t>(settings->smoothness);
  }
  return invocation;
}

SmartFilterEntry make_editable_smart_filter_entry(
    SmartFilterKind kind, const FilterInvocation& invocation,
    RgbColor foreground,
    RgbColor background) {
  if (const auto *classic = parameterless_smart_filter_native(kind);
      classic != nullptr) {
    SmartFilterEntry entry;
    entry.kind = kind;
    entry.native_name = classic->native_name;
    entry.native_filter_id = classic->filter_id;
    entry.enabled = true;
    entry.has_options = false;
    entry.opacity = 1.0;
    entry.blend_mode = BlendMode::Normal;
    entry.foreground = foreground;
    entry.background = background;
    entry.parameters = std::monostate{};
    return entry;
  }
  if (const auto *table = smart_filter_table_spec(kind); table != nullptr) {
    SmartFilterEntry entry;
    entry.kind = kind;
    entry.native_name = table->entry_name;
    entry.native_class_id = table->class_id != nullptr ? table->class_id : "";
    entry.native_filter_id = table->filter_id;
    entry.enabled = true;
    entry.has_options = table->has_options;
    entry.opacity = 1.0;
    entry.blend_mode = BlendMode::Normal;
    entry.foreground = foreground;
    entry.background = background;
    entry.parameters = table_smart_filter_from_invocation(
        *table, invocation, default_table_smart_filter(*table));
    return entry;
  }
  const auto high_pass = kind == SmartFilterKind::HighPass;
  const auto median = kind == SmartFilterKind::Median;
  const auto dust = kind == SmartFilterKind::DustAndScratches;
  const auto surface = kind == SmartFilterKind::SurfaceBlur;
  const auto unsharp = kind == SmartFilterKind::UnsharpMask;
  const auto motion = kind == SmartFilterKind::MotionBlur;
  const auto plastic = kind == SmartFilterKind::PlasticWrap;
  const auto mosaic = kind == SmartFilterKind::Mosaic;
  const auto emboss = kind == SmartFilterKind::Emboss;
  const auto box = kind == SmartFilterKind::BoxBlur;
  const auto radial = kind == SmartFilterKind::RadialBlur;
  const auto add_noise = kind == SmartFilterKind::AddNoise;
  const auto radius = smart_filter_radius_from_invocation(invocation, 1.0);
  SmartFilterEntry entry;
  entry.kind = kind;
  if (const auto* schema = find_smart_filter_schema(kind); schema != nullptr) {
    entry.native_name = schema->entry_name;
    entry.native_class_id = schema->class_id;
    entry.native_filter_id = schema->filter_id;
    entry.has_options = schema->has_filter_object;
    entry.foreground = foreground;
    entry.background = background;
    entry.parameters =
        schema_settings_from_invocation(invocation, *schema, default_schema_settings(*schema));
    return entry;
  }
  entry.native_name =
      radial   ? "Radial Blur..."
      : add_noise ? "Add Noise..."
      : box      ? "Box Blur..."
      : emboss   ? "Emboss..."
      : mosaic   ? "Mosaic..."
      : plastic  ? "Plastic Wrap..."
      : unsharp  ? "Unsharp Mask..."
      : motion ? "Motion Blur..."
      : surface
          ? "Surface Blur..."
          : (dust ? "Dust && Scratches..."
                  : (median
                         ? "Median..."
                         : (high_pass ? "High Pass..." : "Gaussian Blur...")));
  entry.native_class_id =
      radial   ? "RdlB"
      : add_noise ? "AdNs"
      : box      ? "boxblur"
      : emboss   ? "Embs"
      : mosaic   ? "Msc "
      : plastic  ? "PlsW"
      : unsharp  ? "UnsM"
      : motion ? "MtnB"
      : surface
          ? "surfaceBlur"
          : (dust ? "DstS" : (median ? "Mdn " : (high_pass ? "HghP" : "GsnB")));
  entry.native_filter_id =
      radial    ? 0x52646c42U
      : add_noise ? 0x41644e73U
      : box       ? 843U
      : emboss    ? 0x456d6273U
      : mosaic    ? 0x4d736320U
      : plastic   ? 0x506c7357U
      : unsharp   ? 0x556e734dU
      : motion  ? 0x4d746e42U
      : surface ? 854U
                : (dust ? 0x44737453U
                        : (median ? 0x4d646e20U
                                  : (high_pass ? 0x48676850U : 0x47736e42U)));
  entry.enabled = true;
  entry.has_options = true;
  entry.opacity = 1.0;
  entry.blend_mode = BlendMode::Normal;
  entry.foreground = foreground;
  entry.background = background;
  if (radial) {
    const auto quality =
        smart_filter_option_from_invocation(invocation, "quality", "good");
    entry.parameters = RadialBlurSmartFilter{
        smart_filter_integer_from_invocation(invocation, "amount", 10, 1, 100),
        quality == "draft" ? RadialBlurQuality::Draft
                           : (quality == "best" ? RadialBlurQuality::Best
                                                : RadialBlurQuality::Good)};
  } else if (add_noise) {
    entry.parameters = AddNoiseSmartFilter{
        std::clamp(
            smart_filter_number_from_invocation(invocation, "amount", 12.5),
            0.1, 400.0),
        smart_filter_option_from_invocation(invocation, "distribution",
                                            "uniform") == "gaussian",
        smart_filter_boolean_from_invocation(invocation, "monochromatic",
                                             false),
        smart_filter_integer_from_invocation(invocation, "seed", 1, 0,
                                             999999999)};
  } else if (box) {
    entry.parameters = BoxBlurSmartFilter{std::clamp(radius, 1.0, 2000.0)};
  } else if (emboss) {
    entry.parameters = EmbossSmartFilter{
        smart_filter_integer_from_invocation(invocation, "angle", 135, -360,
                                             360),
        smart_filter_integer_from_invocation(invocation, "height", 2, 1, 100),
        smart_filter_integer_from_invocation(invocation, "amount", 100, 1,
                                             500)};
  } else if (mosaic) {
    entry.parameters = MosaicSmartFilter{
        smart_filter_integer_from_invocation(invocation, "cell_size", 8, 2,
                                             200)};
  } else if (plastic) {
    entry.parameters = PlasticWrapSmartFilter{
        smart_filter_integer_from_invocation(
            invocation, "highlight_strength", 9, 0, 20),
        smart_filter_integer_from_invocation(invocation, "detail", 7, 1, 15),
        smart_filter_integer_from_invocation(invocation, "smoothness", 5, 1,
                                             15)};
  } else if (unsharp) {
    entry.parameters = UnsharpMaskSmartFilter{
        static_cast<double>(smart_filter_integer_from_invocation(
            invocation, "amount", 150, 1, 500)),
        std::clamp(radius, 0.1, 1000.0),
        smart_filter_integer_from_invocation(invocation, "threshold", 8, 0,
                                             255)};
  } else if (motion) {
    entry.parameters = MotionBlurSmartFilter{
        smart_filter_integer_from_invocation(invocation, "angle", 0, -360, 360),
        smart_filter_integer_from_invocation(invocation, "distance", 12, 1,
                                             2000)};
  } else if (surface) {
    entry.parameters =
        SurfaceBlurSmartFilter{std::clamp(radius, 1.0, 100.0),
                               smart_filter_integer_from_invocation(
                                   invocation, "threshold", 15, 2, 255)};
  } else if (dust) {
    entry.parameters = DustAndScratchesSmartFilter{
        smart_filter_integer_from_invocation(invocation, "radius", 1, 1, 500),
        smart_filter_integer_from_invocation(invocation, "threshold", 0, 0,
                                             255)};
  } else if (median) {
    entry.parameters = MedianSmartFilter{std::clamp(radius, 1.0, 500.0)};
  } else if (high_pass) {
    entry.parameters =
        HighPassSmartFilter{std::clamp(radius, 0.1, 1000.0)};
  } else {
    entry.parameters =
        GaussianBlurSmartFilter{std::clamp(radius, 0.1, 1000.0)};
  }
  return entry;
}

std::optional<SmartFilterStack> smart_filter_stack_with_recipe(
    const std::optional<SmartFilterStack>& base,
    const SmartFilterMask& new_stack_mask, const FilterRecipe& recipe,
    const FilterRegistry& registry) {
  const auto mapped = smart_filter_entries_from_recipe(recipe, registry);
  if (!mapped.has_value() || mapped->empty()) {
    return std::nullopt;
  }
  constexpr std::size_t kMaximumEditableEntries = 64U;
  if ((base.has_value() ? base->entries.size() : 0U) + mapped->size() >
      kMaximumEditableEntries) {
    return std::nullopt;
  }
  SmartFilterStack candidate;
  if (base.has_value()) {
    if (base->support != SmartFilterStackSupport::Supported) {
      return std::nullopt;
    }
    candidate = *base;
  } else {
    candidate.enabled = true;
    candidate.valid_at_position = true;
    candidate.mask = new_stack_mask;
    candidate.support = SmartFilterStackSupport::Supported;
  }
  candidate.entries.insert(candidate.entries.end(), mapped->begin(),
                           mapped->end());
  return candidate;
}

// Image > Adjustments autos and Invert (#411) apply immediately at catalog
// defaults (amount 100, byte-identical to the raw kernels via
// blend_filter_with_original's >= 100 short-circuit). The amount parameter
// stays in the catalog for recipes, Saved Looks, and scripting.
bool filter_applies_without_settings_dialog(const std::string& identifier) {
  return identifier == "patchy.filters.invert" ||
         identifier == "patchy.filters.blur" ||
         identifier == "patchy.filters.blur_more" ||
         identifier == "patchy.filters.sharpen_more" ||
         identifier == "patchy.filters.average" ||
         identifier == "patchy.filters.sharpen_edges" ||
         identifier == "patchy.filters.solarize" ||
         identifier == "patchy.filters.find_edges" ||
         identifier == "patchy.filters.auto_tone" ||
         identifier == "patchy.filters.auto_contrast" ||
         identifier == "patchy.filters.auto_color";
}

}  // namespace

SmartFilterMask new_smart_filter_stack_mask(const Document& document,
                                            const CanvasWidget& canvas) {
  SmartFilterMask mask;
  mask.bounds = Rect::from_size(document.width(), document.height());
  mask.enabled = true;
  mask.linked = false;
  if (canvas.has_selection()) {
    mask.pixels = canvas.selection_as_grayscale();
    mask.default_color = 0U;
    mask.extend_with_white = false;
  } else {
    mask.pixels = PixelBuffer(document.width(), document.height(),
                              PixelFormat::gray8());
    mask.pixels.clear(255U);
    mask.default_color = 255U;
    mask.extend_with_white = true;
  }
  mask.pixels = coverage_at_document_depth(document, std::move(mask.pixels));
  return mask;
}

std::optional<FilterInvocation> smart_filter_entry_settings(
    const SmartFilterEntry& entry) {
  return smart_filter_entry_dialog_invocation(entry);
}

SmartFilterStack smart_filter_stack_with_entry_settings(
    SmartFilterStack stack, std::size_t index,
    const FilterInvocation& settings) {
  return smart_filter_stack_with_invocation(std::move(stack), index, settings);
}

bool MainWindow::commit_smart_filter_stack_edit(
    LayerId layer_id, std::optional<SmartFilterStack> candidate,
    std::vector<std::optional<std::size_t>> entry_sources,
    const QString& undo_text, const QString& status_text,
    SmartFilterCacheEdit cache_edit) {
  if (!has_active_document() || canvas_ == nullptr) {
    return false;
  }
  return commit_smart_filter_stack_edit(
      session(), canvas_, layer_id, std::move(candidate),
      std::move(entry_sources), undo_text, status_text, cache_edit);
}

bool MainWindow::commit_smart_filter_stack_edit(
    DocumentSession& target_session, CanvasWidget* target_canvas,
    LayerId layer_id, std::optional<SmartFilterStack> candidate,
    std::vector<std::optional<std::size_t>> entry_sources,
    const QString& undo_text, const QString& status_text,
    SmartFilterCacheEdit cache_edit,
    const std::function<bool()>& before_mutation) {
  if (target_canvas == nullptr ||
      (patchy::layer_effective_lock_flags(target_session.document.layers(),
                                          layer_id) &
       kLayerLockImagePixels) != kLayerLockNone) {
    return false;
  }
  auto& doc = target_session.document;
  auto* layer = doc.find_layer(layer_id);
  if (layer == nullptr || !layer_is_smart_object(*layer)) {
    return false;
  }
  const auto lock = smart_object_lock_reason(*layer);
  if (!smart_object_lock_allows_smart_filter_edits(lock)) {
    return false;
  }
  const auto* current = layer->smart_filter_stack();
  // A stack running a filter Patchy does not model can still be hidden or have that
  // filter hidden or deleted, as long as Patchy renders what is left (GitHub issue 243).
  if (current != nullptr && current->support != SmartFilterStackSupport::Supported &&
      !current->native_shape_supported) {
    return false;
  }
  if (candidate.has_value()) {
    candidate->support = smart_filter_stack_support(*candidate);
    if (candidate->support != SmartFilterStackSupport::Supported) {
      return false;
    }
  }

  const auto parent_document_dir =
      target_session.path.isEmpty()
          ? QString()
          : QFileInfo(target_session.path).absolutePath();
  // The "filters" lock only says Photoshop's preview stands in for filters Patchy can't
  // run; the source itself renders, so the candidate renders from an unlocked copy.
  std::optional<Layer> unlocked_copy;
  if (lock == "filters") {
    unlocked_copy = std::as_const(*layer);
    unlocked_copy->metadata().erase(kLayerMetadataSmartObjectLock);
  }
  const auto& render_layer = unlocked_copy.has_value() ? *unlocked_copy : std::as_const(*layer);
  std::optional<SmartObjectLayerPreview> preview;
  std::optional<FilterRenderResult> unfiltered_only;
  if (candidate.has_value()) {
    preview = render_smart_object_layer_preview(
        std::as_const(doc), render_layer,
        target_canvas->transform_interpolation(), &*candidate,
        parent_document_dir);
    if (!preview.has_value()) {
      return false;
    }
  } else {
    unfiltered_only = render_smart_object_unfiltered_layer_preview(
        std::as_const(doc), render_layer,
        target_canvas->transform_interpolation(), parent_document_dir);
    if (!unfiltered_only.has_value()) {
      return false;
    }
  }

  const auto placement = smart_object_placement_from_layer(*layer);
  if (!placement.has_value()) {
    return false;
  }
  if (current != nullptr && cache_edit != SmartFilterCacheEdit::Rebuild) {
    const auto* record = std::as_const(doc)
                             .metadata()
                             .smart_filter_effects.find_unique(
                                 smart_object_placed_uuid(*layer));
    if (record == nullptr || !record->semantic_supported()) {
      return false;
    }
  }
  const auto warp = smart_object_warp_from_layer(*layer);
  psd::SmartFilterDescriptorEdit descriptor_edit;
  descriptor_edit.action = candidate.has_value()
                               ? psd::SmartFilterDescriptorAction::Replace
                               : psd::SmartFilterDescriptorAction::Remove;
  descriptor_edit.stack = candidate.has_value() ? &*candidate : nullptr;
  descriptor_edit.entry_sources = std::move(entry_sources);
  std::vector<std::pair<std::size_t, std::vector<std::uint8_t>>>
      regenerated_blocks;
  const auto& original_blocks = std::as_const(*layer).unknown_psd_blocks();
  for (std::size_t index = 0; index < original_blocks.size(); ++index) {
    const auto& block = original_blocks[index];
    if (block.key != "SoLd" && block.key != "SoLE") {
      continue;
    }
    auto regenerated = psd::regenerate_placed_layer_payload(
        block.key, block.payload, *placement,
        warp.has_value() ? &*warp : nullptr,
        smart_object_placed_uuid(*layer), descriptor_edit);
    if (!regenerated.has_value()) {
      return false;
    }
    regenerated_blocks.emplace_back(index, std::move(*regenerated));
  }
  if (regenerated_blocks.empty()) {
    return false;
  }

  auto filter_effects = doc.metadata().smart_filter_effects;
  const auto creating_stack = current == nullptr && candidate.has_value();
  const auto removing_stack = current != nullptr && !candidate.has_value();
  if (creating_stack || cache_edit == SmartFilterCacheEdit::Rebuild) {
    const auto& unfiltered = preview->unfiltered;
    auto record = psd::author_filter_effects_record(
        smart_object_placed_uuid(*layer),
        smart_filter_canvas_bounds(doc.width(), doc.height(), unfiltered.bounds),
        unfiltered.pixels, unfiltered.bounds, candidate->mask);
    if (!record.has_value() ||
        !filter_effects.upsert_authored(std::move(*record))) {
      return false;
    }
  } else if (cache_edit == SmartFilterCacheEdit::ReplaceMask) {
    if (!candidate.has_value() ||
        !psd::replace_filter_effects_mask(
            filter_effects, smart_object_placed_uuid(*layer),
            candidate->mask)) {
      return false;
    }
  } else if (removing_stack &&
             !filter_effects.remove(smart_object_placed_uuid(*layer))) {
    return false;
  }

  const auto old_bounds = layer->bounds();
  if (before_mutation) {
    if (!before_mutation()) {
      return false;
    }
  } else {
    push_undo_snapshot(target_session, undo_text);
  }
  layer = doc.find_layer(layer_id);
  if (layer == nullptr) {
    return false;
  }
  auto& mutable_blocks = layer->unknown_psd_blocks();
  for (auto& [index, payload] : regenerated_blocks) {
    if (index >= mutable_blocks.size()) {
      return false;
    }
    mutable_blocks[index].payload = std::move(payload);
  }
  doc.metadata().smart_filter_effects = std::move(filter_effects);
  if (candidate.has_value()) {
    if (current == nullptr || candidate->entries.size() > current->entries.size()) {
      // A filter added to a closed list opens it, so the new row shows (issue 361).
      target_session.collapsed_smart_filters.erase(layer_id);
    }
    candidate->layer_preview = smart_filter_layer_preview_for_save(*preview, preview->rendered.pixels);
    layer->set_smart_filter_stack(std::move(*candidate));
    layer->set_pixels(std::move(preview->rendered.pixels));
    layer->set_bounds(preview->rendered.bounds);
  } else {
    layer->clear_smart_filter_stack();
    layer->set_pixels(std::move(unfiltered_only->pixels));
    layer->set_bounds(unfiltered_only->bounds);
  }
  mark_layer_smart_object_block_dirty(*layer);
  layer->metadata()[kLayerMetadataSmartObjectRasterStatus] =
      kSmartObjectRasterStatusPatchy;
  if (lock == "filters") {
    // What is left renders in Patchy, so Photoshop's preview no longer has to stand in.
    layer->metadata().erase(kLayerMetadataSmartObjectLock);
  }
  const auto new_bounds = layer->bounds();
  if (target_canvas == canvas_) {
    refresh_layer_list();
    refresh_layer_controls();
  }
  target_canvas->document_changed(
      to_qrect(old_bounds).united(to_qrect(new_bounds)));
  if (!status_text.isEmpty()) {
    statusBar()->showMessage(status_text);
  }
  return true;
}

void MainWindow::convert_for_smart_filters() {
  if (!has_active_document()) {
    return;
  }
  const auto active = std::as_const(document()).active_layer_id();
  const auto* layer = active.has_value()
                          ? std::as_const(document()).find_layer(*active)
                          : nullptr;
  if (layer == nullptr || layer->kind() != LayerKind::Pixel ||
      layer_is_smart_object(*layer)) {
    show_status_error(
        tr("Select a normal pixel layer to convert for Smart Filters"));
    return;
  }
  convert_to_smart_object();
}

void MainWindow::gaussian_smart_filter_dialog(
    LayerId layer_id, std::optional<std::size_t> execution_index) {
  editable_smart_filter_dialog(layer_id, SmartFilterKind::GaussianBlur,
                               execution_index);
}

void MainWindow::high_pass_smart_filter_dialog(
    LayerId layer_id, std::optional<std::size_t> execution_index) {
  editable_smart_filter_dialog(layer_id, SmartFilterKind::HighPass,
                               execution_index);
}

void MainWindow::median_smart_filter_dialog(
    LayerId layer_id, std::optional<std::size_t> execution_index) {
  editable_smart_filter_dialog(layer_id, SmartFilterKind::Median,
                               execution_index);
}

void MainWindow::dust_and_scratches_smart_filter_dialog(
    LayerId layer_id, std::optional<std::size_t> execution_index) {
  editable_smart_filter_dialog(layer_id, SmartFilterKind::DustAndScratches,
                               execution_index);
}

void MainWindow::surface_blur_smart_filter_dialog(
    LayerId layer_id, std::optional<std::size_t> execution_index) {
  editable_smart_filter_dialog(layer_id, SmartFilterKind::SurfaceBlur,
                               execution_index);
}

void MainWindow::unsharp_mask_smart_filter_dialog(
    LayerId layer_id, std::optional<std::size_t> execution_index) {
  editable_smart_filter_dialog(layer_id, SmartFilterKind::UnsharpMask,
                               execution_index);
}

void MainWindow::motion_blur_smart_filter_dialog(
    LayerId layer_id, std::optional<std::size_t> execution_index) {
  editable_smart_filter_dialog(layer_id, SmartFilterKind::MotionBlur,
                               execution_index);
}

void MainWindow::plastic_wrap_smart_filter_dialog(
    LayerId layer_id, std::optional<std::size_t> execution_index) {
  editable_smart_filter_dialog(layer_id, SmartFilterKind::PlasticWrap,
                               execution_index);
}

void MainWindow::editable_smart_filter_dialog(
    LayerId layer_id, SmartFilterKind kind,
    std::optional<std::size_t> execution_index) {
  // Adjustment entries open their adjustment's dialog (edit_adjustment_smart_filter).
  if (!native_smart_filter_kind_supported(kind) || kind == SmartFilterKind::Adjustment) {
    return;
  }
  const auto high_pass = kind == SmartFilterKind::HighPass;
  const auto median = kind == SmartFilterKind::Median;
  const auto dust = kind == SmartFilterKind::DustAndScratches;
  const auto surface = kind == SmartFilterKind::SurfaceBlur;
  const auto unsharp = kind == SmartFilterKind::UnsharpMask;
  const auto motion = kind == SmartFilterKind::MotionBlur;
  const auto plastic = kind == SmartFilterKind::PlasticWrap;
  const auto mosaic = kind == SmartFilterKind::Mosaic;
  const auto emboss = kind == SmartFilterKind::Emboss;
  const auto box = kind == SmartFilterKind::BoxBlur;
  const auto radial = kind == SmartFilterKind::RadialBlur;
  const auto add_noise = kind == SmartFilterKind::AddNoise;
  // Named through "%1" strings: the parameterless filters and Smart Sharpen.
  const auto classic_name = kind == SmartFilterKind::SmartSharpen
                                ? tr("Smart Sharpen")
                                : parameterless_smart_filter_display_name(kind);
  const auto classic = !classic_name.isEmpty();
  if (!has_active_document() || canvas_ == nullptr) {
    return;
  }
  if (layer_id_locks_image_pixels(layer_id)) {
    show_status_error(tr("Layer pixels are locked."));
    return;
  }
  const auto document_pixels =
      static_cast<std::uint64_t>(document().width()) *
      static_cast<std::uint64_t>(document().height());
  if (document_pixels > psd::kMaximumEditableSmartFilterMaskPixels) {
    show_status_error(tr(
        "Editable Smart Filters currently support documents up to 64 megapixels"));
    return;
  }
  auto& doc = document();
  auto* layer = doc.find_layer(layer_id);
  const auto lock = layer != nullptr ? smart_object_lock_reason(*layer)
                                     : std::string{};
  if (layer == nullptr || !layer_is_smart_object(*layer) ||
      (!lock.empty() && lock != "external")) {
    show_status_error(
        tr("This Smart Object can only preserve its imported filters"));
    return;
  }

  const auto parent_document_dir =
      session().path.isEmpty() ? QString()
                               : QFileInfo(session().path).absolutePath();

  SmartFilterStack stack;
  std::size_t filter_index = 0;
  auto initial_invocation = editable_smart_filter_invocation(kind);
  const bool adding = !execution_index.has_value();
  bool creating_stack = false;
  std::vector<std::optional<std::size_t>> entry_sources;
  if (adding) {
    // A new Smart Filter opens with what the user last applied in this kind's dialog
    // (GitHub issue 846); an edit keeps opening with its entry's own values (below).
    initial_invocation =
        remembered_filter_settings(editable_smart_filter_dialog_spec(kind), std::move(initial_invocation));
    if (const auto* current = layer->smart_filter_stack(); current != nullptr) {
      if (current->support != SmartFilterStackSupport::Supported) {
        show_status_error(
            tr("This Smart Filter can only be preserved, not edited"));
        return;
      }
      stack = *current;
      filter_index = stack.entries.size();
      entry_sources.reserve(filter_index + 1U);
      for (std::size_t index = 0; index < filter_index; ++index) {
        entry_sources.emplace_back(index);
      }
      entry_sources.emplace_back(std::nullopt);
    } else {
      creating_stack = true;
      stack.enabled = true;
      stack.valid_at_position = true;
      stack.support = SmartFilterStackSupport::Supported;
      stack.mask = new_smart_filter_stack_mask(doc, *canvas_);
      entry_sources.emplace_back(std::nullopt);
    }
    const auto to_rgb = [](const QColor& color) {
      return RgbColor{static_cast<std::uint8_t>(color.red()),
                      static_cast<std::uint8_t>(color.green()),
                      static_cast<std::uint8_t>(color.blue())};
    };
    stack.entries.push_back(make_editable_smart_filter_entry(
        kind, initial_invocation, to_rgb(canvas_->primary_color()),
        to_rgb(canvas_->secondary_color())));
  } else {
    const auto* current = layer->smart_filter_stack();
    if (current == nullptr ||
        current->support != SmartFilterStackSupport::Supported ||
        *execution_index >= current->entries.size()) {
      show_status_error(
          tr("This Smart Filter can only be preserved, not edited"));
      return;
    }
    stack = *current;
    filter_index = *execution_index;
    if (smart_filter_dialog_kind(stack.entries[filter_index]) != kind) {
      show_status_error(
          tr("This Smart Filter can only be preserved, not edited"));
      return;
    }
    const auto entry_invocation =
        smart_filter_entry_dialog_invocation(stack.entries[filter_index]);
    if (!entry_invocation.has_value()) {
      show_status_error(
          tr("This Smart Filter can only be preserved, not edited"));
      return;
    }
    initial_invocation = *entry_invocation;
  }

  if (adding && parameterless_smart_filter_native(kind) != nullptr) {
    // Like Photoshop, a parameterless filter is added without a dialog; its
    // Blending section stays editable from the entry row afterwards.
    if (!commit_smart_filter_stack_edit(
            layer_id, std::move(stack), std::move(entry_sources),
            tr("Add %1 Smart Filter").arg(classic_name),
            creating_stack ? tr("Added %1 as a Smart Filter").arg(classic_name)
                           : tr("Added another %1 Smart Filter")
                                 .arg(classic_name))) {
      show_status_error(
          tr("This Smart Filter descriptor cannot be edited safely"));
    }
    return;
  }

  // The dialog's Blending section edits the entry's blend mode and opacity
  // alongside its parameters (one combined dialog since July 2026).
  auto blending_settings = SmartFilterBlendingSettings{
      stack.entries[filter_index].blend_mode,
      stack.entries[filter_index].opacity};

  const auto interpolation = canvas_->transform_interpolation();
  const auto unfiltered_preview = render_smart_object_unfiltered_layer_preview(
      std::as_const(doc), std::as_const(*layer), interpolation,
      parent_document_dir);
  if (!unfiltered_preview.has_value()) {
    show_status_error(tr("Could not render this Smart Object"));
    return;
  }
  auto unfiltered_pixels =
      std::make_shared<const PixelBuffer>(unfiltered_preview->pixels);
  const auto unfiltered_bounds = unfiltered_preview->bounds;
  const auto filter_canvas_bounds =
      smart_filter_canvas_bounds(doc.width(), doc.height(), unfiltered_bounds);
  auto original_pixels =
      std::make_shared<const PixelBuffer>(std::as_const(*layer).pixels());
  const auto original_bounds = layer->bounds();
  auto last_preview_bounds = std::make_shared<Rect>(original_bounds);
  auto preview_state =
      std::make_shared<AsyncPixelPreviewState<FilterPreviewSettings>>();
  preview_state->start =
      [this, preview_state, layer_id, stack, filter_index, adding,
       unfiltered_pixels, unfiltered_bounds, original_pixels,
       original_bounds, filter_canvas_bounds,
       last_preview_bounds](const FilterPreviewSettings& settings) {
        auto candidate =
            settings.preview_enabled
                ? std::optional<SmartFilterStack>(
                      smart_filter_stack_with_invocation(
                          stack, filter_index, settings.invocation))
                : std::nullopt;
        if (candidate.has_value() && settings.blending.has_value()) {
          candidate->entries[filter_index].blend_mode =
              settings.blending->blend_mode;
          candidate->entries[filter_index].opacity =
              std::clamp(settings.blending->opacity, 0.0, 1.0);
        }
        // Unchanged settings restore the stored raster instead of re-rendering:
        // the layer's current pixels may be Photoshop's own preview of this
        // stack, and swapping in Patchy's render of identical settings would
        // visibly change the image just because the dialog opened with Preview
        // on.
        // Only an EDIT has a stored raster that already shows these settings; when
        // adding, `stack` holds the new entry at its defaults and the layer's pixels do
        // not include it yet, so the identity shortcut would show no preview at all.
        if (!candidate.has_value() ||
            (!adding &&
             candidate->entries[filter_index].parameters ==
                 stack.entries[filter_index].parameters &&
             candidate->entries[filter_index].blend_mode ==
                 stack.entries[filter_index].blend_mode &&
             std::abs(candidate->entries[filter_index].opacity -
                      stack.entries[filter_index].opacity) < 0.0000001)) {
          preview_state->pending.reset();
          ++preview_state->generation;
          if (auto* preview_layer = document().find_layer(layer_id);
              preview_layer != nullptr) {
            preview_layer->set_pixels(*original_pixels);
            preview_layer->set_bounds(original_bounds);
            if (canvas_ != nullptr) {
              canvas_->document_changed(
                  to_qrect(*last_preview_bounds).united(
                      to_qrect(original_bounds)));
            }
            *last_preview_bounds = original_bounds;
          }
          return;
        }
        preview_state->in_flight = true;
        const auto generation = ++preview_state->generation;
        auto* app = QCoreApplication::instance();
        auto window = QPointer<MainWindow>(this);
        if (canvas_ != nullptr) {
          canvas_->begin_preview_render();
        }
        run_tracked_background_worker([app, window, preview_state, generation, layer_id,
                     unfiltered_pixels, unfiltered_bounds, last_preview_bounds,
                     filter_canvas_bounds, candidate = std::move(*candidate)] {
          auto result = std::make_shared<FilterRenderResult>();
          auto error = std::make_shared<QString>();
          try {
            *result = render_smart_filter_stack(
                *unfiltered_pixels, unfiltered_bounds, filter_canvas_bounds,
                candidate);
          } catch (const std::exception& caught) {
            *error = QString::fromUtf8(caught.what());
          }
          if (app == nullptr) {
            return;
          }
          QMetaObject::invokeMethod(
              app,
              [window, preview_state, generation, layer_id, last_preview_bounds,
               result, error]() mutable {
                preview_state->in_flight = false;
                if (window != nullptr && window->canvas_ != nullptr) {
                  window->canvas_->end_preview_render();
                }
                // Lands even when a newer request waits (GitHub #601; see
                // make_destructive_adjustment_preview_state).
                if (!preview_state->closed && generation == preview_state->generation && window != nullptr) {
                  if (error->isEmpty()) {
                    if (auto* preview_layer =
                            window->document().find_layer(layer_id);
                        preview_layer != nullptr) {
                      preview_layer->set_pixels(std::move(result->pixels));
                      preview_layer->set_bounds(result->bounds);
                      if (window->canvas_ != nullptr) {
                        window->canvas_->document_changed(
                            to_qrect(*last_preview_bounds)
                                .united(to_qrect(result->bounds)));
                      }
                      *last_preview_bounds = result->bounds;
                    }
                  } else {
                    window->show_status_error(
                        MainWindow::tr("Smart Filter preview failed: %1")
                            .arg(*error));
                  }
                }
                if (!preview_state->closed &&
                    preview_state->pending.has_value() &&
                    preview_state->start) {
                  auto next = *preview_state->pending;
                  preview_state->pending.reset();
                  preview_state->start(next);
                }
              },
              Qt::QueuedConnection);
        });
      };
  const auto preview_changed =
      [preview_state](FilterPreviewSettings settings) {
        enqueue_async_pixel_preview(preview_state, std::move(settings),
                                    !settings.preview_enabled);
      };

  auto preview_edit_lock = lock_preview_dialog_edits();
  auto preview_cleanup = qScopeGuard([this, &doc, preview_state, original = *layer] {
    close_async_pixel_preview(preview_state);
    if (auto* target = doc.find_layer(original.id()); target != nullptr) {
      *target = original;
      canvas_->document_changed();
    }
  });
  const auto dialog_spec = editable_smart_filter_dialog_spec(kind);
  const auto settings = request_filter_settings(
      this, dialog_spec, preview_changed, std::move(initial_invocation),
      nullptr, &blending_settings);
  close_async_pixel_preview(preview_state);
  // Only a new Smart Filter is remembered: an edit is about its entry (GitHub issue 846).
  if (adding && settings.has_value()) {
    remember_filter_settings(dialog_spec, *settings);
  }
  layer = doc.find_layer(layer_id);
  if (layer == nullptr) {
    return;
  }
  layer->set_pixels(*original_pixels);
  layer->set_bounds(original_bounds);
  canvas_->document_changed(to_qrect(*last_preview_bounds)
                                .united(to_qrect(original_bounds)));
  preview_cleanup.dismiss();
  preview_edit_lock.release();
  const auto *table_spec = smart_filter_table_spec(kind);
  const auto *table_schema = find_smart_filter_schema(kind);
  const bool table_described = table_spec != nullptr || table_schema != nullptr;
  const auto table_name =
      table_spec != nullptr ? table_smart_filter_display_name(*table_spec)
      : table_schema != nullptr ? translate_data_text(table_schema->display_name)
                                : QString();
  if (!settings.has_value()) {
    statusBar()->showMessage(
        classic ? tr("Cancelled %1").arg(classic_name)
        : table_described ? tr("Cancelled %1").arg(table_name)
        : radial   ? tr("Cancelled Radial Blur")
        : add_noise ? tr("Cancelled Add Noise")
        : box      ? tr("Cancelled Box Blur")
        : emboss   ? tr("Cancelled Emboss")
        : mosaic   ? tr("Cancelled Mosaic")
        : plastic  ? tr("Cancelled Plastic Wrap")
        : unsharp  ? tr("Cancelled Unsharp Mask")
        : motion ? tr("Cancelled Motion Blur")
        : surface
            ? tr("Cancelled Surface Blur")
            : (dust ? tr("Cancelled Dust & Scratches")
                    : (median ? tr("Cancelled Median")
                              : (high_pass ? tr("Cancelled High Pass")
                                           : tr("Cancelled Gaussian Blur")))));
    return;
  }

  auto candidate = smart_filter_stack_with_invocation(
      std::move(stack), filter_index, *settings);
  candidate.entries[filter_index].blend_mode = blending_settings.blend_mode;
  candidate.entries[filter_index].opacity =
      std::clamp(blending_settings.opacity, 0.0, 1.0);
  const auto undo_text =
      classic ? (adding ? tr("Add %1 Smart Filter").arg(classic_name)
                        : tr("Edit %1 Smart Filter").arg(classic_name))
      : table_described
          ? (adding ? tr("Add %1 Smart Filter").arg(table_name)
                    : tr("Edit %1 Smart Filter").arg(table_name))
      : radial      ? (adding ? tr("Add Radial Blur Smart Filter")
                            : tr("Edit Radial Blur Smart Filter"))
      : add_noise   ? (adding ? tr("Add Add Noise Smart Filter")
                            : tr("Edit Add Noise Smart Filter"))
      : box         ? (adding ? tr("Add Box Blur Smart Filter")
                            : tr("Edit Box Blur Smart Filter"))
      : emboss      ? (adding ? tr("Add Emboss Smart Filter")
                            : tr("Edit Emboss Smart Filter"))
      : mosaic      ? (adding ? tr("Add Mosaic Smart Filter")
                            : tr("Edit Mosaic Smart Filter"))
      : plastic     ? (adding ? tr("Add Plastic Wrap Smart Filter")
                            : tr("Edit Plastic Wrap Smart Filter"))
      : unsharp     ? (adding ? tr("Add Unsharp Mask Smart Filter")
                            : tr("Edit Unsharp Mask Smart Filter"))
      : motion    ? (adding ? tr("Add Motion Blur Smart Filter")
                            : tr("Edit Motion Blur Smart Filter"))
      : surface   ? (adding ? tr("Add Surface Blur Smart Filter")
                            : tr("Edit Surface Blur Smart Filter"))
      : dust      ? (adding ? tr("Add Dust & Scratches Smart Filter")
                            : tr("Edit Dust & Scratches Smart Filter"))
      : median    ? (adding ? tr("Add Median Smart Filter")
                            : tr("Edit Median Smart Filter"))
      : high_pass ? (adding ? tr("Add High Pass Smart Filter")
                            : tr("Edit High Pass Smart Filter"))
                  : (adding ? tr("Add Gaussian Blur Smart Filter")
                            : tr("Edit Gaussian Blur Smart Filter"));
  const auto status_text =
      classic ? (adding ? (creating_stack
                               ? tr("Added %1 as a Smart Filter").arg(classic_name)
                               : tr("Added another %1 Smart Filter")
                                     .arg(classic_name))
                        : tr("Updated %1 Smart Filter").arg(classic_name))
      : table_described
          ? (adding ? (creating_stack
                           ? tr("Added %1 as a Smart Filter").arg(table_name)
                           : tr("Added another %1 Smart Filter").arg(table_name))
                    : tr("Updated %1 Smart Filter").arg(table_name))
      : radial   ? (adding ? (creating_stack
                                ? tr("Added Radial Blur as a Smart Filter")
                                : tr("Added another Radial Blur Smart Filter"))
                         : tr("Updated Radial Blur Smart Filter"))
      : add_noise ? (adding ? (creating_stack
                                ? tr("Added Add Noise as a Smart Filter")
                                : tr("Added another Add Noise Smart Filter"))
                         : tr("Updated Add Noise Smart Filter"))
      : box      ? (adding ? (creating_stack
                                ? tr("Added Box Blur as a Smart Filter")
                                : tr("Added another Box Blur Smart Filter"))
                         : tr("Updated Box Blur Smart Filter"))
      : emboss   ? (adding ? (creating_stack
                                ? tr("Added Emboss as a Smart Filter")
                                : tr("Added another Emboss Smart Filter"))
                         : tr("Updated Emboss Smart Filter"))
      : mosaic   ? (adding ? (creating_stack
                                ? tr("Added Mosaic as a Smart Filter")
                                : tr("Added another Mosaic Smart Filter"))
                         : tr("Updated Mosaic Smart Filter"))
      : plastic  ? (adding ? (creating_stack
                                ? tr("Added Plastic Wrap as a Smart Filter")
                                : tr("Added another Plastic Wrap Smart Filter"))
                         : tr("Updated Plastic Wrap Smart Filter"))
      : unsharp  ? (adding ? (creating_stack
                                ? tr("Added Unsharp Mask as a Smart Filter")
                                : tr("Added another Unsharp Mask Smart Filter"))
                         : tr("Updated Unsharp Mask Smart Filter"))
      : motion ? (adding ? (creating_stack
                                ? tr("Added Motion Blur as a Smart Filter")
                                : tr("Added another Motion Blur Smart Filter"))
                         : tr("Updated Motion Blur Smart Filter"))
      : surface
          ? (adding ? (creating_stack
                           ? tr("Added Surface Blur as a Smart Filter")
                           : tr("Added another Surface Blur Smart Filter"))
                    : tr("Updated Surface Blur Smart Filter"))
      : dust
          ? (adding ? (creating_stack
                           ? tr("Added Dust & Scratches as a Smart Filter")
                           : tr("Added another Dust & Scratches Smart Filter"))
                    : tr("Updated Dust & Scratches Smart Filter"))
      : median
          ? (adding ? (creating_stack ? tr("Added Median as a Smart Filter")
                                      : tr("Added another Median Smart Filter"))
                    : tr("Updated Median Smart Filter"))
      : high_pass
          ? (adding
                 ? (creating_stack
                        ? tr("Added High Pass as a Smart Filter")
                        : tr("Added another High Pass Smart Filter"))
                 : tr("Updated High Pass Smart Filter"))
          : (adding
                 ? (creating_stack
                        ? tr("Added Gaussian Blur as a Smart Filter")
                        : tr("Added another Gaussian Blur Smart Filter"))
                 : tr("Updated Gaussian Blur Smart Filter"));
  if (!commit_smart_filter_stack_edit(
          layer_id, std::move(candidate), std::move(entry_sources),
          undo_text, status_text)) {
    show_status_error(
        tr("This Smart Filter descriptor cannot be edited safely"));
  }
}

void MainWindow::edit_smart_filter(LayerId layer_id,
                                   std::size_t execution_index) {
  const auto* layer = has_active_document()
                          ? std::as_const(document()).find_layer(layer_id)
                          : nullptr;
  const auto* stack = layer != nullptr ? layer->smart_filter_stack() : nullptr;
  if (stack == nullptr || execution_index >= stack->entries.size()) {
    return;
  }
  const auto kind = smart_filter_dialog_kind(stack->entries[execution_index]);
  if (kind == SmartFilterKind::Adjustment) {
    edit_adjustment_smart_filter(layer_id, execution_index);
  } else if (kind == SmartFilterKind::FilterGallery) {
    show_status_error(tr("Patchy edits Filter Gallery entries that hold one effect"));
  } else if (native_smart_filter_kind_supported(kind)) {
    editable_smart_filter_dialog(layer_id, kind, execution_index);
  } else {
    show_status_error(
        tr("This Smart Filter can only be preserved, not edited"));
  }
}

void MainWindow::set_smart_filter_stack_enabled(LayerId layer_id,
                                                bool enabled) {
  if (!has_active_document() || canvas_ == nullptr) {
    return;
  }
  if (layer_id_locks_image_pixels(layer_id)) {
    show_status_error(tr("Layer pixels are locked."));
    refresh_layer_list();
    return;
  }
  auto& doc = document();
  auto* layer = doc.find_layer(layer_id);
  const auto* current = layer != nullptr ? layer->smart_filter_stack() : nullptr;
  if (layer == nullptr || current == nullptr || !current->native_shape_supported ||
      current->enabled == enabled ||
      !smart_object_lock_allows_smart_filter_edits(smart_object_lock_reason(*layer))) {
    return;
  }
  auto candidate = *current;
  candidate.enabled = enabled;
  if (smart_filter_stack_support(candidate) != SmartFilterStackSupport::Supported) {
    show_status_error(smart_filter_unmodeled_show_message());
    refresh_layer_list();
    return;
  }
  if (!commit_smart_filter_stack_edit(
          layer_id, std::move(candidate), {},
          enabled ? tr("Show Smart Filters") : tr("Hide Smart Filters"),
          enabled ? tr("Smart Filters shown") : tr("Smart Filters hidden"))) {
    show_status_error(
        tr("This Smart Filter descriptor cannot be edited safely"));
    refresh_layer_list();
  }
}

void MainWindow::set_smart_filter_enabled(LayerId layer_id,
                                          std::size_t execution_index,
                                          bool enabled) {
  if (!has_active_document() || canvas_ == nullptr) {
    return;
  }
  if (layer_id_locks_image_pixels(layer_id)) {
    show_status_error(tr("Layer pixels are locked."));
    refresh_layer_list();
    return;
  }
  auto& doc = document();
  auto* layer = doc.find_layer(layer_id);
  const auto* current = layer != nullptr ? layer->smart_filter_stack() : nullptr;
  if (layer == nullptr || current == nullptr || !current->native_shape_supported ||
      execution_index >= current->entries.size() ||
      current->entries[execution_index].enabled == enabled ||
      !smart_object_lock_allows_smart_filter_edits(smart_object_lock_reason(*layer))) {
    return;
  }
  auto candidate = *current;
  candidate.entries[execution_index].enabled = enabled;
  if (smart_filter_stack_support(candidate) != SmartFilterStackSupport::Supported) {
    show_status_error(enabled ? smart_filter_unmodeled_show_message()
                              : smart_filter_unmodeled_left_running_message());
    refresh_layer_list();
    return;
  }
  if (!commit_smart_filter_stack_edit(
          layer_id, std::move(candidate), {},
          enabled ? tr("Show Smart Filter") : tr("Hide Smart Filter"),
          enabled ? tr("Smart Filter shown") : tr("Smart Filter hidden"))) {
    show_status_error(
        tr("This Smart Filter descriptor cannot be edited safely"));
    refresh_layer_list();
  }
}

void MainWindow::set_smart_filter_mask_enabled(LayerId layer_id,
                                               bool enabled) {
  if (!has_active_document() || canvas_ == nullptr ||
      layer_id_locks_image_pixels(layer_id)) {
    return;
  }
  const auto* layer = std::as_const(document()).find_layer(layer_id);
  const auto* current = layer != nullptr ? layer->smart_filter_stack() : nullptr;
  if (current == nullptr ||
      current->support != SmartFilterStackSupport::Supported ||
      current->mask.pixels.empty() || current->mask.enabled == enabled ||
      (!smart_object_lock_reason(*layer).empty() &&
       smart_object_lock_reason(*layer) != "external")) {
    return;
  }
  auto candidate = *current;
  candidate.mask.enabled = enabled;
  if (!commit_smart_filter_stack_edit(
          layer_id, std::move(candidate), {},
          enabled ? tr("Enable Smart Filter Mask")
                  : tr("Disable Smart Filter Mask"),
          enabled ? tr("Smart Filter mask enabled")
                  : tr("Smart Filter mask disabled"))) {
    show_status_error(
        tr("This Smart Filter descriptor cannot be edited safely"));
    refresh_layer_list();
  }
}

bool MainWindow::commit_smart_filter_mask_edit(
    CanvasWidget* source_canvas, LayerId layer_id, QString undo_text,
    PixelBuffer pixels) {
  auto* target_session = session_for_canvas(source_canvas);
  if (target_session == nullptr || source_canvas == nullptr || pixels.empty() ||
      pixels.format() != PixelFormat::gray8() ||
      pixels.width() != target_session->document.width() ||
      pixels.height() != target_session->document.height()) {
    return false;
  }
  const auto* layer =
      std::as_const(target_session->document).find_layer(layer_id);
  const auto* current = layer != nullptr ? layer->smart_filter_stack() : nullptr;
  if (current == nullptr ||
      current->support != SmartFilterStackSupport::Supported ||
      current->mask.pixels.empty() ||
      (!smart_object_lock_reason(*layer).empty() &&
       smart_object_lock_reason(*layer) != "external")) {
    return false;
  }
  auto candidate = *current;
  candidate.mask.bounds = Rect::from_size(target_session->document.width(),
                                          target_session->document.height());
  candidate.mask.pixels = coverage_at_document_depth(target_session->document, std::move(pixels));
  if (!commit_smart_filter_stack_edit(
          *target_session, source_canvas, layer_id, std::move(candidate), {},
          undo_text, tr("Updated Smart Filter mask"),
          SmartFilterCacheEdit::ReplaceMask)) {
    show_status_error(
        tr("This Smart Filter mask cannot be edited safely"));
    return false;
  }
  return true;
}

void MainWindow::duplicate_smart_filter(LayerId layer_id,
                                        std::size_t execution_index) {
  if (!has_active_document()) {
    return;
  }
  const auto* layer = std::as_const(document()).find_layer(layer_id);
  const auto* current = layer != nullptr ? layer->smart_filter_stack() : nullptr;
  if (current == nullptr ||
      current->support != SmartFilterStackSupport::Supported ||
      execution_index >= current->entries.size()) {
    return;
  }
  auto candidate = *current;
  candidate.entries.insert(
      candidate.entries.begin() +
          static_cast<std::ptrdiff_t>(execution_index + 1U),
      candidate.entries[execution_index]);
  std::vector<std::optional<std::size_t>> sources;
  sources.reserve(candidate.entries.size());
  for (std::size_t index = 0; index < current->entries.size(); ++index) {
    sources.emplace_back(index);
    if (index == execution_index) {
      sources.emplace_back(index);
    }
  }
  if (!commit_smart_filter_stack_edit(
          layer_id, std::move(candidate), std::move(sources),
          tr("Duplicate Smart Filter"), tr("Duplicated Smart Filter"))) {
    show_status_error(
        tr("This Smart Filter descriptor cannot be edited safely"));
    refresh_layer_list();
  }
}

void MainWindow::move_smart_filter(LayerId layer_id,
                                   std::size_t execution_index,
                                   int visual_direction) {
  if (!has_active_document() || visual_direction == 0) {
    return;
  }
  const auto* layer = std::as_const(document()).find_layer(layer_id);
  const auto* current = layer != nullptr ? layer->smart_filter_stack() : nullptr;
  if (current == nullptr ||
      current->support != SmartFilterStackSupport::Supported ||
      execution_index >= current->entries.size()) {
    return;
  }
  const auto target = visual_direction < 0
                          ? execution_index + 1U
                          : execution_index == 0U
                                ? current->entries.size()
                                : execution_index - 1U;
  if (target >= current->entries.size()) {
    return;
  }
  auto candidate = *current;
  std::swap(candidate.entries[execution_index], candidate.entries[target]);
  std::vector<std::optional<std::size_t>> sources;
  sources.reserve(current->entries.size());
  for (std::size_t index = 0; index < current->entries.size(); ++index) {
    sources.emplace_back(index);
  }
  std::swap(sources[execution_index], sources[target]);
  if (!commit_smart_filter_stack_edit(
          layer_id, std::move(candidate), std::move(sources),
          tr("Reorder Smart Filters"), tr("Reordered Smart Filters"))) {
    show_status_error(
        tr("This Smart Filter descriptor cannot be edited safely"));
    refresh_layer_list();
  }
}

void MainWindow::delete_smart_filter(LayerId layer_id,
                                     std::size_t execution_index) {
  if (!has_active_document() || canvas_ == nullptr) {
    return;
  }
  if (layer_id_locks_image_pixels(layer_id)) {
    show_status_error(tr("Layer pixels are locked."));
    refresh_layer_list();
    return;
  }
  auto& doc = document();
  auto* layer = doc.find_layer(layer_id);
  const auto* current = layer != nullptr ? layer->smart_filter_stack() : nullptr;
  if (layer == nullptr || current == nullptr || !current->native_shape_supported ||
      execution_index >= current->entries.size() ||
      !smart_object_lock_allows_smart_filter_edits(smart_object_lock_reason(*layer))) {
    return;
  }
  if (current->entries.size() == 1U) {
    if (!commit_smart_filter_stack_edit(
            layer_id, std::nullopt, {}, tr("Delete Smart Filter"),
            tr("Deleted Smart Filter"))) {
      show_status_error(
          tr("This Smart Filter descriptor cannot be edited safely"));
      refresh_layer_list();
    }
    return;
  }

  auto candidate = *current;
  candidate.entries.erase(
      candidate.entries.begin() +
      static_cast<std::ptrdiff_t>(execution_index));
  if (smart_filter_stack_support(candidate) != SmartFilterStackSupport::Supported) {
    show_status_error(smart_filter_unmodeled_left_after_delete_message());
    refresh_layer_list();
    return;
  }
  std::vector<std::optional<std::size_t>> sources;
  sources.reserve(candidate.entries.size());
  for (std::size_t index = 0; index < current->entries.size(); ++index) {
    if (index != execution_index) {
      sources.emplace_back(index);
    }
  }
  if (!commit_smart_filter_stack_edit(
          layer_id, std::move(candidate), std::move(sources),
          tr("Delete Smart Filter"), tr("Deleted Smart Filter"))) {
    show_status_error(
        tr("This Smart Filter descriptor cannot be edited safely"));
    refresh_layer_list();
  }
}

void MainWindow::delete_smart_filter_stack(LayerId layer_id) {
  if (!has_active_document() || canvas_ == nullptr) {
    return;
  }
  if (layer_id_locks_image_pixels(layer_id)) {
    show_status_error(tr("Layer pixels are locked."));
    refresh_layer_list();
    return;
  }
  const auto* layer = std::as_const(document()).find_layer(layer_id);
  const auto* current = layer != nullptr ? layer->smart_filter_stack() : nullptr;
  if (current == nullptr || !current->native_shape_supported ||
      !smart_object_lock_allows_smart_filter_edits(smart_object_lock_reason(*layer))) {
    return;
  }
  // The whole stack goes, Photoshop's FEid cache record with it, and the layer renders
  // from its source again (GitHub issue 243).
  if (!commit_smart_filter_stack_edit(layer_id, std::nullopt, {}, tr("Delete All Smart Filters"),
                                      tr("Deleted all Smart Filters"))) {
    show_status_error(
        tr("This Smart Filter descriptor cannot be edited safely"));
    refresh_layer_list();
  }
}

bool MainWindow::prompt_rasterize_procedural_layer(LayerId layer_id,
                                                  const QString& operation_name,
                                                  bool offer_convert_to_smart_object) {
  auto& doc = document();
  const auto* layer = std::as_const(doc).find_layer(layer_id);
  if (layer == nullptr) {
    return false;
  }
  if (layer_is_adjustment_placeholder(*layer)) {
    show_status_error(adjustment_placeholder_pixels_message());
    return false;
  }
  const bool text = layer_is_text(*layer);
  const bool shape = !text && layer_is_vector_shape(*layer);
  if (!text && !shape) {
    // Plain pixel layers proceed; smart objects keep their own routing.
    return true;
  }
  if (layer_id_locks_image_pixels(layer_id)) {
    show_status_error(tr("Layer pixels are locked."));
    return false;
  }
  if (cli_automation_mode_) {
    // A prompt would block unattended runs, so CLI automation refuses with a
    // status message instead of prompting.
    show_status_error(
        tr("Rasterize Text, Smart Object, and Shape layers before editing their pixels"));
    return false;
  }
  // Commit any in-progress inline text editing before deciding the layer's fate.
  finish_active_text_editor();
  layer = std::as_const(doc).find_layer(layer_id);
  if (layer == nullptr) {
    return false;
  }
  const auto layer_name = QString::fromStdString(layer->name());

  QMessageBox box(this);
  box.setObjectName(QStringLiteral("rasterizeOrConvertMessageBox"));
  box.setIcon(QMessageBox::Warning);
  box.setWindowTitle(offer_convert_to_smart_object ? tr("Rasterize or Convert Layer?")
                                                   : tr("Rasterize Layer?"));
  box.setText(text ? tr("\"%1\" is a text layer: its pixels are re-created from the text, so "
                        "changes made by %2 would be lost on the next text edit.")
                         .arg(layer_name, operation_name)
                   : tr("\"%1\" is a shape layer: its pixels are re-created from the shape, so "
                        "changes made by %2 would be lost on the next shape edit.")
                         .arg(layer_name, operation_name));
  if (offer_convert_to_smart_object) {
    box.setInformativeText(
        text ? tr("Convert the layer to a smart object to keep the text editable, or rasterize "
                  "it into plain pixels. Rasterized text can't be edited again.")
             : tr("Convert the layer to a smart object to keep the shape editable, or rasterize "
                  "it into plain pixels. A rasterized shape can't be edited as a vector again."));
  } else {
    box.setInformativeText(
        text ? tr("Rasterize the layer into plain pixels to use %1. Rasterized text can't be "
                  "edited again.")
                   .arg(operation_name)
             : tr("Rasterize the layer into plain pixels to use %1. A rasterized shape can't be "
                  "edited as a vector again.")
                   .arg(operation_name));
  }
  QPushButton* convert_button =
      offer_convert_to_smart_object
          ? box.addButton(tr("Convert To Smart Object"), QMessageBox::AcceptRole)
          : nullptr;
  auto* rasterize_button = box.addButton(tr("Rasterize"), QMessageBox::DestructiveRole);
  auto* cancel_button = box.addButton(QMessageBox::Cancel);
  box.setDefaultButton(convert_button != nullptr ? convert_button : cancel_button);
  exec_dialog(box);
  if (box.clickedButton() == nullptr || box.clickedButton() == cancel_button) {
    statusBar()->showMessage(tr("Cancelled %1").arg(operation_name));
    return false;
  }
  if (box.clickedButton() == rasterize_button) {
    rasterize_layer_ids({layer_id});
    const auto* rasterized = std::as_const(doc).find_layer(layer_id);
    return rasterized != nullptr && !layer_pixels_are_procedural(*rasterized);
  }
  if (!convert_layers_to_smart_object({layer_id})) {
    return false;
  }
  const auto* converted = std::as_const(doc).find_layer(layer_id);
  return converted != nullptr && layer_is_smart_object(*converted);
}

void MainWindow::apply_filter(const QString& identifier, const FilterInvocation* repeat) {
  // GEGL filters (docs/gegl-filters.md) run from their own registry, held for the whole
  // run: a rescan may replace it meanwhile. The web build has no GEGL.
#ifndef Q_OS_WASM
  const auto gegl_registry = gegl_filter_registry_for(identifier);
#else
  const std::shared_ptr<const FilterRegistry> gegl_registry;
#endif
  const FilterRegistry& registry = gegl_registry != nullptr ? *gegl_registry : filters_;
  if (canvas_ != nullptr && canvas_->quick_mask_active()) {
    show_status_error(
        tr("Filters are unavailable in Quick Mask mode"));
    return;
  }
  if (canvas_ != nullptr && identifier == QLatin1String("patchy.filters.invert") &&
      canvas_->layer_edit_target() != CanvasWidget::LayerEditTarget::Content) {
    invert_edit_target();  // never the pixels behind a targeted mask or channel
    return;
  }
  if (canvas_ != nullptr &&
      (canvas_->layer_edit_target() == CanvasWidget::LayerEditTarget::DocumentChannel ||
       CanvasWidget::is_component_preview(canvas_->layer_edit_target()))) {
    show_status_error(tr("Filters are unavailable while viewing a document channel"));
    return;
  }
  auto& doc = document();
  select_only_layer_if_none_active();
  auto active = doc.active_layer_id();
  if (!active.has_value()) {
    const auto* named = registry.find(identifier.toStdString());
    show_select_layer_first(named != nullptr ? filter_display_name(*named) : tr("Filter"));
    return;
  }
  auto* layer = doc.find_layer(*active);
  if (layer == nullptr || layer->kind() != LayerKind::Pixel ||
      std::as_const(*layer).pixels().format().channels < 3) {
    show_status_error(tr("Select an editable RGB pixel layer"));
    return;
  }
  // 16/32-bit layers run the filter at their depth (docs/high-bit-depth.md); a
  // 32-bit document offers only the filters that mean the same on linear light.
  if (deep_filter_support(identifier.toStdString(),
                          std::as_const(*layer).pixels().format().bit_depth) ==
      DeepFilterSupport::Unsupported) {
    show_status_error(tr("This filter is not available in 32-bit documents"));
    return;
  }
  if (layer_id_locks_image_pixels(*active)) {
    show_status_error(tr("Layer pixels are locked."));
    return;
  }
  if (const auto* gate_filter = registry.find(identifier.toStdString());
      gate_filter != nullptr) {
    // Text/shape layers must rasterize or become a smart object first. Convert
    // is offered only when the follow-on path can succeed: the filter has a
    // native Smart Filter mapping and the document fits the editable-mask cap.
    const bool offer_convert =
        native_smart_filter_kind_for(identifier.toStdString()).has_value() &&
        smart_filter_mask_document_editing_supported(doc.width(), doc.height());
    if (!prompt_rasterize_procedural_layer(*active, filter_display_name(*gate_filter),
                                           offer_convert)) {
      return;
    }
    layer = doc.find_layer(*active);
    if (layer == nullptr) {
      return;
    }
  }
  bool rasterize_smart_object_for_filter = false;
  if (layer_is_smart_object(*layer)) {
    const auto lock = smart_object_lock_reason(*layer);
    if ((!lock.empty() && lock != "external") ||
        (layer->smart_filter_stack() != nullptr &&
         layer->smart_filter_stack()->support !=
             SmartFilterStackSupport::Supported)) {
      show_status_error(
          tr("This Smart Object can only preserve its imported filters"));
      return;
    }
    if (const auto native_kind =
            native_smart_filter_kind_for(identifier.toStdString());
        native_kind.has_value()) {
      editable_smart_filter_dialog(*active, *native_kind);
      return;
    }
    // No native mapping. Image > Adjustments stay hard-gated (the
    // native-integrity rules in docs/smart-objects.md); Filter-menu effects
    // offer the gallery's all-or-nothing rasterization prompt instead of a
    // dead-end status message.
    const auto* unsupported_filter = registry.find(identifier.toStdString());
    if (unsupported_filter == nullptr ||
        is_adjustment_only_filter(*unsupported_filter)) {
      show_status_error(
          tr("This filter is not currently editable as a Smart Filter"));
      return;
    }
    const auto unsupported_name = filter_display_name(*unsupported_filter);
    const auto answer = show_warning_message(
        this, tr("Rasterize Smart Object?"),
        tr("%1 has no editable Photoshop Smart Filter mapping. Rasterize the "
           "Smart Object and apply the filter destructively?")
            .arg(unsupported_name),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel,
        QStringLiteral("filterRasterizeMessageBox"));
    if (answer != QMessageBox::Yes) {
      statusBar()->showMessage(tr("Cancelled %1").arg(unsupported_name));
      return;
    }
    rasterize_smart_object_for_filter = true;
  }
  try {
    const auto identifier_text = identifier.toStdString();
    const auto* filter = registry.find(identifier_text);
    if (filter == nullptr) {
      throw std::invalid_argument("Unknown filter identifier");
    }
    const auto display_name = filter_display_name(*filter);
    auto dialog_spec = filter_dialog_spec_for(*filter);
#ifndef Q_OS_WASM
    add_gegl_filter_credit(identifier, dialog_spec);
#endif
    // The selection may change while the settings dialog is open (local-028): the
    // preview reads it when each render starts, and Apply reads it again below.
    auto selection = filter_selection(*canvas_);
    auto live_selection = std::make_shared<FilterSelection>(selection);
    const auto bounds = layer->bounds();
    auto original_pixels =
        std::make_shared<const PixelBuffer>(std::as_const(*layer).pixels());
    // Canvas-filling filters (Clouds) render across the whole document, so
    // they draw from the layer embedded in a document-wide transparent buffer.
    // `original_pixels`/`bounds` stay pristine for Cancel and restore paths.
    auto source_pixels = original_pixels;
    Rect source_bounds = bounds;
    if (filter->catalog.fills_entire_canvas &&
        !layer_id_locks_transparent_pixels(*active)) {
      const auto canvas_bounds = Rect::from_size(doc.width(), doc.height());
      if (auto embedded = make_canvas_filling_filter_source(*original_pixels,
                                                            bounds,
                                                            canvas_bounds);
          embedded.has_value()) {
        source_bounds = embedded->bounds;
        source_pixels =
            std::make_shared<const PixelBuffer>(std::move(embedded->pixels));
      }
    }
    const bool embedded_source = source_pixels != original_pixels;
    // Tracks the bounds the layer currently shows in the preview. Blur-family
    // filters grow the layer, so each swap must repaint the union of the previous
    // and new bounds to erase any stale halo left behind when the layer shrinks.
    auto last_preview_bounds = std::make_shared<Rect>(bounds);
    const auto foreground_color = canvas_->primary_color();
    const auto background_color = canvas_->secondary_color();
    const auto to_rgb = [](const QColor& color) {
      return RgbColor{static_cast<std::uint8_t>(color.red()), static_cast<std::uint8_t>(color.green()),
                      static_cast<std::uint8_t>(color.blue())};
    };
    auto initial_invocation = registry.default_invocation(identifier_text, to_rgb(foreground_color),
                                                          to_rgb(background_color));
    // Flame's Follow Path runs along the Paths panel's path, flattened into the
    // pixels of the buffer the filter renders (docs/stylize-render-filters.md).
    const auto follows_path = [](const FilterInvocation& invocation) {
      const auto mode = invocation.parameters.find("mode");
      const auto* value = mode == invocation.parameters.end() ? nullptr : std::get_if<std::string>(&mode->second);
      return value != nullptr && *value == "follow_path";
    };
    std::vector<FilterGuidePolyline> guide_paths;
    std::function<QString(const FilterInvocation&)> dialog_notice;
    const auto is_flame = identifier_text == "patchy.filters.flame";
    if (is_flame) {
      if (const auto* guide = resolved_panel_path(); guide != nullptr && !guide->empty()) {
        for (const auto& polyline : stroke_polylines_for_path(*guide)) {
          FilterGuidePolyline points;
          points.reserve(polyline.size());
          for (const auto& point : polyline) {
            points.push_back({point.x() - static_cast<double>(source_bounds.x),
                              point.y() - static_cast<double>(source_bounds.y)});
          }
          if (points.size() >= 2U) {
            guide_paths.push_back(std::move(points));
          }
        }
      }
      initial_invocation.guide_paths = guide_paths;
      dialog_notice = [follows_path, has_path = !guide_paths.empty()](const FilterInvocation& invocation) {
        return follows_path(invocation) && !has_path
                   ? MainWindow::tr("Follow Path needs a path. Select one in the Paths panel (or make one "
                                    "with Make Work Path from Selection), then choose Flame again.")
                   : QString();
      };
    }
    // The autos apply immediately at the catalog defaults; every other filter
    // gathers its settings (and drives the canvas preview) through the dialog.
    // The preview machinery must stay inside the dialog branch: the state's
    // start callback holds a self shared_ptr cycle that only
    // close_async_pixel_preview breaks.
    std::optional<FilterInvocation> applied_settings;
    if (repeat != nullptr) {
      // Last Filter: the remembered settings, with today's colors like a fresh run.
      applied_settings = *repeat;
      applied_settings->foreground = initial_invocation.foreground;
      applied_settings->background = initial_invocation.background;
      applied_settings->guide_paths = guide_paths;
    } else if (filter_applies_without_settings_dialog(identifier_text) ||
               (gegl_registry != nullptr && filter->catalog.parameters.empty())) {
      applied_settings = std::move(initial_invocation);
    } else {
      auto preview_registry = std::make_shared<FilterRegistry>(registry);
      auto preview_state = std::make_shared<AsyncPixelPreviewState<FilterPreviewSettings>>();
      preview_state->start =
          [this, preview_state, active, original_pixels, last_preview_bounds, live_selection, bounds,
           source_pixels, source_bounds, embedded_source,
           preview_registry](const FilterPreviewSettings& settings) {
            if (!settings.preview_enabled) {
              preview_state->pending.reset();
              ++preview_state->generation;
              if (auto* preview_layer = document().find_layer(*active); preview_layer != nullptr) {
                set_layer_pixels_preserving_origin(*preview_layer, *original_pixels, bounds);
                if (canvas_ != nullptr) {
                  canvas_->document_changed(to_qrect(*last_preview_bounds).united(to_qrect(bounds)));
                }
                *last_preview_bounds = bounds;
              }
              return;
            }

            preview_state->in_flight = true;
            const auto generation = ++preview_state->generation;
            auto result_bounds = std::make_shared<Rect>(source_bounds);
            auto* app = QCoreApplication::instance();
            auto window = QPointer<MainWindow>(this);
            if (canvas_ != nullptr) {
              canvas_->begin_preview_render();
            }
            const auto selection = *live_selection;
            run_tracked_background_worker([app, window, preview_state, generation, result_bounds, last_preview_bounds,
                         selection, bounds, source_pixels, source_bounds, embedded_source, settings,
                         preview_registry, active] {
              auto result = std::make_shared<PixelBuffer>();
              auto error = std::make_shared<QString>();
              try {
                *result = build_filter_preview_pixels(*source_pixels, selection, source_bounds, *preview_registry,
                                                      settings, nullptr, &*result_bounds);
                if (embedded_source) {
                  *result_bounds = trim_transparent_border(*result, *result_bounds, bounds);
                }
              } catch (const std::exception& caught) {
                *error = QString::fromUtf8(caught.what());
              }
              if (app == nullptr) {
                return;
              }
              QMetaObject::invokeMethod(
                  app,
                  [window, preview_state, generation, active, result_bounds, last_preview_bounds, result,
                   error]() mutable {
                    preview_state->in_flight = false;
                    if (window != nullptr && window->canvas_ != nullptr) {
                      window->canvas_->end_preview_render();
                    }
                    // Lands even when a newer request waits (GitHub #601; see
                    // make_destructive_adjustment_preview_state).
                    if (!preview_state->closed && generation == preview_state->generation && window != nullptr) {
                      if (error->isEmpty()) {
                        if (auto* layer = window->document().find_layer(*active); layer != nullptr) {
                          set_layer_pixels_with_bounds(*layer, std::move(*result), *result_bounds);
                          if (window->canvas_ != nullptr) {
                            window->canvas_->document_changed(
                                to_qrect(*last_preview_bounds).united(to_qrect(*result_bounds)));
                          }
                          *last_preview_bounds = *result_bounds;
                        }
                      } else {
                        window->show_status_error(
                            MainWindow::tr("Filter preview failed: %1").arg(*error));
                      }
                    }
                    if (!preview_state->closed && preview_state->pending.has_value() && preview_state->start) {
                      auto next = *preview_state->pending;
                      preview_state->pending.reset();
                      preview_state->start(next);
                    }
                  },
                  Qt::QueuedConnection);
            });
          };
      const auto preview_changed = [preview_state](FilterPreviewSettings settings) {
        enqueue_async_pixel_preview(preview_state, std::move(settings), !settings.preview_enabled);
      };

      // The selection stays editable while the dialog is open (local-028; "Selection
      // edits under a filter dialog" in docs/selection-tools.md). A change re-renders
      // both previews once the gesture is over; a pixel-reading selection command first
      // gets the unfiltered layer back, and the refresh timer brings the preview back
      // even when that command changes nothing.
      FilterDialogSelectionLink selection_link;
      QTimer selection_refresh;
      selection_refresh.setSingleShot(true);
      // Long enough that a run of arrow nudges re-renders once, at its end.
      constexpr int kSelectionPreviewRefreshMs = 120;
      selection_refresh.setInterval(kSelectionPreviewRefreshMs);
      connect(&selection_refresh, &QTimer::timeout, this, [this, &selection_refresh, &selection_link, live_selection] {
        if (canvas_ == nullptr) {
          return;
        }
        if (canvas_->pointer_gesture_active() || canvas_->magnetic_lasso_active() ||
            canvas_->polygon_lasso_active()) {
          selection_refresh.start();
          return;
        }
        *live_selection = filter_selection(*canvas_);
        if (selection_link.selection_changed) {
          auto selection_changed = selection_link.selection_changed;
          selection_changed(*live_selection);
        }
      });
      PreviewSelectionSession selection_session;
      selection_session.layer_id = *active;
      selection_session.original = *layer;
      selection_session.show_original = [preview_state, &selection_refresh] {
        // The preview-off request restores the pristine pixels and drops any render
        // still in flight (generation bump).
        if (preview_state->start) {
          auto start = preview_state->start;
          start(FilterPreviewSettings{false, {}});
        }
        selection_refresh.start();
      };
      selection_session.selection_changed = [&selection_refresh] { selection_refresh.start(); };
      preview_selection_session_ = &selection_session;
      const auto end_selection_session = qScopeGuard([this, &selection_refresh] {
        selection_refresh.stop();
        preview_selection_session_ = nullptr;
        update_document_action_state();
      });
      auto preview_edit_lock = lock_preview_dialog_edits();
      auto preview_cleanup = qScopeGuard([this, &doc, preview_state, original = *layer] {
        close_async_pixel_preview(preview_state);
        if (auto* target = doc.find_layer(original.id()); target != nullptr) {
          *target = original;
          canvas_->document_changed();
        }
      });
      FilterDialogPreviewSource dialog_preview_source{
          source_pixels.get(), source_bounds, selection, &registry};
      // Owned too, so the dialog's 100% preview can render the visible area at full size
      // on a worker that may outlive the dialog (GitHub issue 846).
      dialog_preview_source.shared_pixels = source_pixels;
      // The dialog opens with what the user last applied in it (GitHub issue 846): the
      // remembered parameters over the catalog defaults, today's colors and path kept.
      auto settings =
          request_filter_settings(this, dialog_spec, preview_changed,
                                  remembered_filter_settings(dialog_spec, std::move(initial_invocation)),
                                  &dialog_preview_source, nullptr, dialog_notice, &selection_link);
      selection_refresh.stop();
      close_async_pixel_preview(preview_state);
      layer = doc.find_layer(*active);
      if (layer == nullptr) {
        return;
      }
      set_layer_pixels_preserving_origin(*layer, *original_pixels, bounds);
      canvas_->document_changed(to_qrect(*last_preview_bounds).united(to_qrect(bounds)));
      *last_preview_bounds = bounds;
      preview_cleanup.dismiss();
      preview_edit_lock.release();
      if (!settings.has_value()) {
        statusBar()->showMessage(tr("Cancelled %1").arg(display_name));
        return;
      }
      remember_filter_settings(dialog_spec, *settings);
      applied_settings = std::move(settings);
      // OK applies inside the selection as it is now.
      selection = filter_selection(*canvas_);
    }
    if (is_flame && guide_paths.empty() && follows_path(*applied_settings)) {
      show_status_error(tr("Follow Path needs a selected path"));
      return;
    }

    if (canvas_ != nullptr) {
      canvas_->begin_processing_operation();
    }
    const auto finish_processing = qScopeGuard([this] {
      if (canvas_ != nullptr) {
        canvas_->end_processing_operation();
      }
    });
    QProgressDialog progress(tr("Applying %1...").arg(display_name), tr("Cancel"), 0, 100, this);
    progress.setObjectName(QStringLiteral("filterProgressDialog"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(kFilterProgressMinimumDurationMs);
    remember_dialog_position(progress);
    progress.setValue(0);
    PixelBuffer final_pixels;
    Rect final_bounds = source_bounds;
    try {
      run_filter_compute_with_progress(
          progress,
          [display_name](const QString& detail) {
            return tr("Applying %1...\n%2").arg(display_name, detail);
          },
          [this] {
            if (canvas_ != nullptr) {
              canvas_->tick_processing_operation();
            }
          },
          [&](FilterProgress& filter_progress) {
            final_pixels = build_filter_preview_pixels(*source_pixels, selection, source_bounds, registry,
                                                       FilterPreviewSettings{true, *applied_settings},
                                                       &filter_progress, &final_bounds);
            if (embedded_source) {
              final_bounds = trim_transparent_border(final_pixels, final_bounds, bounds);
            }
          });
      progress.setValue(100);
    } catch (const FilterCancelled&) {
      layer = doc.find_layer(*active);
      if (layer != nullptr) {
        set_layer_pixels_preserving_origin(*layer, *original_pixels, bounds);
        canvas_->document_changed(to_qrect(*last_preview_bounds).united(to_qrect(bounds)));
        *last_preview_bounds = bounds;
      }
      statusBar()->showMessage(tr("Cancelled %1").arg(display_name));
      return;
    }
    if (!is_adjustment_only_filter(*filter)) {
      // A completed run (changed pixels or not) is what Last Filter runs again.
      last_filter_ = LastFilter{};
      last_filter_.kind = LastFilter::Kind::Catalog;
      last_filter_.name = display_name;
      last_filter_.invocation = *applied_settings;
      update_last_filter_action();
    }
    if (pixel_buffers_equal(final_pixels, *original_pixels)) {
      statusBar()->showMessage(tr("%1 made no changes").arg(display_name));
      return;
    }

    push_undo_snapshot(tr("Filter: %1").arg(display_name));
    layer = doc.find_layer(*active);
    if (layer == nullptr) {
      return;
    }
    if (rasterize_smart_object_for_filter) {
      strip_layer_smart_object_data(doc, *layer);
    }
    set_layer_pixels_with_bounds(*layer, std::move(final_pixels), final_bounds);
    if (rasterize_smart_object_for_filter) {
      refresh_layer_list();
      refresh_layer_controls();
    }
    canvas_->document_changed(to_qrect(*last_preview_bounds).united(to_qrect(final_bounds)));
    statusBar()->showMessage(
        rasterize_smart_object_for_filter
            ? tr("Rasterized Smart Object and applied %1").arg(display_name)
            : tr("Applied %1").arg(display_name));
  } catch (const std::exception& error) {
    if (active.has_value()) {
      if (auto* restore_layer = doc.find_layer(*active); restore_layer != nullptr) {
        canvas_->document_changed(to_qrect(restore_layer->bounds()));
      }
    }
    show_critical_message(this, tr("Filter failed"), translate_data_text(error.what()),
                          QStringLiteral("filterFailedMessageBox"));
  }
}

void MainWindow::apply_last_filter() {
  if (!has_active_document() || canvas_ == nullptr || preview_dialog_edit_locked()) {
    return;
  }
  // Copied first: the run records itself as the last filter again.
  const auto last = last_filter_;
  switch (last.kind) {
    case LastFilter::Kind::None:
      return;
    case LastFilter::Kind::Catalog:
      apply_filter(QString::fromStdString(last.invocation.filter_id), &last.invocation);
      return;
    case LastFilter::Kind::Gallery:
      visual_filter_gallery_dialog(&last.recipe);
      return;
    case LastFilter::Kind::Gmic:
      apply_gmic_filter(last.gmic_id, last.gmic_values, last.gmic_input_mode);
      return;
    case LastFilter::Kind::Plugin: {
      const auto* entry = find_legacy_plugin(last.plugin_id);
      if (entry == nullptr || !entry->probe.supported) {
        show_status_error(tr("The last plug-in is no longer available"));
        return;
      }
      run_legacy_plugin(QString::fromStdString(last.plugin_id), /*show_dialog=*/false);
      return;
    }
  }
}

void MainWindow::update_last_filter_action() {
  if (last_filter_action_ == nullptr) {
    return;
  }
  const bool recorded = last_filter_.kind != LastFilter::Kind::None;
  //: Filter menu; %1 is the filter that ran last. Runs it again with the same settings, no dialog.
  last_filter_action_->setText(recorded ? tr("Last Filter: %1").arg(escape_qaction_ampersands(last_filter_.name))
                                        : tr("Last Filter"));
  last_filter_action_->setEnabled(recorded && has_active_document() && !preview_dialog_edit_locked());
  refresh_action_tooltip(last_filter_action_);
}

void MainWindow::auto_all_adjustments() {
  if (canvas_ != nullptr && canvas_->quick_mask_active()) {
    show_status_error(
        tr("Filters are unavailable in Quick Mask mode"));
    return;
  }
  if (canvas_ != nullptr &&
      (canvas_->layer_edit_target() == CanvasWidget::LayerEditTarget::DocumentChannel ||
       CanvasWidget::is_component_preview(canvas_->layer_edit_target()))) {
    show_status_error(tr("Filters are unavailable while viewing a document channel"));
    return;
  }
  auto& doc = document();
  select_only_layer_if_none_active();
  const auto active = doc.active_layer_id();
  if (!active.has_value()) {
    show_select_layer_first(tr("Auto All"));
    return;
  }
  auto* layer = doc.find_layer(*active);
  const auto auto_all_layer = [](const Layer* candidate) {
    return editable_rgb_layer_any_depth(candidate) &&
           std::as_const(*candidate).pixels().format().bit_depth != BitDepth::Float32;
  };
  if (!auto_all_layer(layer)) {
    show_status_error(tr("Select an editable RGB pixel layer"));
    return;
  }
  if (layer_id_locks_image_pixels(*active)) {
    show_status_error(tr("Layer pixels are locked."));
    return;
  }
  const auto display_name = tr("Auto All");
  if (!prompt_rasterize_procedural_layer(*active, display_name, false)) {
    return;
  }
  layer = doc.find_layer(*active);
  if (!auto_all_layer(layer)) {
    show_status_error(tr("Select an editable RGB pixel layer"));
    return;
  }
  if (layer_is_smart_object(*layer)) {
    show_status_error(tr(
        "Rasterize the Smart Object before applying destructive filters or adjustments"));
    return;
  }
  const auto active_id = *active;
  const auto bounds = layer->bounds();
  auto original_pixels =
      std::make_shared<const PixelBuffer>(std::as_const(*layer).pixels());
  const auto selection = filter_selection(*canvas_);

  const auto to_rgb = [](const QColor& color) {
    return RgbColor{static_cast<std::uint8_t>(color.red()), static_cast<std::uint8_t>(color.green()),
                    static_cast<std::uint8_t>(color.blue())};
  };
  const auto foreground = to_rgb(canvas_->primary_color());
  const auto background = to_rgb(canvas_->secondary_color());
  // One three-entry recipe pass: whole-layer analysis chains across the
  // entries and outside-selection pixels restore once at the end, matching a
  // gallery recipe of the three autos.
  FilterRecipe recipe;
  for (const auto* id : {"patchy.filters.auto_tone", "patchy.filters.auto_contrast",
                         "patchy.filters.auto_color"}) {
    FilterRecipeEntry entry;
    entry.invocation = filters_.default_invocation(id, foreground, background);
    recipe.entries.push_back(std::move(entry));
  }

  if (canvas_ != nullptr) {
    canvas_->begin_processing_operation();
  }
  const auto finish_processing = qScopeGuard([this] {
    if (canvas_ != nullptr) {
      canvas_->end_processing_operation();
    }
  });
  QProgressDialog progress(tr("Applying %1...").arg(display_name), tr("Cancel"), 0, 100, this);
  progress.setObjectName(QStringLiteral("adjustmentProgressDialog"));
  progress.setWindowModality(Qt::WindowModal);
  progress.setMinimumDuration(kFilterProgressMinimumDurationMs);
  remember_dialog_position(progress);
  progress.setValue(0);
  PixelBuffer final_pixels;
  try {
    run_filter_compute_with_progress(
        progress,
        [display_name](const QString& detail) { return tr("Applying %1...\n%2").arg(display_name, detail); },
        [this] {
          if (canvas_ != nullptr) {
            canvas_->tick_processing_operation();
          }
        },
        [&](FilterProgress& filter_progress) {
          final_pixels = build_filter_preview_pixels(*original_pixels, selection, bounds, filters_, recipe,
                                                     &filter_progress, nullptr);
        });
    progress.setValue(100);
  } catch (const FilterCancelled&) {
    statusBar()->showMessage(tr("Cancelled %1").arg(display_name));
    return;
  }
  if (pixel_buffers_equal(final_pixels, *original_pixels)) {
    statusBar()->showMessage(tr("%1 made no changes").arg(display_name));
    return;
  }
  push_undo_snapshot(display_name);
  layer = doc.find_layer(active_id);
  if (layer == nullptr) {
    return;
  }
  set_layer_pixels_preserving_origin(*layer, std::move(final_pixels), bounds);
  canvas_->document_changed(to_qrect(bounds));
  statusBar()->showMessage(tr("Applied %1").arg(display_name));
}

void MainWindow::liquify_dialog() {
  if (!has_active_document()) {
    return;
  }
  if (canvas_ != nullptr && canvas_->quick_mask_active()) {
    show_status_error(
        tr("Liquify is unavailable in Quick Mask mode"));
    return;
  }
  if (canvas_ != nullptr &&
      (canvas_->layer_edit_target() ==
           CanvasWidget::LayerEditTarget::DocumentChannel ||
       CanvasWidget::is_component_preview(canvas_->layer_edit_target()))) {
    show_status_error(
        tr("Liquify is unavailable while viewing a document channel"));
    return;
  }

  auto& doc = document();
  select_only_layer_if_none_active();
  const auto active = doc.active_layer_id();
  if (!active.has_value()) {
    show_select_layer_first(tr("Liquify"));
    return;
  }
  const auto& read_only_doc = std::as_const(doc);
  const auto* source_layer = read_only_doc.find_layer(*active);
  const auto liquify_layer = [](const Layer* candidate) {
    return editable_rgb_layer_any_depth(candidate) &&
           std::as_const(*candidate).pixels().format().bit_depth != BitDepth::Float32;
  };
  if (!liquify_layer(source_layer)) {
    show_status_error(tr("Select an editable RGB pixel layer"));
    return;
  }
  if (layer_is_smart_object(*source_layer)) {
    show_status_error(
        tr("Rasterize the Smart Object before using Liquify"));
    return;
  }
  if (layer_id_locks_image_pixels(*active)) {
    show_status_error(tr("Layer pixels are locked."));
    return;
  }
  // Liquify refuses smart objects, so only Rasterize is offered on text/shape.
  if (!prompt_rasterize_procedural_layer(*active, tr("Liquify"), false)) {
    return;
  }
  source_layer = read_only_doc.find_layer(*active);
  if (!liquify_layer(source_layer)) {
    show_status_error(tr("Select an editable RGB pixel layer"));
    return;
  }

  const auto original_pixels = source_layer->pixels();
  const auto bounds = source_layer->bounds();
  const auto selection = filter_selection(*canvas_);
  // A 16-bit layer is warped on its 8-bit copy and the change folded back at depth
  // (docs/high-bit-depth.md).
  const auto deep_source = original_pixels.format().bit_depth != BitDepth::UInt8;
  const auto dialog_pixels =
      deep_source ? convert_pixel_buffer_depth(original_pixels, BitDepth::UInt8, SampleKind::Color)
                  : original_pixels;
  // The workspace zooms and pans by the canvas's own wheel and Zoom tool settings.
  const CanvasNavigation navigation{canvas_->wheel_zooms(), canvas_->scroll_device(), canvas_->zoom_scrubby()};
  const auto mesh =
      request_liquify(this, dialog_pixels, bounds, selection, document_field_units().ppi, navigation);
  if (!mesh.has_value()) {
    statusBar()->showMessage(tr("Cancelled Liquify"));
    return;
  }
  if (mesh->is_identity()) {
    statusBar()->showMessage(tr("Liquify made no changes"));
    return;
  }

  canvas_->begin_processing_operation();
  const auto finish_processing = qScopeGuard([this] {
    if (canvas_ != nullptr) {
      canvas_->end_processing_operation();
    }
  });
  QProgressDialog progress(tr("Applying Liquify..."), tr("Cancel"), 0, 100,
                           this);
  progress.setObjectName(QStringLiteral("liquifyProgressDialog"));
  progress.setWindowModality(Qt::WindowModal);
  progress.setMinimumDuration(kFilterProgressMinimumDurationMs);
  remember_dialog_position(progress);
  std::optional<PixelBuffer> rendered;
  run_filter_compute_with_progress(
      progress, [](const QString&) { return tr("Applying Liquify..."); },
      [this] {
        if (canvas_ != nullptr) {
          canvas_->tick_processing_operation();
        }
      },
      [&](FilterProgress& filter_progress) {
        const auto update = [&filter_progress](int completed, int total) {
          return filter_progress.update(completed, total, FilterProgressStage::Distorting);
        };
        if (!deep_source) {
          rendered = mesh->render(original_pixels, update);
          return;
        }
        auto deep = original_pixels;
        bool cancelled = false;
        apply_eight_bit_edit_at_depth(deep, [&](PixelBuffer& narrowed) {
          auto warped = mesh->render(narrowed, update);
          if (warped.has_value()) {
            narrowed = std::move(*warped);
          } else {
            cancelled = true;
          }
        });
        if (!cancelled) {
          rendered = std::move(deep);
        }
      });
  if (!rendered.has_value()) {
    statusBar()->showMessage(tr("Cancelled Liquify"));
    return;
  }

  if (!selection.isEmpty()) {
    const auto bytes_per_pixel_value =
        static_cast<std::size_t>(bytes_per_pixel(rendered->format()));
    // Restore unselected spans in one region walk. Per-pixel QRegion::contains
    // makes a fragmented wand selection multiply the entire layer's work.
    const auto outside = QRegion(to_qrect(bounds)).subtracted(selection);
    for (const auto& rect : outside) {
      const auto local = rect.translated(-bounds.x, -bounds.y);
      for (int y = local.top(); y <= local.bottom(); ++y) {
        std::copy_n(original_pixels.pixel(local.left(), y),
                    static_cast<std::size_t>(local.width()) * bytes_per_pixel_value,
                    rendered->pixel(local.left(), y));
      }
    }
    blend_by_selection_coverage(*rendered, original_pixels, bounds, selection);
  }
  if (pixel_buffers_equal(*rendered, original_pixels)) {
    statusBar()->showMessage(tr("Liquify made no changes"));
    return;
  }

  push_undo_snapshot(tr("Liquify"));
  auto* layer = doc.find_layer(*active);
  if (layer == nullptr) {
    return;
  }
  set_layer_pixels_preserving_origin(*layer, std::move(*rendered), bounds);
  canvas_->document_changed(to_qrect(bounds));
  schedule_palette_compliance_check();
  statusBar()->showMessage(tr("Applied Liquify"));
}

void MainWindow::visual_filter_gallery_dialog(const FilterRecipe* repeat) {
  if (canvas_ != nullptr && canvas_->quick_mask_active()) {
    show_status_error(
        tr("Filters are unavailable in Quick Mask mode"));
    return;
  }
  if (canvas_ != nullptr &&
      (canvas_->layer_edit_target() == CanvasWidget::LayerEditTarget::DocumentChannel ||
       CanvasWidget::is_component_preview(canvas_->layer_edit_target()))) {
    show_status_error(tr("Filters are unavailable while viewing a document channel"));
    return;
  }

  auto* target_session = active_session();
  if (target_session == nullptr || target_session->canvas == nullptr) {
    return;
  }
  select_only_layer_if_none_active();
  const auto active = target_session->document.active_layer_id();
  if (!active.has_value()) {
    show_select_layer_first(tr("Filter Gallery"));
    return;
  }
  // Reads through the const layer are important here: mutable Layer accessors
  // bump content revisions on access, which would dirty render caches even when
  // the user only opened and cancelled the gallery.
  const auto& source_document = std::as_const(target_session->document);
  const auto* source_layer = source_document.find_layer(*active);
  // 16-bit layers run the Look at depth (docs/high-bit-depth.md); 32-bit documents
  // do not offer the gallery.
  const auto gallery_layer = [](const Layer* candidate) {
    return editable_rgb_layer_any_depth(candidate) &&
           std::as_const(*candidate).pixels().format().bit_depth != BitDepth::Float32;
  };
  if (!gallery_layer(source_layer)) {
    show_status_error(tr("Select an editable RGB pixel layer"));
    return;
  }
  // Text/shape layers must rasterize or become a smart object first; the
  // gallery handles smart objects fully, so Convert is offered whenever the
  // document fits the editable Smart Filter mask cap.
  if (!prompt_rasterize_procedural_layer(
          *active, tr("Filter Gallery"),
          smart_filter_mask_document_editing_supported(source_document.width(),
                                                       source_document.height()))) {
    return;
  }
  source_layer = source_document.find_layer(*active);
  if (!gallery_layer(source_layer)) {
    show_status_error(tr("Select an editable RGB pixel layer"));
    return;
  }
  const bool smart_object_target = layer_is_smart_object(*source_layer);
  if (smart_object_target) {
    const auto lock = smart_object_lock_reason(*source_layer);
    const auto* stack = source_layer->smart_filter_stack();
    const auto document_pixels =
        static_cast<std::uint64_t>(source_document.width()) *
        static_cast<std::uint64_t>(source_document.height());
    if ((!lock.empty() && lock != "external") ||
        (stack != nullptr &&
         stack->support != SmartFilterStackSupport::Supported)) {
      show_status_error(
          tr("This Smart Object can only preserve its imported filters"));
      return;
    }
    if (document_pixels > psd::kMaximumEditableSmartFilterMaskPixels) {
      show_status_error(tr(
          "Editable Smart Filters currently support documents up to 64 megapixels"));
      return;
    }
  }
  if (layer_id_locks_image_pixels(*active)) {
    show_status_error(tr("Layer pixels are locked."));
    return;
  }

  const auto session_id = target_session->session_id;
  const auto layer_id = *active;
  const auto bounds = source_layer->bounds();
  auto original_pixels = std::make_shared<const PixelBuffer>(source_layer->pixels());
  const auto selection = filter_selection(*target_session->canvas);
  const auto foreground_color = target_session->canvas->primary_color();
  const auto background_color = target_session->canvas->secondary_color();
  const auto to_rgb = [](const QColor& color) {
    return RgbColor{static_cast<std::uint8_t>(color.red()), static_cast<std::uint8_t>(color.green()),
                    static_cast<std::uint8_t>(color.blue())};
  };
  const auto foreground = to_rgb(foreground_color);
  const auto background = to_rgb(background_color);
  std::optional<SmartFilterStack> native_base_stack;
  SmartFilterMask native_new_stack_mask;
  std::shared_ptr<const PixelBuffer> native_unfiltered_pixels;
  Rect native_unfiltered_bounds{};
  if (smart_object_target) {
    if (source_layer->smart_filter_stack() != nullptr) {
      native_base_stack = *source_layer->smart_filter_stack();
    }
    native_new_stack_mask =
        new_smart_filter_stack_mask(source_document, *target_session->canvas);
    const auto parent_document_dir =
        target_session->path.isEmpty()
            ? QString()
            : QFileInfo(target_session->path).absolutePath();
    const auto unfiltered = render_smart_object_unfiltered_layer_preview(
        source_document, *source_layer,
        target_session->canvas->transform_interpolation(),
        parent_document_dir);
    if (!unfiltered.has_value()) {
      show_status_error(tr("Could not render this Smart Object"));
      return;
    }
    native_unfiltered_pixels =
        std::make_shared<const PixelBuffer>(unfiltered->pixels);
    native_unfiltered_bounds = unfiltered->bounds;
  }
  auto last_preview_bounds = std::make_shared<Rect>(bounds);
  auto preview_shows_original = std::make_shared<bool>(true);
  QPointer<CanvasWidget> target_canvas(target_session->canvas);

  const auto restore_original = [this, session_id, layer_id, original_pixels, bounds, last_preview_bounds,
                                 preview_shows_original, target_canvas] {
    if (*preview_shows_original) {
      *last_preview_bounds = bounds;
      return;
    }
    auto* live_session = session_with_id(session_id);
    if (live_session == nullptr) {
      return;
    }
    auto* live_layer = live_session->document.find_layer(layer_id);
    if (live_layer == nullptr) {
      return;
    }
    const auto dirty = to_qrect(*last_preview_bounds).united(to_qrect(bounds));
    set_layer_pixels_preserving_origin(*live_layer, *original_pixels, bounds);
    *last_preview_bounds = bounds;
    *preview_shows_original = true;
    if (target_canvas != nullptr) {
      target_canvas->document_changed(dirty);
    }
  };

  try {
    auto preview_registry = std::make_shared<const FilterRegistry>(filters_);
    const auto native_filter_canvas_bounds =
        Rect::from_size(source_document.width(), source_document.height());
    // Canvas-filling recipes (Clouds) render from the layer embedded in a
    // document-wide buffer; the embed is skipped for layers without alpha, for
    // transparency-locked layers, and when the layer already covers the canvas.
    const auto embed_union = unite_rect(bounds, native_filter_canvas_bounds);
    const bool can_embed_canvas =
        original_pixels->format().channels >= 4 &&
        !layer_id_locks_transparent_pixels(layer_id) &&
        !(embed_union.x == bounds.x && embed_union.y == bounds.y &&
          embed_union.width == bounds.width && embed_union.height == bounds.height);
    using PreviewState = LatestCancellablePixelPreviewState<FilterRecipe>;
    auto preview_state = std::make_shared<PreviewState>();
    preview_state->start =
        [this, preview_state, preview_registry, original_pixels, selection,
         bounds, session_id, layer_id, last_preview_bounds,
         preview_shows_original, target_canvas](PreviewState::Work work) {
          preview_state->in_flight = true;
          auto result = std::make_shared<PixelBuffer>();
          auto result_bounds = std::make_shared<Rect>(bounds);
          auto error = std::make_shared<QString>();
          auto cancelled = std::make_shared<bool>(false);
          auto* app = QCoreApplication::instance();
          auto window = QPointer<MainWindow>(this);
          if (target_canvas != nullptr) {
            target_canvas->begin_preview_render();
          }
          const auto generation = work.generation;
          run_tracked_background_worker([app, window, preview_state, preview_registry,
                       original_pixels, selection, bounds, session_id,
                       layer_id, last_preview_bounds, preview_shows_original,
                       target_canvas, generation,
                       recipe = std::move(work.request), result,
                       result_bounds, error, cancelled] {
            FilterProgress cancellation_progress{
                [preview_state, generation](int, int, FilterProgressStage) {
                  return preview_state->generation.load(std::memory_order_acquire) == generation;
                }};
            try {
              *result = build_filter_preview_pixels(
                  *original_pixels, selection, bounds, *preview_registry,
                  recipe, &cancellation_progress, &*result_bounds);
            } catch (const FilterCancelled&) {
              *cancelled = true;
            } catch (const std::exception& caught) {
              *error = QString::fromUtf8(caught.what());
            }
            if (app == nullptr) {
              return;
            }
            QMetaObject::invokeMethod(
                app,
                [window, preview_state, session_id, layer_id, last_preview_bounds, preview_shows_original,
                 target_canvas, generation, result, result_bounds, error, cancelled]() mutable {
                  preview_state->in_flight = false;
                  if (window != nullptr && target_canvas != nullptr) {
                    target_canvas->end_preview_render();
                  }
                  const auto has_pending = preview_state->pending.has_value();
                  const auto is_latest =
                      generation == preview_state->generation.load(std::memory_order_acquire);
                  if (!preview_state->closed && !has_pending && is_latest && !*cancelled && window != nullptr) {
                    if (error->isEmpty()) {
                      if (auto* live_session = window->session_with_id(session_id); live_session != nullptr) {
                        if (auto* live_layer = live_session->document.find_layer(layer_id); live_layer != nullptr) {
                          const auto dirty =
                              to_qrect(*last_preview_bounds).united(to_qrect(*result_bounds));
                          set_layer_pixels_with_bounds(*live_layer, std::move(*result), *result_bounds);
                          *last_preview_bounds = *result_bounds;
                          *preview_shows_original = false;
                          if (target_canvas != nullptr) {
                            target_canvas->document_changed(dirty);
                          }
                        }
                      }
                    } else {
                      window->show_status_error(
                          MainWindow::tr("Filter preview failed: %1").arg(*error));
                    }
                  }
                  if (!preview_state->closed && preview_state->pending.has_value() && preview_state->start) {
                    auto next = std::move(*preview_state->pending);
                    preview_state->pending.reset();
                    preview_state->start(std::move(next));
                  }
                },
                Qt::QueuedConnection);
          });
        };

    const auto preview_changed =
        [preview_state, restore_original, preview_registry,
         smart_object_target, native_base_stack,
         native_new_stack_mask,
         can_embed_canvas](const VisualFilterGalleryPreview& preview) {
      if (!preview.canvas_enabled || !preview.recipe.has_value()) {
        cancel_latest_cancellable_pixel_preview(preview_state);
        restore_original();
        return;
      }
      if (smart_object_target &&
          !smart_filter_stack_with_recipe(native_base_stack,
                                          native_new_stack_mask,
                                          *preview.recipe,
                                          *preview_registry)
               .has_value()) {
        cancel_latest_cancellable_pixel_preview(preview_state);
        restore_original();
        return;
      }
      if (smart_object_target) {
        return;
      }
      if (can_embed_canvas &&
          filter_recipe_fills_entire_canvas(*preview_registry,
                                            *preview.recipe)) {
        // The accepted exact render drives the canvas for canvas-filling
        // recipes, exactly like the Smart Object wiring above.
        cancel_latest_cancellable_pixel_preview(preview_state);
        return;
      }
      enqueue_latest_cancellable_pixel_preview(preview_state, *preview.recipe);
    };

    VisualFilterGalleryExactRecipeRenderer exact_recipe_renderer;
    VisualFilterGalleryExactPreviewCallback exact_preview_ready;
    if (smart_object_target) {
      exact_recipe_renderer =
          [preview_registry, native_base_stack, native_new_stack_mask,
           native_unfiltered_pixels, native_unfiltered_bounds,
           native_filter_canvas_bounds](
              const FilterRecipe& recipe,
              const FilterProgress* progress)
              -> std::optional<FilterRenderResult> {
        const auto candidate = smart_filter_stack_with_recipe(
            native_base_stack, native_new_stack_mask, recipe,
            *preview_registry);
        if (!candidate.has_value() || native_unfiltered_pixels == nullptr) {
          return std::nullopt;
        }
        return render_smart_filter_stack(
            *native_unfiltered_pixels, native_unfiltered_bounds,
            smart_filter_canvas_bounds(native_filter_canvas_bounds.width,
                                       native_filter_canvas_bounds.height,
                                       native_unfiltered_bounds),
            *candidate, progress);
      };
    } else {
      // Plain layers use the exact path only for canvas-filling recipes
      // (Clouds); every other recipe returns nullopt and keeps the proxy
      // render byte-identical to before.
      exact_recipe_renderer =
          [preview_registry, original_pixels, selection, bounds,
           native_filter_canvas_bounds, can_embed_canvas](
              const FilterRecipe& recipe,
              const FilterProgress* progress)
              -> std::optional<FilterRenderResult> {
        if (!can_embed_canvas ||
            !filter_recipe_fills_entire_canvas(*preview_registry, recipe)) {
          return std::nullopt;
        }
        auto embedded = make_canvas_filling_filter_source(
            *original_pixels, bounds, native_filter_canvas_bounds);
        if (!embedded.has_value()) {
          return std::nullopt;
        }
        FilterRenderResult rendered;
        rendered.bounds = embedded->bounds;
        rendered.pixels = build_filter_preview_pixels(
            embedded->pixels, selection, embedded->bounds, *preview_registry,
            recipe, progress, &rendered.bounds);
        rendered.bounds =
            trim_transparent_border(rendered.pixels, rendered.bounds, bounds);
        return rendered;
      };
    }
    exact_preview_ready =
        [this, session_id, layer_id, last_preview_bounds,
         preview_shows_original, target_canvas,
         restore_original](const VisualFilterGalleryExactPreview& preview) {
      if (!preview.canvas_enabled || preview.rendered == nullptr) {
        restore_original();
        return;
      }
      auto* live_session = session_with_id(session_id);
      if (live_session == nullptr) {
        return;
      }
      auto* live_layer = live_session->document.find_layer(layer_id);
      if (live_layer == nullptr) {
        return;
      }
      const auto dirty =
          to_qrect(*last_preview_bounds)
              .united(to_qrect(preview.rendered->bounds));
      set_layer_pixels_with_bounds(*live_layer, preview.rendered->pixels,
                                   preview.rendered->bounds);
      *last_preview_bounds = preview.rendered->bounds;
      *preview_shows_original = false;
      if (target_canvas != nullptr) {
        target_canvas->document_changed(dirty);
      }
    };

    GalleryTargetContext gallery_target;
    gallery_target.kind = smart_object_target
                              ? GalleryTargetKind::SmartObject
                              : GalleryTargetKind::PlainLayer;
    if (smart_object_target) {
      gallery_target.recipe_maps_to_smart_stack =
          [preview_registry, native_base_stack,
           native_new_stack_mask](const FilterRecipe& recipe) {
            return smart_filter_stack_with_recipe(native_base_stack,
                                                  native_new_stack_mask,
                                                  recipe, *preview_registry)
                .has_value();
          };
    }

    auto preview_edit_lock = lock_preview_dialog_edits();
    VisualFilterGalleryResult result;
    try {
      if (repeat != nullptr) {
        // Last Filter: the Look accepted last time, with no gallery.
        result.outcome = VisualFilterGalleryOutcome::Filter;
        result.recipe = *repeat;
      } else {
        result = request_visual_filter_gallery(
            this, *original_pixels, bounds, selection, filters_, foreground,
            background, preview_changed, nullptr,
            std::move(exact_recipe_renderer), std::move(exact_preview_ready),
            std::move(gallery_target));
      }
    } catch (...) {
      close_latest_cancellable_pixel_preview(preview_state);
      restore_original();
      throw;
    }
    close_latest_cancellable_pixel_preview(preview_state);
    restore_original();

    if (result.outcome == VisualFilterGalleryOutcome::Cancelled) {
      statusBar()->showMessage(tr("Cancelled Filter Gallery"));
      return;
    }
    if (result.outcome == VisualFilterGalleryOutcome::Original || !result.recipe.has_value()) {
      statusBar()->showMessage(tr("No visual filter applied"));
      return;
    }
    if (!filters_.supports(*result.recipe)) {
      throw std::invalid_argument("Unsupported visual filter recipe");
    }
    const auto enabled_effect_count = std::count_if(
        result.recipe->entries.begin(), result.recipe->entries.end(),
        [](const FilterRecipeEntry& entry) {
          return entry.enabled && entry.opacity > 0.0;
        });
    if (enabled_effect_count == 0) {
      statusBar()->showMessage(tr("No visual filter applied"));
      return;
    }
    QString display_name;
    if (result.recipe->entries.size() == 1) {
      if (const auto* filter =
              filters_.find(result.recipe->entries.front().invocation.filter_id);
          filter != nullptr) {
        display_name = filter_display_name(*filter);
      }
    }
    if (display_name.isEmpty()) {
      display_name = tr("Filter Stack");
    }
    // An accepted Look is what Last Filter applies again, whatever this layer does with it.
    last_filter_ = LastFilter{};
    last_filter_.kind = LastFilter::Kind::Gallery;
    last_filter_.name = display_name;
    last_filter_.recipe = *result.recipe;
    update_last_filter_action();

    bool rasterize_smart_object_for_recipe = false;
    if (smart_object_target) {
      auto candidate = smart_filter_stack_with_recipe(
          native_base_stack, native_new_stack_mask, *result.recipe,
          filters_);
      if (!candidate.has_value()) {
        const auto answer = show_warning_message(
            this, tr("Rasterize Smart Object?"),
            tr("This Look includes effects without an editable Photoshop Smart Filter mapping. Rasterize the Smart Object and apply the complete Look destructively?"),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel,
            QStringLiteral("filterGalleryRasterizeMessageBox"));
        if (answer != QMessageBox::Yes) {
          statusBar()->showMessage(tr("Cancelled Filter Gallery"));
          return;
        }
        rasterize_smart_object_for_recipe = true;
      } else {
        std::vector<std::optional<std::size_t>> entry_sources;
        const auto existing_count =
            native_base_stack.has_value()
                ? native_base_stack->entries.size()
                : 0U;
        entry_sources.reserve(candidate->entries.size());
        for (std::size_t index = 0; index < existing_count; ++index) {
          entry_sources.emplace_back(index);
        }
        for (std::size_t index = existing_count;
             index < candidate->entries.size(); ++index) {
          entry_sources.emplace_back(std::nullopt);
        }
        if (!commit_smart_filter_stack_edit(
                layer_id, std::move(*candidate), std::move(entry_sources),
                tr("Add Smart Filter Stack"),
                tr("Added %1 as editable Smart Filters").arg(display_name))) {
          show_status_error(tr(
              "This Smart Filter descriptor cannot be edited safely"));
        }
        return;
      }
    }

    if (target_canvas != nullptr) {
      target_canvas->begin_processing_operation();
    }
    const auto finish_processing = qScopeGuard([target_canvas] {
      if (target_canvas != nullptr) {
        target_canvas->end_processing_operation();
      }
    });
    QProgressDialog progress(tr("Applying %1...").arg(display_name), tr("Cancel"), 0, 100, this);
    progress.setObjectName(QStringLiteral("filterGalleryProgressDialog"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(kFilterProgressMinimumDurationMs);
    remember_dialog_position(progress);
    progress.setValue(0);
    FilterRenderResult final_result;
    // Read on the UI thread up front: the compute below may run on a worker.
    const auto* snap_context =
        target_canvas != nullptr ? target_canvas->palette_snap_context() : nullptr;
    try {
      final_result.bounds = bounds;
      run_filter_compute_with_progress(
          progress,
          [display_name](const QString& detail) {
            return tr("Applying %1...\n%2").arg(display_name, detail);
          },
          [target_canvas] {
            if (target_canvas != nullptr) {
              target_canvas->tick_processing_operation();
            }
          },
          [&](FilterProgress& filter_progress) {
            std::optional<CanvasFilterSource> embedded;
            if (can_embed_canvas &&
                filter_recipe_fills_entire_canvas(filters_, *result.recipe)) {
              embedded = make_canvas_filling_filter_source(
                  *original_pixels, bounds, native_filter_canvas_bounds);
            }
            if (embedded.has_value()) {
              final_result.bounds = embedded->bounds;
              final_result.pixels = build_filter_preview_pixels(
                  embedded->pixels, selection, embedded->bounds, filters_,
                  *result.recipe, &filter_progress, &final_result.bounds);
              final_result.bounds = trim_transparent_border(
                  final_result.pixels, final_result.bounds, bounds);
            } else {
              final_result.pixels = build_filter_preview_pixels(
                  *original_pixels, selection, bounds, filters_, *result.recipe,
                  &filter_progress, &final_result.bounds);
            }
            snap_filter_result_to_palette(final_result.pixels, final_result.bounds, selection,
                                          snap_context);
          });
      progress.setValue(100);
    } catch (const FilterCancelled&) {
      restore_original();
      statusBar()->showMessage(tr("Cancelled %1").arg(display_name));
      return;
    }

    const auto bounds_unchanged = final_result.bounds.x == bounds.x && final_result.bounds.y == bounds.y &&
                                  final_result.bounds.width == bounds.width &&
                                  final_result.bounds.height == bounds.height;
    if (bounds_unchanged && pixel_buffers_equal(final_result.pixels, *original_pixels)) {
      statusBar()->showMessage(tr("%1 made no changes").arg(display_name));
      return;
    }

    auto* live_session = session_with_id(session_id);
    if (live_session == nullptr || live_session->document.find_layer(layer_id) == nullptr) {
      return;
    }
    push_undo_snapshot(*live_session, tr("Filter: %1").arg(display_name));
    live_session = session_with_id(session_id);
    if (live_session == nullptr) {
      return;
    }
    auto* live_layer = live_session->document.find_layer(layer_id);
    if (live_layer == nullptr) {
      return;
    }
    const auto dirty = to_qrect(bounds).united(to_qrect(final_result.bounds));
    if (rasterize_smart_object_for_recipe) {
      strip_layer_smart_object_data(live_session->document, *live_layer);
    }
    set_layer_pixels_with_bounds(*live_layer, std::move(final_result.pixels), final_result.bounds);
    if (rasterize_smart_object_for_recipe) {
      refresh_layer_list();
      refresh_layer_controls();
    }
    if (target_canvas != nullptr) {
      target_canvas->document_changed(dirty);
    }
    statusBar()->showMessage(
        rasterize_smart_object_for_recipe
            ? tr("Rasterized Smart Object and applied %1").arg(display_name)
            : tr("Applied %1").arg(display_name));
  } catch (const std::exception& error) {
    restore_original();
    show_critical_message(this, tr("Filter failed"), translate_data_text(error.what()),
                          QStringLiteral("filterFailedMessageBox"));
  }
}

}  // namespace patchy::ui
