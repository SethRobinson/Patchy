#pragma once

#include "core/adjustment_layer.hpp"
#include "core/grain.hpp"
#include "core/layer.hpp"
#include "core/photo_develop.hpp"
#include "core/smart_filter.hpp"
#include "filters/filter_registry.hpp"
#include "ui/canvas_types.hpp"
#include "ui/curves_clipping_preview.hpp"
#include "ui/curves_editor.hpp"
#include "ui/filter_selection.hpp"

#include <QColor>
#include <QRegion>
#include <QString>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QWidget;

namespace patchy::ui {

class CanvasWidget;

struct HueSaturationSettings {
  int hue_shift{0};
  int saturation_delta{0};
  int lightness_delta{0};
  bool colorize{false};
  int colorize_hue{0};          // 0..360
  int colorize_saturation{25};  // 0..100
  int colorize_lightness{0};    // -100..100
  // Photoshop's per-hue-range bands (reds, yellows, greens, cyans, blues,
  // magentas), plus which one the dialog's three sliders are editing: 0 is
  // Master, 1..6 select bands[0..5].
  std::array<HueSaturationBand, 6> bands{default_hue_saturation_bands()};
  int edit_range{0};
};

[[nodiscard]] HueSaturationAdjustment to_hue_saturation_adjustment(const HueSaturationSettings& settings);
[[nodiscard]] HueSaturationSettings to_hue_saturation_settings(const HueSaturationAdjustment& adjustment);

// The dialog settings are the core model types; the record math
// (clamp_levels_record, levels_master_record, ...) lives in
// core/adjustment_layer.hpp. main_window.hpp re-declares this alias.
using LevelsSettings = LevelsAdjustment;

using CurvesSettings = CurvesAdjustment;

enum class CurvesCanvasMode {
  None,
  Targeted,
  BlackPoint,
  GrayPoint,
  WhitePoint
};

struct CurvesCanvasSample {
  QColor input_color{};
  CanvasReadGesture gesture{};
};

struct CurvesDialogHooks {
  std::function<void(CurvesCanvasMode mode,
                     std::function<void(const CurvesCanvasSample& sample)> sample_changed)>
      set_canvas_mode;
  std::function<void()> clear_canvas_mode;
  std::function<void(std::optional<CurvesClippingMode> mode, CurvesChannel channel)> clipping_changed;
};

using ColorBalanceSettings = ColorBalanceAdjustment;

// A new Color Balance (dialog or adjustment layer) starts like Photoshop's: all
// sliders at zero with Preserve Luminosity checked.
[[nodiscard]] inline ColorBalanceSettings new_color_balance_settings() {
  ColorBalanceSettings settings;
  settings.preserve_luminosity = true;
  return settings;
}

using PosterizeSettings = PosterizeAdjustment;
using ThresholdSettings = ThresholdAdjustment;
using ExposureSettings = ExposureAdjustment;
using ChannelMixerSettings = ChannelMixerAdjustment;
using PhotoFilterSettings = PhotoFilterAdjustment;
using GradientMapSettings = GradientMapAdjustment;
using BlackWhiteSettings = BlackWhiteAdjustment;
using ColorLookupSettings = ColorLookupAdjustment;
using SelectiveColorSettings = SelectiveColorAdjustment;
using VibranceSettings = VibranceAdjustment;
using GrainSettings = GrainAdjustment;
using ClaritySettings = ClarityAdjustment;
class GradientLibrary;
using BrightnessContrastSettings = BrightnessContrastAdjustment;

struct FilterControlSpec {
  // The first six fields retain the legacy aggregate shape used by existing UI
  // tests and helpers. Catalog-generated specs also fill the typed fields below.
  QString label;
  QString object_name;
  int minimum{0};
  int maximum{100};
  int value{100};
  QString suffix;
  std::string parameter_key{};
  FilterParameterKind kind{FilterParameterKind::Integer};
  FilterParameterValue default_value{std::int64_t{100}};
  std::optional<double> typed_minimum{};
  std::optional<double> typed_maximum{};
  std::optional<double> step{};
  std::vector<FilterParameterOption> options{};
  FilterParameterPresentation presentation{
      FilterParameterPresentation::Standard};
  // A decimal control's slider range (the practical range, exactly); unset: the
  // integer minimum and maximum above. GEGL's Black Level spans -0.1 to 0.1, which
  // the integer fields round to nothing.
  std::optional<double> slider_minimum{};
  std::optional<double> slider_maximum{};
};

// A direct filter dialog with at least this many controls lays them out in two
// columns (FilterParameterPanelOptions::two_columns_from); shorter ones keep one.
inline constexpr std::size_t kFilterDialogTwoColumnControls = 12;

// The in-dialog preview's minimum height (GitHub issue 667: 220 px, was 260).
inline constexpr int kFilterDialogPreviewMinimumHeight = 220;

// Persisted settings key (never rename): the filter dialogs' Preview checkbox as the user
// last left it, shared by every dialog request_filter_settings shows; absent means on.
inline constexpr auto kFilterDialogPreviewSettingsKey = "filters/dialogPreview";

struct FilterDialogSpec {
  QString identifier;
  QString display_name;
  std::vector<FilterControlSpec> controls;
  std::uint32_t schema_version{1};
  // Where the filter comes from (GEGL's, docs/gegl-filters.md "Credit"): a line above the
  // buttons, and an About button that calls show_about with the dialog. Unset: neither.
  // Default member initializers keep positional specs that stop before them free of
  // clang's -Wmissing-field-initializers.
  QString credit{};
  QString about_text{};
  std::function<void(QWidget*)> show_about{};
};

struct SmartFilterBlendingSettings {
  BlendMode blend_mode{BlendMode::Normal};
  double opacity{1.0};
};

struct FilterPreviewSettings {
  bool preview_enabled{true};
  FilterInvocation invocation;
  // Filled only by the smart-filter settings dialog (its Blending section).
  std::optional<SmartFilterBlendingSettings> blending{};
};

// Optional in-dialog preview source for request_filter_settings. When
// provided, the dialog shows a bounded zoomable proxy preview with the
// gallery's draggable spatial overlays; the pixels are consumed once at
// dialog open to build the proxy and must stay alive until the call returns.
struct FilterDialogPreviewSource {
  const PixelBuffer* pixels{nullptr};
  Rect bounds{};
  FilterSelection selection;
  const FilterRegistry* registry{nullptr};
  // The same pixels, owned: with it, a reduced preview renders the visible area from the
  // full-size layer at 100% and above, on a worker that may outlive the call (GitHub issue
  // 846). Without it the preview stays the reduced proxy at every zoom.
  std::shared_ptr<const PixelBuffer> shared_pixels{};
};

// Lets the canvas selection change while request_filter_settings runs (local-028; docs/
// selection-tools.md "Selection edits under a filter dialog"). The dialog sets
// `selection_changed` for as long as it runs: the host calls it with the new selection,
// and the dialog rebuilds its proxy preview for it and emits the canvas preview again.
struct FilterDialogSelectionLink {
  std::function<void(const FilterSelection&)> selection_changed;
};

using FilterProgress = ::patchy::FilterProgress;
using FilterCancelled = ::patchy::FilterCancelled;

// The canvas selection, with its coverage when it has soft (partial) alpha.
[[nodiscard]] FilterSelection filter_selection(const CanvasWidget& canvas);
// Blends `result` toward `original` (both at `bounds`) by the selection's soft coverage.
// A no-op for a hard selection or when the buffers differ in size or format.
void blend_by_selection_coverage(PixelBuffer& result, const PixelBuffer& original, Rect bounds,
                                 const FilterSelection& selection);

[[nodiscard]] QString filter_action_object_name(const QString& identifier);
[[nodiscard]] QString filter_display_name(const FilterDefinition& filter);
// The translated name of one of Photoshop's parameterless Smart Filters
// (Blur, Sharpen, ...); empty for any other kind.
[[nodiscard]] QString parameterless_smart_filter_display_name(SmartFilterKind kind);
[[nodiscard]] QString filter_category_display_name(FilterCategory category);
[[nodiscard]] QString filter_progress_stage_text(FilterProgressStage stage);
[[nodiscard]] bool is_adjustment_only_filter(const FilterDefinition& filter);
[[nodiscard]] FilterDialogSpec filter_dialog_spec_for(const FilterDefinition& filter);
// When `blending` is non-null the dialog appends a Blending section (blend
// mode + opacity, the smart-filter per-entry settings): *blending seeds the
// controls, preview requests carry the live values in
// FilterPreviewSettings::blending, and an accepted dialog writes the chosen
// values back through the pointer.
[[nodiscard]] std::optional<FilterInvocation> request_filter_settings(
    QWidget* parent, const FilterDialogSpec& spec, const std::function<void(FilterPreviewSettings)>& preview_changed,
    FilterInvocation initial = {},
    const FilterDialogPreviewSource* preview_source = nullptr,
    SmartFilterBlendingSettings* blending = nullptr,
    // Optional: a line the dialog shows above its controls for the current
    // settings (empty hides it), re-read on every change.
    const std::function<QString(const FilterInvocation&)>& notice = {},
    FilterDialogSelectionLink* selection_link = nullptr);
// `hooks` drives the black, gray and white eyedroppers (set_canvas_mode and
// clear_canvas_mode; without them the eyedroppers are disabled) and the clipping view an
// Alt+drag of the black or white input handle shows (clipping_changed; GitHub issue 687).
[[nodiscard]] std::optional<LevelsSettings> request_levels_settings(
    QWidget* parent, std::function<void(bool, const LevelsSettings&)> preview_changed = {},
    LevelsSettings initial = {}, const PixelBuffer* histogram_source = nullptr, CurvesDialogHooks hooks = {});
[[nodiscard]] std::optional<CurvesSettings> request_curves_settings(
    QWidget* parent, std::function<void(bool, const CurvesSettings&)> preview_changed = {},
    CurvesSettings initial = {}, CurvesHistograms histograms = {}, CurvesDialogHooks hooks = {});
[[nodiscard]] std::optional<HueSaturationSettings> request_hue_saturation_settings(
    QWidget* parent, std::function<void(bool, const HueSaturationSettings&)> preview_changed = {},
    HueSaturationSettings initial = {});
[[nodiscard]] std::optional<ColorBalanceSettings> request_color_balance_settings(
    QWidget* parent, std::function<void(bool, const ColorBalanceSettings&)> preview_changed = {},
    ColorBalanceSettings initial = {});
[[nodiscard]] std::optional<PosterizeSettings> request_posterize_settings(
    QWidget* parent, std::function<void(bool, const PosterizeSettings&)> preview_changed = {},
    PosterizeSettings initial = {});
[[nodiscard]] std::optional<ThresholdSettings> request_threshold_settings(
    QWidget* parent, std::function<void(bool, const ThresholdSettings&)> preview_changed = {},
    ThresholdSettings initial = {});
[[nodiscard]] std::optional<ExposureSettings> request_exposure_settings(
    QWidget* parent, std::function<void(bool, const ExposureSettings&)> preview_changed = {},
    ExposureSettings initial = {});
[[nodiscard]] std::optional<ChannelMixerSettings> request_channel_mixer_settings(
    QWidget* parent, std::function<void(bool, const ChannelMixerSettings&)> preview_changed = {},
    ChannelMixerSettings initial = {});
[[nodiscard]] std::optional<PhotoFilterSettings> request_photo_filter_settings(
    QWidget* parent, std::function<void(bool, const PhotoFilterSettings&)> preview_changed = {},
    PhotoFilterSettings initial = {});
// The gradient editor of the layer style dialog without its placement controls. The library
// feeds the Preset button (null disables it); foreground and background resolve preset stops.
// The four ink sliders edit the range the Colors combo picks; every range keeps its values.
[[nodiscard]] std::optional<SelectiveColorSettings> request_selective_color_settings(
    QWidget* parent, std::function<void(bool, const SelectiveColorSettings&)> preview_changed = {},
    SelectiveColorSettings initial = {});
// Use Legacy picks the algorithm; the White Balance eyedropper needs the canvas hooks (none
// disables it) and sets Temperature and Tint from the color the hooks sample.
[[nodiscard]] std::optional<VibranceSettings> request_vibrance_settings(
    QWidget* parent, std::function<void(bool, const VibranceSettings&)> preview_changed = {},
    VibranceSettings initial = {}, CurvesDialogHooks hooks = {});
// What a new Grain layer's dialog opens with: a visible Amount (Photoshop's own default of 0
// shows nothing until it is raised), its Size and Roughness, and a fresh pattern seed.
[[nodiscard]] GrainSettings new_grain_settings();
// Amount, Size and Roughness; the seed of `initial` is kept (docs/legal-constraints.md limits
// Grain to these three controls).
[[nodiscard]] std::optional<GrainSettings> request_grain_settings(
    QWidget* parent, std::function<void(bool, const GrainSettings&)> preview_changed = {}, GrainSettings initial = {});
// What a new Clarity layer's dialog opens with: halfway, so the picture changes at once
// (Photoshop starts at 0, where a new layer shows nothing).
inline constexpr ClaritySettings kNewClaritySettings{50};
// One slider: docs/legal-constraints-adjustments.md rules out a Dehaze beside it.
[[nodiscard]] std::optional<ClaritySettings> request_clarity_settings(
    QWidget* parent, std::function<void(bool, const ClaritySettings&)> preview_changed = {},
    ClaritySettings initial = {});
// Load LUT picks a .cube or .3dl file the user owns (docs/legal-constraints.md); without
// one the lookup is identity.
[[nodiscard]] std::optional<ColorLookupSettings> request_color_lookup_settings(
    QWidget* parent, std::function<void(bool, const ColorLookupSettings&)> preview_changed = {},
    ColorLookupSettings initial = {});
// `source` (optional, read only while the dialog opens) is the image the presets' thumbnails
// show and the slider measurement reads; without it the thumbnails show a hue sweep.
[[nodiscard]] std::optional<BlackWhiteSettings> request_black_white_settings(
    QWidget* parent, std::function<void(bool, const BlackWhiteSettings&)> preview_changed = {},
    BlackWhiteSettings initial = {}, const PixelBuffer* source = nullptr);
[[nodiscard]] std::optional<GradientMapSettings> request_gradient_map_settings(
    QWidget* parent, std::function<void(bool, const GradientMapSettings&)> preview_changed = {},
    GradientMapSettings initial = {}, GradientLibrary* library = nullptr, RgbColor foreground = {0, 0, 0},
    RgbColor background = {255, 255, 255});
// Whether the dialog lists Brightness/Contrast's Light version, which only 8 and 16-bit
// documents have. A layer that is Light already keeps its entry either way.
enum class LightVersionUse {
  Offered,
  NotOffered,
  NoEffect,  // a layer of a 32-bit document: the dialog says that Light changes nothing there
};
[[nodiscard]] std::optional<BrightnessContrastSettings> request_brightness_contrast_settings(
    QWidget* parent, std::function<void(bool, const BrightnessContrastSettings&)> preview_changed = {},
    BrightnessContrastSettings initial = {}, LightVersionUse light_use = LightVersionUse::Offered);
// When a blur-family filter grows the layer (see build_filter_preview_pixels), the
// returned buffer is larger than `original` and `result_bounds`, if provided,
// receives the new document-space bounds (origin shifted, size grown). For other
// filters the buffer keeps its size and `result_bounds` is set to `bounds`.
[[nodiscard]] PixelBuffer build_filter_preview_pixels(
    const PixelBuffer& original, const FilterSelection& selection, Rect bounds, const FilterRegistry& registry,
    const FilterPreviewSettings& settings, const FilterProgress* progress = nullptr, Rect* result_bounds = nullptr);
[[nodiscard]] PixelBuffer build_filter_preview_pixels(
    const PixelBuffer& original, const FilterSelection& selection, Rect bounds, const FilterRegistry& registry,
    const FilterRecipe& recipe, const FilterProgress* progress = nullptr, Rect* result_bounds = nullptr);
// True when any enabled, nonzero-opacity entry's catalog metadata declares
// fills_entire_canvas (today only Clouds).
[[nodiscard]] bool filter_recipe_fills_entire_canvas(const FilterRegistry& registry,
                                                     const FilterRecipe& recipe);
struct CanvasFilterSource {
  PixelBuffer pixels;  // original embedded at its offset, transparent elsewhere
  Rect bounds;         // unite of the layer bounds and the canvas rect
};
// Builds the document-wide source a canvas-filling filter renders from.
// Returns nullopt when embedding does not apply: the layer has no alpha
// channel, the canvas rect is empty, or the layer already covers the canvas.
[[nodiscard]] std::optional<CanvasFilterSource> make_canvas_filling_filter_source(
    const PixelBuffer& original, Rect bounds, Rect canvas_bounds);
[[nodiscard]] bool pixel_buffers_equal(const PixelBuffer& lhs, const PixelBuffer& rhs);
[[nodiscard]] bool editable_rgb8_layer(const Layer* layer);
// A color pixel layer at any depth: Levels, Curves, Hue/Saturation and Color Balance
// apply to 16/32-bit layers too (docs/high-bit-depth.md).
[[nodiscard]] bool editable_rgb_layer_any_depth(const Layer* layer);
void apply_levels_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection, LevelsSettings settings,
                            const FilterProgress* progress = nullptr);
void apply_curves_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection, CurvesSettings settings,
                            const FilterProgress* progress = nullptr);
void apply_hue_saturation_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection,
                                    HueSaturationSettings settings, const FilterProgress* progress = nullptr);
void apply_color_balance_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection,
                                   ColorBalanceSettings settings, const FilterProgress* progress = nullptr);
// Image > Adjustments for the kinds that reuse an adjustment layer's dialog (Black & White,
// Vibrance, Exposure, Channel Mixer, Photo Filter, Gradient Map, Selective Color, Color
// Lookup; #528): the adjustment layer's own transfer (its 8-bit LUT or per-pixel core math,
// the deep path at 16/32 bits) on every selected pixel; alpha is left untouched. Grain reads
// each pixel's place on the document, whose size is `canvas`, and Clarity sizes its blur by it.
void apply_adjustment_settings_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection,
                                         const AdjustmentSettings& settings, const GrainCanvas& canvas,
                                         const FilterProgress* progress = nullptr);
// Filter > Camera Raw Filter (docs/camera-raw.md): PhotoDeveloper on every selected pixel at
// the buffer's own depth, a soft selection blended by its coverage; alpha is left untouched.
void apply_camera_raw_filter_to_pixels(PixelBuffer& pixels, Rect bounds, const FilterSelection& selection,
                                       const PhotoDevelopParams& params, const FilterProgress* progress = nullptr);

}  // namespace patchy::ui
