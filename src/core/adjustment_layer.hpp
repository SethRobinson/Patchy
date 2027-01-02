#pragma once

#include "core/ink_space.hpp"
#include "core/layer.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace patchy {

inline constexpr const char* kLayerMetadataAdjustmentType = "patchy.adjustment.type";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlackInput = "patchy.adjustment.levels.black_input";
inline constexpr const char* kLayerMetadataAdjustmentLevelsWhiteInput = "patchy.adjustment.levels.white_input";
inline constexpr const char* kLayerMetadataAdjustmentLevelsGammaPercent = "patchy.adjustment.levels.gamma_percent";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlackOutput = "patchy.adjustment.levels.black_output";
inline constexpr const char* kLayerMetadataAdjustmentLevelsWhiteOutput = "patchy.adjustment.levels.white_output";
inline constexpr const char* kLayerMetadataAdjustmentLevelsChannel = "patchy.adjustment.levels.channel";
inline constexpr const char* kLayerMetadataAdjustmentLevelsRedBlackInput = "patchy.adjustment.levels.red.black_input";
inline constexpr const char* kLayerMetadataAdjustmentLevelsRedWhiteInput = "patchy.adjustment.levels.red.white_input";
inline constexpr const char* kLayerMetadataAdjustmentLevelsRedGammaPercent =
    "patchy.adjustment.levels.red.gamma_percent";
inline constexpr const char* kLayerMetadataAdjustmentLevelsRedBlackOutput =
    "patchy.adjustment.levels.red.black_output";
inline constexpr const char* kLayerMetadataAdjustmentLevelsRedWhiteOutput =
    "patchy.adjustment.levels.red.white_output";
inline constexpr const char* kLayerMetadataAdjustmentLevelsGreenBlackInput =
    "patchy.adjustment.levels.green.black_input";
inline constexpr const char* kLayerMetadataAdjustmentLevelsGreenWhiteInput =
    "patchy.adjustment.levels.green.white_input";
inline constexpr const char* kLayerMetadataAdjustmentLevelsGreenGammaPercent =
    "patchy.adjustment.levels.green.gamma_percent";
inline constexpr const char* kLayerMetadataAdjustmentLevelsGreenBlackOutput =
    "patchy.adjustment.levels.green.black_output";
inline constexpr const char* kLayerMetadataAdjustmentLevelsGreenWhiteOutput =
    "patchy.adjustment.levels.green.white_output";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlueBlackInput =
    "patchy.adjustment.levels.blue.black_input";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlueWhiteInput =
    "patchy.adjustment.levels.blue.white_input";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlueGammaPercent =
    "patchy.adjustment.levels.blue.gamma_percent";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlueBlackOutput =
    "patchy.adjustment.levels.blue.black_output";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlueWhiteOutput =
    "patchy.adjustment.levels.blue.white_output";
inline constexpr const char* kLayerMetadataAdjustmentCurvesShadowOutput = "patchy.adjustment.curves.shadow_output";
inline constexpr const char* kLayerMetadataAdjustmentCurvesMidtoneOutput = "patchy.adjustment.curves.midtone_output";
inline constexpr const char* kLayerMetadataAdjustmentCurvesHighlightOutput =
    "patchy.adjustment.curves.highlight_output";
inline constexpr const char* kLayerMetadataAdjustmentCurvesRgbPoints = "patchy.adjustment.curves.rgb.points";
// Adjustments read from a CMYK document (see InkSpace): the space's id, and the black
// ink's Levels record and curve, which have no RGB counterpart.
inline constexpr const char* kLayerMetadataAdjustmentInkSpace = "patchy.adjustment.ink_space";
inline constexpr const char* kLayerMetadataAdjustmentCurvesBlackPoints = "patchy.adjustment.curves.black.points";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlackInkBlackInput =
    "patchy.adjustment.levels.black_ink.black_input";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlackInkWhiteInput =
    "patchy.adjustment.levels.black_ink.white_input";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlackInkGammaPercent =
    "patchy.adjustment.levels.black_ink.gamma_percent";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlackInkBlackOutput =
    "patchy.adjustment.levels.black_ink.black_output";
inline constexpr const char* kLayerMetadataAdjustmentLevelsBlackInkWhiteOutput =
    "patchy.adjustment.levels.black_ink.white_output";
inline constexpr const char* kLayerMetadataAdjustmentCurvesRedPoints = "patchy.adjustment.curves.red.points";
inline constexpr const char* kLayerMetadataAdjustmentCurvesGreenPoints = "patchy.adjustment.curves.green.points";
inline constexpr const char* kLayerMetadataAdjustmentCurvesBluePoints = "patchy.adjustment.curves.blue.points";
inline constexpr const char* kLayerMetadataAdjustmentHueSaturationHueShift =
    "patchy.adjustment.hue_saturation.hue_shift";
inline constexpr const char* kLayerMetadataAdjustmentHueSaturationSaturationDelta =
    "patchy.adjustment.hue_saturation.saturation_delta";
inline constexpr const char* kLayerMetadataAdjustmentHueSaturationLightnessDelta =
    "patchy.adjustment.hue_saturation.lightness_delta";
inline constexpr const char* kLayerMetadataAdjustmentHueSaturationColorize =
    "patchy.adjustment.hue_saturation.colorize";
inline constexpr const char* kLayerMetadataAdjustmentHueSaturationColorizeHue =
    "patchy.adjustment.hue_saturation.colorize_hue";
inline constexpr const char* kLayerMetadataAdjustmentHueSaturationColorizeSaturation =
    "patchy.adjustment.hue_saturation.colorize_saturation";
inline constexpr const char* kLayerMetadataAdjustmentHueSaturationColorizeLightness =
    "patchy.adjustment.hue_saturation.colorize_lightness";
// Per-hue-range bands. One key per band index 0..5 (reds, yellows, greens,
// cyans, blues, magentas) holding "r0;r1;r2;r3;hue;saturation;lightness".
inline constexpr const char* kLayerMetadataAdjustmentHueSaturationBandPrefix =
    "patchy.adjustment.hue_saturation.band.";
inline constexpr const char* kLayerMetadataAdjustmentColorBalanceCyanRed =
    "patchy.adjustment.color_balance.cyan_red";
inline constexpr const char* kLayerMetadataAdjustmentColorBalanceMagentaGreen =
    "patchy.adjustment.color_balance.magenta_green";
inline constexpr const char* kLayerMetadataAdjustmentColorBalanceYellowBlue =
    "patchy.adjustment.color_balance.yellow_blue";
// The three keys above hold the midtones triple (they predate tone ranges). The shadows and
// highlights triples are "cyan_red;magenta_green;yellow_blue"; absent keys read as zero.
inline constexpr const char* kLayerMetadataAdjustmentColorBalanceShadows =
    "patchy.adjustment.color_balance.shadows";
inline constexpr const char* kLayerMetadataAdjustmentColorBalanceHighlights =
    "patchy.adjustment.color_balance.highlights";
inline constexpr const char* kLayerMetadataAdjustmentColorBalancePreserveLuminosity =
    "patchy.adjustment.color_balance.preserve_luminosity";
// A Photoshop adjustment kind Patchy cannot apply yet imports as an empty placeholder layer
// carrying its kind token here; the native block is kept and written back unchanged (#250).
inline constexpr const char* kLayerMetadataAdjustmentPlaceholderKind = "patchy.adjustment.placeholder_kind";
inline constexpr const char* kLayerMetadataAdjustmentPosterizeLevels = "patchy.adjustment.posterize.levels";
// Channel Mixer rows as "red;green;blue;constant", plus the monochrome flag.
inline constexpr const char* kLayerMetadataAdjustmentChannelMixerRed = "patchy.adjustment.channel_mixer.red";
inline constexpr const char* kLayerMetadataAdjustmentChannelMixerGreen = "patchy.adjustment.channel_mixer.green";
inline constexpr const char* kLayerMetadataAdjustmentChannelMixerBlue = "patchy.adjustment.channel_mixer.blue";
inline constexpr const char* kLayerMetadataAdjustmentChannelMixerGray = "patchy.adjustment.channel_mixer.gray";
inline constexpr const char* kLayerMetadataAdjustmentChannelMixerInks = "patchy.adjustment.channel_mixer.inks";
inline constexpr const char* kLayerMetadataAdjustmentChannelMixerMonochrome =
    "patchy.adjustment.channel_mixer.monochrome";
// Photo Filter color as "L;a;b" in hundredths (CIELAB D50, as Photoshop stores it).
inline constexpr const char* kLayerMetadataAdjustmentPhotoFilterLab = "patchy.adjustment.photo_filter.lab";
inline constexpr const char* kLayerMetadataAdjustmentPhotoFilterDensity = "patchy.adjustment.photo_filter.density";
inline constexpr const char* kLayerMetadataAdjustmentPhotoFilterPreserveLuminosity =
    "patchy.adjustment.photo_filter.preserve_luminosity";
// Gradient Map gradient: "method;reverse;dither;smoothness|loc,mid,r,g,b;...|loc,mid,opacity;..."
// with locations, midpoints and opacities in Photoshop's integer units (0..4096, 0..100, 0..255).
inline constexpr const char* kLayerMetadataAdjustmentGradientMapGradient = "patchy.adjustment.gradient_map.gradient";
inline constexpr const char* kLayerMetadataAdjustmentGradientMapName = "patchy.adjustment.gradient_map.name";
// Black & White weights as "reds;yellows;greens;cyans;blues;magentas", the tint flag and the
// tint color as "r;g;b".
inline constexpr const char* kLayerMetadataAdjustmentBlackWhiteWeights = "patchy.adjustment.black_white.weights";
inline constexpr const char* kLayerMetadataAdjustmentBlackWhiteTint = "patchy.adjustment.black_white.tint";
inline constexpr const char* kLayerMetadataAdjustmentBlackWhiteTintColor = "patchy.adjustment.black_white.tint_color";
// Color Lookup: the registered table's id (empty means identity) and the look's name.
inline constexpr const char* kLayerMetadataAdjustmentColorLookupTable = "patchy.adjustment.color_lookup.table";
inline constexpr const char* kLayerMetadataAdjustmentColorLookupName = "patchy.adjustment.color_lookup.name";
// Selective Color: "relative|absolute" then nine "c,m,y,k" corrections separated by ';'.
inline constexpr const char* kLayerMetadataAdjustmentSelectiveColor = "patchy.adjustment.selective_color";
// Vibrance: "vibrance;saturation", each -100..100, or "vibrance;saturation;temperature;tint"
// when Temperature or Tint is not zero, with a fifth value 1 when the layer carries
// Photoshop's newer-algorithm mark.
inline constexpr const char* kLayerMetadataAdjustmentVibrance = "patchy.adjustment.vibrance";
inline constexpr const char* kLayerMetadataAdjustmentGrain = "patchy.adjustment.grain";
inline constexpr const char* kLayerMetadataAdjustmentClarity = "patchy.adjustment.clarity";
// "exposure;contrast;highlights;shadows;whites;blacks" of a Light layer; absent for the others.
inline constexpr const char* kLayerMetadataAdjustmentLight = "patchy.adjustment.brightness_contrast.light";
inline constexpr const char* kLayerMetadataAdjustmentThresholdLevel = "patchy.adjustment.threshold.level";
inline constexpr const char* kLayerMetadataAdjustmentExposureValue = "patchy.adjustment.exposure.value";
inline constexpr const char* kLayerMetadataAdjustmentExposureOffset = "patchy.adjustment.exposure.offset";
inline constexpr const char* kLayerMetadataAdjustmentExposureGamma = "patchy.adjustment.exposure.gamma";
inline constexpr const char* kLayerMetadataAdjustmentBrightnessContrastBrightness =
    "patchy.adjustment.brightness_contrast.brightness";
inline constexpr const char* kLayerMetadataAdjustmentBrightnessContrastContrast =
    "patchy.adjustment.brightness_contrast.contrast";
// Absent on pre-July-2026 documents, which were always legacy-mode; the reader
// therefore defaults to 1 (legacy) so old files keep their render.
inline constexpr const char* kLayerMetadataAdjustmentBrightnessContrastUseLegacy =
    "patchy.adjustment.brightness_contrast.use_legacy";

enum class AdjustmentKind {
  Levels,
  Curves,
  HueSaturation,
  ColorBalance,
  Invert,
  Posterize,
  Threshold,
  BrightnessContrast,
  Exposure,
  ChannelMixer,
  PhotoFilter,
  GradientMap,
  BlackWhite,
  ColorLookup,
  SelectiveColor,
  Vibrance,
  Grain,
  Clarity
};

enum class LevelsChannel {
  Rgb,
  Red,
  Green,
  Blue
};

struct LevelsRecord {
  int black_input{0};
  int white_input{255};
  int gamma_percent{100};
  int black_output{0};
  int white_output{255};

  friend bool operator==(const LevelsRecord&, const LevelsRecord&) = default;
};

struct LevelsAdjustment {
  int black_input{0};
  int white_input{255};
  int gamma_percent{100};
  int black_output{0};
  int white_output{255};
  LevelsChannel channel{LevelsChannel::Rgb};
  LevelsRecord red{};
  LevelsRecord green{};
  LevelsRecord blue{};
  // The fifth record of a CMYK document's Levels (the black ink). Only an adjustment
  // with an ink space reads it; there red, green and blue hold cyan, magenta and yellow.
  LevelsRecord black_ink{};

  friend bool operator==(const LevelsAdjustment&, const LevelsAdjustment&) = default;
};

enum class CurvesChannel {
  Rgb,
  Red,
  Green,
  Blue
};

struct CurveControlPoint {
  int input{0};
  int output{0};

  friend bool operator==(const CurveControlPoint&, const CurveControlPoint&) = default;
};

using CurveControlPoints = std::vector<CurveControlPoint>;

struct CurvesAdjustment {
  CurveControlPoints rgb{{0, 0}, {255, 255}};
  CurveControlPoints red{{0, 0}, {255, 255}};
  CurveControlPoints green{{0, 0}, {255, 255}};
  CurveControlPoints blue{{0, 0}, {255, 255}};
  // The fifth curve of a CMYK document's Curves (the black ink); see LevelsAdjustment.
  CurveControlPoints black_ink{{0, 0}, {255, 255}};

  friend bool operator==(const CurvesAdjustment&, const CurvesAdjustment&) = default;
};

struct CurvesEyedropperSamples {
  std::optional<RgbColor> black;
  std::optional<RgbColor> gray;
  std::optional<RgbColor> white;
};

// One of Photoshop's six per-hue-range bands. The four stops are hue degrees in
// wheel order and may wrap past 360 (the reds default is 315/345/15/45); the
// effect ramps in between the outer and inner start, holds between the inner
// stops, and ramps out between the inner and outer end.
struct HueSaturationBand {
  int outer_start{0};
  int inner_start{0};
  int inner_end{0};
  int outer_end{0};
  int hue_shift{0};          // -180..180
  int saturation_delta{0};   // -100..100
  int lightness_delta{0};    // -100..100

  [[nodiscard]] bool has_effect() const {
    return hue_shift != 0 || saturation_delta != 0 || lightness_delta != 0;
  }
  friend bool operator==(const HueSaturationBand&, const HueSaturationBand&) = default;
};

// Photoshop's fresh-layer hextants, the same ranges `kPhotoshopHueSaturationDefaultTail` writes.
inline constexpr std::array<std::array<int, 4>, 6> kHueSaturationDefaultBandRanges{
    {{315, 345, 15, 45},
     {15, 45, 75, 105},
     {75, 105, 135, 165},
     {135, 165, 195, 225},
     {195, 225, 255, 285},
     {255, 285, 315, 345}}};

[[nodiscard]] std::array<HueSaturationBand, 6> default_hue_saturation_bands();

struct HueSaturationAdjustment {
  int hue_shift{0};
  int saturation_delta{0};
  int lightness_delta{0};
  // Photoshop's Colorize mode: recolors from per-pixel lightness using the
  // colorize triple below; the master sliders above are ignored while active.
  bool colorize{false};
  int colorize_hue{0};          // 0..360 (UI convention; PSD stores -180..180)
  int colorize_saturation{25};  // 0..100 (Photoshop's colorize default is 25)
  int colorize_lightness{0};    // -100..100
  // Per-hue-range bands, in Photoshop's order: reds, yellows, greens, cyans,
  // blues, magentas. Ignored while colorize is on.
  std::array<HueSaturationBand, 6> bands{default_hue_saturation_bands()};

  [[nodiscard]] bool any_band_has_effect() const {
    return std::any_of(bands.begin(), bands.end(), [](const auto& band) { return band.has_effect(); });
  }
};

struct ColorBalanceTone {
  int cyan_red{0};
  int magenta_green{0};
  int yellow_blue{0};

  [[nodiscard]] bool has_effect() const noexcept {
    return cyan_red != 0 || magenta_green != 0 || yellow_blue != 0;
  }
  friend bool operator==(const ColorBalanceTone&, const ColorBalanceTone&) = default;
};

enum class ColorBalanceToneRange : std::uint8_t { Shadows = 0, Midtones = 1, Highlights = 2 };

// Photoshop's Color Balance: one -100..100 triple per tone range plus Preserve Luminosity.
// The top-level triple is the midtones (its names and metadata keys predate tone ranges).
struct ColorBalanceAdjustment {
  int cyan_red{0};
  int magenta_green{0};
  int yellow_blue{0};
  ColorBalanceTone shadows{};
  ColorBalanceTone highlights{};
  bool preserve_luminosity{false};

  [[nodiscard]] ColorBalanceTone tone(ColorBalanceToneRange range) const noexcept;
  void set_tone(ColorBalanceToneRange range, ColorBalanceTone value) noexcept;
  [[nodiscard]] bool has_effect() const noexcept;
  friend bool operator==(const ColorBalanceAdjustment&, const ColorBalanceAdjustment&) = default;
};

// Levels 2..255: wider than the destructive dialog's 2..16 so Photoshop
// 'post' files with any legal value round-trip.
struct PosterizeAdjustment {
  int levels{4};
};

// Level 1..255 (Photoshop's 'thrs' range; the destructive filter keeps its
// historical 0..255 clamp).
struct ThresholdAdjustment {
  int level{128};
};

// Photoshop's Exposure adjustment ('expA'), stored at the precision of Photoshop's own
// fields: exposure in hundredths of a stop (-20.00..20.00), offset in ten-thousandths
// (-0.5000..0.5000), gamma correction in hundredths (0.01..9.99).
inline constexpr int kExposureValueRange = 2000;
inline constexpr int kExposureOffsetRange = 5000;
inline constexpr int kExposureGammaMin = 1;
inline constexpr int kExposureGammaMax = 999;
struct ExposureAdjustment {
  int exposure_hundredths{0};
  int offset_ten_thousandths{0};
  int gamma_hundredths{100};
};
[[nodiscard]] ExposureAdjustment clamp_exposure(ExposureAdjustment settings);
// One channel through Photoshop's Exposure: linearize with gamma 2.2, scale by
// 2^exposure, add the offset, apply 1/gamma, encode again. Within 1/255 of Photoshop's
// render of psd-tools' exposure_rgb.psd on all four of its setting triples.
[[nodiscard]] std::uint8_t exposure_channel_value(std::uint8_t value, ExposureAdjustment settings);
// A Grayscale document's Exposure: the same stages in the gray profile's linear light,
// which on the profile-converted sRGB pixels means the piecewise sRGB curve in place of
// gamma 2.2. Within 1/255 of Photoshop's render of psd-tools' exposure_grayscale.psd
// (Dot Gain 20%) on all four of its triples; run on the stored gray value it was 21/255 off.
[[nodiscard]] std::uint8_t exposure_gray_channel_value(std::uint8_t value, ExposureAdjustment settings);

// Photoshop's Channel Mixer ('mixr'): each output channel is a percentage mix of the
// red, green and blue inputs (-200..200) plus a constant (-200..200, percent of full
// scale). Monochrome sends the gray row to all three channels.
struct ChannelMixerRow {
  int red{0};
  int green{0};
  int blue{0};
  int constant{0};
  friend bool operator==(const ChannelMixerRow&, const ChannelMixerRow&) = default;
};
// The fourth input in each CMYK output row, plus the K output's CMY inputs and constant.
struct ChannelMixerInkChannels {
  std::array<int, 4> black_inputs{0, 0, 0, 100};
  ChannelMixerRow black_output{};
  friend bool operator==(const ChannelMixerInkChannels&, const ChannelMixerInkChannels&) = default;
};
struct ChannelMixerAdjustment {
  bool monochrome{false};
  ChannelMixerRow red{100, 0, 0, 0};
  ChannelMixerRow green{0, 100, 0, 0};
  ChannelMixerRow blue{0, 0, 100, 0};
  ChannelMixerRow gray{40, 40, 20, 0};
  std::optional<ChannelMixerInkChannels> ink_channels;
  [[nodiscard]] bool has_effect() const noexcept;
  friend bool operator==(const ChannelMixerAdjustment&, const ChannelMixerAdjustment&) = default;
};
[[nodiscard]] ChannelMixerRow clamp_channel_mixer_row(ChannelMixerRow row) noexcept;
// A mix percentage on Photoshop's 1/1024 weight scale, truncated toward zero.
[[nodiscard]] int channel_mixer_weight(int percent) noexcept;
using ChannelMixerInkWeights = std::array<std::array<int, 5>, 4>;
[[nodiscard]] ChannelMixerInkWeights cmyk_channel_mixer_weights(const ChannelMixerAdjustment& settings);
// Input and output use inverted ink samples. Full scale is 255 or 65535.
[[nodiscard]] std::array<std::uint16_t, 4> mix_cmyk_inks(const ChannelMixerInkWeights& weights,
    const std::array<std::uint16_t, 4>& inks, int full_scale) noexcept;
// One output channel of the mix on the 0..255 scale, unrounded and unclamped: the
// quantized weights times the inputs plus the scaled constant, over 1024.
// Photoshop uses 255 for integer color and 127.5 for linear 32-bit RGB.
[[nodiscard]] double channel_mixer_transfer(const ChannelMixerRow& row, double red, double green, double blue,
                                            double constant_scale = 255.0);

// Photoshop's Photo Filter ('phfl'): the filter color as Photoshop stores it (CIELAB D50 in
// hundredths: L 0..10000, a and b -12800..12700), a density of 1..100 % and Preserve
// Luminosity. The defaults are Photoshop's: its warming color, sRGB (236, 138, 0), at 25 %.
struct PhotoFilterAdjustment {
  int lab_l{6719};
  int lab_a{3314};
  int lab_b{7279};
  int density{25};
  bool preserve_luminosity{true};
  friend bool operator==(const PhotoFilterAdjustment&, const PhotoFilterAdjustment&) = default;
};
[[nodiscard]] PhotoFilterAdjustment clamp_photo_filter(PhotoFilterAdjustment settings) noexcept;
// The filter color in sRGB bytes, and the settings with the filter color set from sRGB.
[[nodiscard]] RgbColor photo_filter_color(const PhotoFilterAdjustment& settings);
[[nodiscard]] std::array<std::array<float, 3>, 3> linear_photo_filter_matrix(const PhotoFilterAdjustment& settings);
[[nodiscard]] PhotoFilterAdjustment photo_filter_with_color(PhotoFilterAdjustment settings, RgbColor color);
// One color through the filter on the 0..255 scale (docs/adjustment-kinds.md, "Photo
// Filter"): each XYZ (D50) component is scaled toward the filter's by the density, and
// Preserve Luminosity puts the source luma back. byte_stages rounds the intermediate values
// as Photoshop's 8-bit path does; the deep path passes false. Unclamped final rounding.
[[nodiscard]] std::array<double, 3> photo_filter_transfer(const PhotoFilterAdjustment& settings, double red,
                                                          double green, double blue, bool byte_stages);

// Photoshop's Gradient Map ('grdm'): each pixel's luma, round((30R + 59G + 11B) / 100),
// picks a color off a solid gradient (opacity stops are kept but unused, as in Photoshop).
// Reverse and the Classic/Perceptual/Linear method apply; Dither is kept for the file only.
struct GradientMapAdjustment {
  LayerStyleGradient gradient{default_gradient_map_gradient()};
  friend bool operator==(const GradientMapAdjustment&, const GradientMapAdjustment&) = default;
  // Photoshop's new Gradient Map: black to white, Classic, 100 % smoothness.
  [[nodiscard]] static LayerStyleGradient default_gradient_map_gradient();
};
// An imported Classic gradient sampled in its original document space. Offsets and stops
// remain editable in the ordinary gradient. Renderers use this ramp while they still match.
struct NativeGradientMap {
  enum class Space { Gray, Cmyk, Lab };
  static constexpr std::size_t kIntervals = 1024;
  Space space{Space::Gray};
  LayerStyleGradient original;
  std::array<std::array<std::uint16_t, 3>, kIntervals + 1> display{};
  // Inverted native ink samples, only for CMYK (255/65535 is paper).
  std::vector<std::array<std::uint16_t, 4>> inks;
};
[[nodiscard]] std::array<std::uint16_t, 4> native_gradient_inks(const NativeGradientMap& ramp, double position);
// The mapped color for an 8-bit pixel, and the unrounded mapping (0..255 scale) for the deep path.
[[nodiscard]] RgbColor gradient_map_color(const GradientMapAdjustment& settings, RgbColor color);
[[nodiscard]] std::array<double, 3> gradient_map_transfer(const GradientMapAdjustment& settings, double red,
                                                          double green, double blue);

// Photoshop's Black & White ('blwh'): six weights, -200..300 %, for the reds, yellows,
// greens, cyans, blues and magentas, and an optional tint. Each pixel's gray is its smallest
// channel plus (middle - smallest) times the weight of the secondary color its two largest
// channels make and (largest - middle) times the weight of its largest channel's primary.
// The tint takes the tint color to that gray's luma (PDF SetLum). Defaults are Photoshop's.
// The weights come from the user only: no Auto weights or single-control weight path
// (docs/legal-constraints.md, "Adjustment layers").
struct BlackWhiteAdjustment {
  int reds{40};
  int yellows{60};
  int greens{40};
  int cyans{60};
  int blues{20};
  int magentas{80};
  bool tint{false};
  RgbColor tint_color{225, 211, 179};
  friend bool operator==(const BlackWhiteAdjustment&, const BlackWhiteAdjustment&) = default;
};
[[nodiscard]] BlackWhiteAdjustment clamp_black_white(BlackWhiteAdjustment settings) noexcept;
// One color on the 0..255 scale. Integer depths follow their gray/tint quantization.
// The linear float path accepts signed channels and preserves values above white.
[[nodiscard]] std::array<double, 3> black_white_transfer(const BlackWhiteAdjustment& settings, double red,
                                                         double green, double blue, BitDepth depth);

// The Black & White dialog's built-in presets (#528): fixed settings the user picks from, in
// dialog order, the neutral ones (Tint off) first, then the tinted ones (Tint on with their
// color). `id` is permanent (`black_white.*`, tinted `black_white.tinted.*`); `name` is a
// PATCHY_TRANSLATE_NOOP("QObject", ...) source.
struct BlackWhitePreset {
  const char* id;
  const char* name;
  std::array<int, 6> weights;  // reds, yellows, greens, cyans, blues, magentas
  bool tint{false};
  RgbColor tint_color{};
};
[[nodiscard]] std::span<const BlackWhitePreset> builtin_black_white_presets() noexcept;
// `settings` with the preset's six weights and its Tint state: a neutral preset clears Tint
// (the tint color stays for the next time Tint is ticked), a tinted one sets Tint and its color.
[[nodiscard]] BlackWhiteAdjustment black_white_with_preset(BlackWhiteAdjustment settings,
                                                           const BlackWhitePreset& preset) noexcept;
// The preset `settings` equals (weights, Tint, and the tint color when tinted), or nullptr.
[[nodiscard]] const BlackWhitePreset* matching_black_white_preset(const BlackWhiteAdjustment& settings) noexcept;

// The tint color as the dialog's Hue and Saturation sliders show it. Tint keeps only the
// color's hue and colorfulness (it takes the color to each pixel's gray by SetLum), so
// Saturation is the chroma, largest minus smallest channel, as a percent of 255, and Hue is
// its hue in whole degrees (`fallback_hue` for a gray). black_white_tint_color builds the
// color with that hue and chroma near mid luma; it is stored as the usual tint RGB, so the
// PSD block and the layer metadata are unchanged.
struct BlackWhiteTintHueSaturation {
  int hue{0};         // 0..359 degrees
  int saturation{0};  // 0..100 percent
};
[[nodiscard]] BlackWhiteTintHueSaturation black_white_tint_hue_saturation(RgbColor color,
                                                                          int fallback_hue = 0) noexcept;
[[nodiscard]] RgbColor black_white_tint_color(int hue, int saturation) noexcept;

// How much each Black & White weight (reds, yellows, greens, cyans, blues, magentas) acts on
// `pixels`, for the dialog's measurement only: per pixel, the (largest - middle) span goes to the
// largest channel's primary and the (middle - smallest) span to the secondary of the two
// largest, as black_white_transfer weighs them, times alpha; summed and normalized to 1. All
// zero for an empty or colorless buffer. Reads at most about `max_samples` pixels on an even
// grid, at any depth. Informational: nothing derives weights from it
// (docs/legal-constraints.md, "Adjustment layers").
[[nodiscard]] std::array<double, 6> black_white_weight_influence(const PixelBuffer& pixels,
                                                                 std::int64_t max_samples = 40000);

// A sampled RGB-to-RGB 3D table, as Photoshop renders a Color Lookup ('clrL'): the layer's
// ICC profile sampled at its own grid, 16-bit nodes, tetrahedral interpolation (trilinear
// for a two-point grid)
// (docs/adjustment-kinds.md, "Color Lookup"). Tables are applied exactly as stored, never
// edited (docs/legal-constraints.md, "Adjustment layers").
struct ColorLookupTable {
  std::string id;  // content hash; layer metadata carries only this
  int size{0};     // grid points per axis, 2..256
  // (r + g * size + b * size * size) * 3 + channel, 0..65535.
  std::vector<std::uint16_t> values;
  // The LUT file the table came from, embedded with a Patchy-made lookup as Photoshop
  // embeds it: "cube" or "3dl" and the file's bytes. Empty for tables read from a profile.
  std::string source_format;
  std::vector<std::uint8_t> source;
  [[nodiscard]] bool valid() const noexcept;
  // One color on the 0..255 scale, unrounded.
  [[nodiscard]] std::array<double, 3> apply(double red, double green, double blue) const noexcept;
};
// Parses a 3D LUT file a user picked: Adobe/Resolve `.cube` (LUT_3D_SIZE, default 0..1
// domain, red fastest) or Autodesk `.3dl` (a first row of input positions, then integer
// rows with blue fastest, scaled by the output bit depth the values imply). The table keeps
// the file's bytes. Nullopt with a reason when the file is not a supported 3D LUT.
struct ColorLookupFileResult {
  std::shared_ptr<const ColorLookupTable> table;
  std::string error;
};
[[nodiscard]] ColorLookupFileResult parse_color_lookup_file(std::span<const std::uint8_t> bytes,
                                                            std::string_view extension);
// Builds a table and its content id; null when the grid is unusable.
[[nodiscard]] std::shared_ptr<const ColorLookupTable> make_color_lookup_table(int size,
                                                                              std::vector<std::uint16_t> values);
// The tables of the documents opened in this process, by id (as for ink spaces). A table
// that is not registered leaves the adjustment as identity.
void register_color_lookup_table(std::shared_ptr<const ColorLookupTable> table);
[[nodiscard]] std::shared_ptr<const ColorLookupTable> find_color_lookup_table(std::string_view id);
// Photoshop's Color Lookup: a table and the look's display name. No table is identity,
// which is also how Photoshop renders a 'clrL' block without a profile.
struct ColorLookupAdjustment {
  std::shared_ptr<const ColorLookupTable> table;
  std::string name;
  friend bool operator==(const ColorLookupAdjustment& a, const ColorLookupAdjustment& b) {
    return (a.table == nullptr ? std::string() : a.table->id) == (b.table == nullptr ? std::string() : b.table->id) &&
           a.name == b.name;
  }
};

// Photoshop's Selective Color ('selc'): a cyan, magenta, yellow and black correction
// (-100..100 %) for each of nine color ranges, applied Relative (scaled by how much of the
// ink the color already has) or Absolute (docs/adjustment-kinds.md, "Selective Color").
enum class SelectiveColorRange { Reds, Yellows, Greens, Cyans, Blues, Magentas, Whites, Neutrals, Blacks };
struct SelectiveColorCorrection {
  int cyan{0};
  int magenta{0};
  int yellow{0};
  int black{0};
  friend bool operator==(const SelectiveColorCorrection&, const SelectiveColorCorrection&) = default;
};
struct SelectiveColorAdjustment {
  bool absolute{false};
  // In SelectiveColorRange order.
  std::array<SelectiveColorCorrection, 9> ranges{};
  [[nodiscard]] bool has_effect() const noexcept;
  friend bool operator==(const SelectiveColorAdjustment&, const SelectiveColorAdjustment&) = default;
};
[[nodiscard]] SelectiveColorAdjustment clamp_selective_color(SelectiveColorAdjustment settings) noexcept;
// One color on the 0..255 scale, unrounded.
[[nodiscard]] std::array<double, 3> selective_color_transfer(const SelectiveColorAdjustment& settings, double red,
                                                             double green, double blue);

// Photoshop's Vibrance ('vibA'): Vibrance and Saturation, -100..100 each. Two algorithms,
// as Photoshop 27's Use Legacy box picks them. Legacy: Saturation is Photoshop's own
// linear-light scale; Vibrance is Patchy's fixed curve of each pixel's saturation, brightness
// and hue, fitted to Photoshop within a measured tolerance (docs/adjustment-kinds.md,
// "Vibrance"). Newer (`newer_algorithm`, the file's useLegacy false): Patchy's own fit of
// Photoshop 2027's Vibrance and Saturation (docs/adjustment-kinds-photoshop-27.md, "Newer
// Vibrance and Saturation"). Temperature and Tint are the two sliders Photoshop 27 added to
// the same block, -100..100 each: together they set one white point, and that white balance
// runs before Vibrance and Saturation in both ("Temperature and Tint" there).
struct VibranceAdjustment {
  int vibrance{0};
  int saturation{0};
  int temperature{0};
  int tint{0};
  // Use Legacy unticked: the newer Vibrance and Saturation (Photoshop 27's default for a new
  // layer, stored as useLegacy false). With both at 0 the two algorithms render the same.
  bool newer_algorithm{false};
  [[nodiscard]] bool has_effect() const noexcept {
    return vibrance != 0 || saturation != 0 || temperature != 0 || tint != 0;
  }
  friend bool operator==(const VibranceAdjustment&, const VibranceAdjustment&) = default;
};
[[nodiscard]] VibranceAdjustment clamp_vibrance(VibranceAdjustment settings) noexcept;
// One color on the 0..255 scale, unrounded. `linear_values` is the 32-bit case, where the
// values are linear light: Temperature and Tint then work on them as they are (Photoshop has
// no Color and Vibrance at 32 bits to follow), and Vibrance and Saturation as before.
[[nodiscard]] std::array<double, 3> vibrance_transfer(const VibranceAdjustment& settings, double red, double green,
                                                      double blue, bool linear_values = false);
// Temperature and Tint alone on one color in linear sRGB light (0..1 in, 0..1 out): a fixed
// map of the color and the two slider values (src/core/adjustment_temperature_tint.cpp).
[[nodiscard]] std::array<double, 3> temperature_tint_transfer(int temperature, int tint,
                                                              const std::array<double, 3>& linear_rgb);
// The newer algorithm on one color in linear sRGB light (0..1 in, 0..1 out): Temperature and
// Tint, Saturation, then Vibrance, each a fixed map of the color's own values and the slider.
[[nodiscard]] std::array<double, 3> color_vibrance_transfer(const VibranceAdjustment& settings,
                                                            const std::array<double, 3>& linear_rgb);
// The White Balance eyedropper: the Temperature and Tint (each -100..100) that bring this one
// color (0..255 sRGB) closest to gray through temperature_tint_transfer. It only picks the two
// slider values; the picture is then changed by the same fixed map as the sliders
// (docs/legal-constraints.md, "Adjustment layers").
[[nodiscard]] std::array<int, 2> neutral_temperature_tint(double red, double green, double blue);

// Photoshop 2027's Grain ('grnA'): Amount, Size and Roughness, 0..100 each, and the seed that
// picks the pattern. The one adjustment that depends on a pixel's position, so it has no
// color-only transfer: core/grain.hpp makes the values (docs/adjustment-kinds-photoshop-27.md,
// "Grain"; the limits on its controls and construction are in docs/legal-constraints.md).
struct GrainAdjustment {
  int amount{0};
  int size{25};
  int roughness{50};
  // Set once when the layer is made and stored with it, so the grain never moves between
  // renders, saves or slider changes.
  std::int32_t seed{0};
  [[nodiscard]] bool has_effect() const noexcept { return amount > 0; }
  friend bool operator==(const GrainAdjustment&, const GrainAdjustment&) = default;
};
[[nodiscard]] GrainAdjustment clamp_grain(GrainAdjustment settings) noexcept;
// A seed for a new layer from any random bits: never zero, which Photoshop replaces with one
// of its own.
[[nodiscard]] std::int32_t grain_seed_from_bits(std::uint64_t bits) noexcept;

// Clarity, -100 to 100: the Clarity half of Photoshop 2027's Clarity and Dehaze ('clrd'). It
// compares a pixel with a blur of the picture around it, so it has no color-only transfer:
// core/clarity.hpp (docs/adjustment-kinds-photoshop-27-clarity.md). There is no Dehaze, and
// docs/legal-constraints-adjustments.md says why none may be added.
inline constexpr int kClarityRange = 100;
struct ClarityAdjustment {
  int clarity{0};
  [[nodiscard]] bool has_effect() const noexcept { return clarity != 0; }
  friend bool operator==(const ClarityAdjustment&, const ClarityAdjustment&) = default;
};
[[nodiscard]] ClarityAdjustment clamp_clarity(ClarityAdjustment settings) noexcept;

// Both Photoshop algorithms are modeled. Modern mode (Photoshop's default,
// use_legacy false) takes brightness -150..150 and contrast -50..100; legacy
// mode takes -100..100 for both. Old Patchy documents and 'brit'-only PSDs
// load as legacy so their render is unchanged.
inline constexpr int kBrightnessContrastLegacyRange = 100;
inline constexpr int kModernBrightnessRange = 150;
inline constexpr int kModernContrastMin = -50;
inline constexpr int kModernContrastMax = 100;
// Brightness/Contrast's newest version, Light (Photoshop 2027): Exposure in hundredths of a stop
// (-5 to 5 stops) and five sliders of -100 to 100. It depends on the picture under the layer
// (core/light_adjustment.hpp) and exists only in 8 and 16-bit RGB.
inline constexpr int kLightExposureRange = 500;
inline constexpr int kLightSliderRange = 100;
struct LightAdjustment {
  int exposure_hundredths{0};
  int contrast{0};
  int highlights{0};
  int shadows{0};
  int whites{0};
  int blacks{0};
  [[nodiscard]] bool has_effect() const noexcept { return *this != LightAdjustment{}; }
  friend bool operator==(const LightAdjustment&, const LightAdjustment&) = default;
};
[[nodiscard]] LightAdjustment clamp_light(LightAdjustment settings) noexcept;
struct BrightnessContrastAdjustment {
  int brightness{0};
  int contrast{0};
  bool use_legacy{false};
  // Set: this is the Light version and the three fields above take no part.
  std::optional<LightAdjustment> light{};
  friend bool operator==(const BrightnessContrastAdjustment&, const BrightnessContrastAdjustment&) = default;
};
// Clamps both sliders into the active mode's Photoshop range.
[[nodiscard]] BrightnessContrastAdjustment clamp_brightness_contrast(BrightnessContrastAdjustment settings);

struct AdjustmentSettings {
  AdjustmentKind kind{AdjustmentKind::Levels};
  LevelsAdjustment levels{};
  CurvesAdjustment curves{};
  HueSaturationAdjustment hue_saturation{};
  ColorBalanceAdjustment color_balance{};
  PosterizeAdjustment posterize{};
  ThresholdAdjustment threshold{};
  BrightnessContrastAdjustment brightness_contrast{};
  ExposureAdjustment exposure{};
  ChannelMixerAdjustment channel_mixer{};
  PhotoFilterAdjustment photo_filter{};
  GradientMapAdjustment gradient_map{};
  BlackWhiteAdjustment black_white{};
  ColorLookupAdjustment color_lookup{};
  SelectiveColorAdjustment selective_color{};
  VibranceAdjustment vibrance{};
  GrainAdjustment grain{};
  ClarityAdjustment clarity{};
  // Set for an adjustment layer that came from a CMYK document whose profile could be
  // read: the channel-wise kinds (Levels, Curves, Invert, Posterize, Brightness/Contrast,
  // Exposure) then run on the four inks instead of on RGB. See core/ink_space.hpp.
  std::shared_ptr<const InkSpace> ink_space;
  std::shared_ptr<const NativeGradientMap> native_gradient_map;
};
// Display RGB on the 0..255 scale, for the stored native gradient of these settings.
[[nodiscard]] std::array<double, 3> apply_native_gradient_map(const AdjustmentSettings& settings,
                                                             double red, double green, double blue);
// True for Brightness/Contrast's Light version. No color-only function can apply it: it reads
// the picture (core/light_adjustment.hpp, render/light_render.hpp).
[[nodiscard]] bool adjustment_is_light(const AdjustmentSettings& settings) noexcept;
// True when `settings` runs in its ink space (it has one and its kind is channel-wise).
[[nodiscard]] bool adjustment_runs_in_ink_space(const AdjustmentSettings& settings) noexcept;
// True when Photoshop evaluates `settings` in the source CMYK or gray space, so an RGB save
// changes its result: the ink-space kinds plus a Grayscale document's Exposure.
[[nodiscard]] bool adjustment_depends_on_source_color_mode(const AdjustmentSettings& settings) noexcept;

// Levels record math shared by the UI dialogs and the PSD lvls codec: the
// single source of truth for the clamp ranges (black_input 0..254,
// white_input black_input+1..255, gamma_percent 10..999, black_output 0..255,
// white_output black_output..255). NOTE: the per-channel transfer FORMULA is
// deliberately not shared: core's levels_channel rounds through a float
// (clamp_byte) while the UI preview's map_levels_value lrounds the double,
// and the two differ by 1/255 on real inputs (e.g. value 4, record
// {0,45,121%,0,255} -> 35 vs 34).
// The gamma stage every Levels transfer shares: normalized 0..1 in and out, gamma > 0
// (Photoshop's power curve with its near-black toe; see the definition).
[[nodiscard]] double levels_gamma_curve(double normalized, double gamma);
// Photoshop's Color Balance is one Levels record per channel, built from all three tone
// triples (calibrated against Photoshop 2026; docs/adjustments-calibration.md, "Color
// Balance"). It stays per channel with Preserve Luminosity on, so it always has a LUT.
struct ColorBalanceChannelLevels {
  int black_input{0};
  int white_input{255};
  int gamma_exponent{0};  // gamma = 2^(exponent/100), stored to two decimals as Levels does
};
[[nodiscard]] std::array<ColorBalanceChannelLevels, 3> color_balance_channel_levels(
    const ColorBalanceAdjustment& settings);
// byte_points rounds the black/white-point stage to whole levels before the gamma, as
// Photoshop's 8-bit pipeline does; the continuous deep path passes false.
[[nodiscard]] double color_balance_transfer(double value, ColorBalanceChannelLevels levels, bool byte_points);
[[nodiscard]] LevelsRecord clamp_levels_record(LevelsRecord record);
[[nodiscard]] LevelsRecord levels_master_record(LevelsAdjustment settings);
void set_levels_master_record(LevelsAdjustment& settings, LevelsRecord record);
[[nodiscard]] LevelsRecord levels_record_for_channel(const LevelsAdjustment& settings, LevelsChannel channel);
void set_levels_record_for_channel(LevelsAdjustment& settings, LevelsChannel channel, LevelsRecord record);

// Curves always carry two to nineteen points per channel, sorted by input.
// Duplicate inputs are resolved in favor of the last supplied point. Inputs
// outside the first/last control point clamp to that endpoint's output.
[[nodiscard]] CurveControlPoints normalized_curve_control_points(CurveControlPoints points);
[[nodiscard]] const CurveControlPoints& curve_points_for_channel(const CurvesAdjustment& curves,
                                                                 CurvesChannel channel) noexcept;
void set_curve_points_for_channel(CurvesAdjustment& curves, CurvesChannel channel, CurveControlPoints points);
[[nodiscard]] CurvesAdjustment curves_adjustment_from_legacy_outputs(int shadow_output, int midtone_output,
                                                                     int highlight_output);
// Rebuilds the component curves from sampled black/neutral/white points. Like
// Photoshop's Curves eyedroppers, this replaces prior hand-drawn geometry
// instead of layering an ambiguous point onto it.
[[nodiscard]] CurvesAdjustment curves_adjustment_from_eyedropper_samples(
    const CurvesEyedropperSamples& samples);
// The same samples as Levels (#589): each color channel's record gets the sampled black and
// white inputs and the gamma that maps the gray sample's channel to mid-gray between them;
// the composite record and the output levels are left as `settings` has them.
[[nodiscard]] LevelsAdjustment levels_adjustment_from_eyedropper_samples(LevelsAdjustment settings,
                                                                        const CurvesEyedropperSamples& samples);

// The single shared formulas between the destructive catalog filters
// (filter_engine.cpp delegates here) and the adjustment layers: rounding is
// lround-based to match the historical filter_clamp_byte semantics, and
// threshold operates on the (30r + 59g + 11b) / 100 luminance rounded half up.
[[nodiscard]] std::uint8_t posterize_channel_value(std::uint8_t value, int levels);
[[nodiscard]] int threshold_luminance(std::uint8_t red, std::uint8_t green, std::uint8_t blue);
// The deep (16/32-bit, 0..255 scale) form: true where the rounded luminance reaches
// `level`, i.e. 30R + 59G + 11B >= 100 * level - 50. On 8-bit-exact values it agrees
// with threshold_luminance(...) >= level exactly (the sum is an exact integer).
[[nodiscard]] bool threshold_reached(double red, double green, double blue, int level) noexcept;
// Photoshop Brightness/Contrast, both algorithms calibrated against PS 2026
// ramp captures (July 2026). DELIBERATELY different from the destructive
// patchy.filters.brightness_contrast formula (which is byte-pinned and keeps
// its historical linear (100+c)/100 slope for positive contrast): the
// adjustment layer round-trips as a native Photoshop record, so it must
// render Photoshop's math, like the Levels dual-formula precedent. The
// modern (use_legacy false) model is the full closed form recovered from
// 300 16-bit ramp captures; see docs/adjustments-calibration.md "Modern Brightness/Contrast".
[[nodiscard]] std::uint8_t brightness_contrast_channel_value(std::uint8_t value, int brightness, int contrast,
                                                             bool use_legacy);

// Continuous forms of the transfers above for 16 and 32-bit documents
// (core/adjustment_deep.hpp): the same formulas on the 0..255 scale without the final
// rounding. The 8-bit functions above do not go through these.
[[nodiscard]] double levels_record_transfer(double value, LevelsRecord record);
[[nodiscard]] double brightness_contrast_transfer(double value, int brightness, int contrast, bool use_legacy);
[[nodiscard]] double exposure_transfer(double value, ExposureAdjustment settings);
[[nodiscard]] double exposure_gray_transfer(double value, ExposureAdjustment settings);
// Photoshop's deep (16 and 32-bit) Hue/Saturation as a continuous map of 0..255
// values: apply_hue_saturation's 1530-step wheel and in-gamut chroma limit, with the
// deep rules Photoshop 2026 uses instead of its 8-bit ones (exact lightness percent,
// unrounded hue rotation, its own saturation multipliers; docs/high-bit-depth-compositor.md).
// With unbounded set there is no chroma limit and no 0..255 clamp, as in Photoshop's
// 32-bit Hue/Saturation (deep corpus adj-huesat-32). nullopt for Colorize, which has
// no continuous form here.
[[nodiscard]] std::optional<std::array<double, 3>> hue_saturation_transfer(std::array<double, 3> color,
                                                                           const HueSaturationAdjustment& settings,
                                                                           bool unbounded);

[[nodiscard]] bool layer_is_adjustment(const Layer& layer);
// The placeholder kind token ("vibrance", "black_white", "photo_filter", "channel_mixer",
// "color_lookup", "gradient_map", "selective_color") for a Photoshop adjustment block key
// whose block Patchy keeps but could not read, or nullptr; a Grain ('grnA') block holding a
// key Patchy does not know gives "grain". A Clarity and Dehaze ('clrd') block that uses Dehaze
// or holds such a key gives "clarity_dehaze" (GitHub issue 802). The PSD reader also sets
// "color_vibrance" for a readable 'vibA' block holding a key Patchy does not know, and "light"
// for a Brightness/Contrast descriptor in Photoshop 27's Light mode that holds such a key or
// sits in a CMYK, Grayscale or Lab file, where Photoshop has no Light (GitHub issue 894).
[[nodiscard]] const char* photoshop_placeholder_adjustment_kind(std::string_view block_key) noexcept;
// The layer's placeholder kind token, or empty when it is not an adjustment placeholder.
[[nodiscard]] std::string_view adjustment_placeholder_kind(const Layer& layer);
// A Photoshop adjustment Patchy keeps without applying it. The model holds it as a pixel layer,
// but the saved record stays an adjustment and Photoshop shows no pixels put on one, so nothing
// that writes a layer's pixels may take it (docs/adjustment-kinds-placeholders.md). Its mask,
// name, opacity, blend mode and place in the stack are edited like any layer's.
[[nodiscard]] bool layer_is_adjustment_placeholder(const Layer& layer);
// A placeholder an older Patchy let paint onto whose pixels are now all transparent (Clear, Cut)
// becomes the empty layer it was read as, so the writer gives it an adjustment record again.
// False when it changed nothing.
bool empty_cleared_adjustment_placeholder(Layer& layer);
[[nodiscard]] std::string adjustment_kind_key(AdjustmentKind kind);
[[nodiscard]] std::string adjustment_display_name(AdjustmentKind kind);
[[nodiscard]] std::optional<AdjustmentKind> adjustment_kind_from_key(std::string_view key);
[[nodiscard]] std::optional<AdjustmentSettings> adjustment_settings_from_layer(const Layer& layer);
void configure_adjustment_layer(Layer& layer, const AdjustmentSettings& settings);
// Grain and Clarity have no color-only form and leave the color as it is here (apply_grain,
// core/grain.hpp; ClarityTransfer, core/clarity.hpp).
[[nodiscard]] RgbColor apply_adjustment_to_color(RgbColor color, const AdjustmentSettings& settings);
void apply_adjustment_to_pixels(PixelBuffer& pixels, const AdjustmentSettings& settings);
[[nodiscard]] bool adjustment_has_effect(const AdjustmentSettings& settings);

// Exact per-channel 256-entry lookup for channel-separable adjustments
// (Levels, Curves, Color Balance): lut.red[v] equals the per-pixel math's red
// output for any pixel whose red input is v, so the LUT path is bit-identical
// at a fraction of the cost. nullopt for Hue/Saturation, whose channels mix
// through HSL.
struct AdjustmentLut {
  std::array<std::uint8_t, 256> red{};
  std::array<std::uint8_t, 256> green{};
  std::array<std::uint8_t, 256> blue{};
};
[[nodiscard]] std::array<std::uint8_t, 256> build_curve_lut(const CurveControlPoints& points);
[[nodiscard]] AdjustmentLut build_curves_lut(const CurvesAdjustment& curves);
[[nodiscard]] std::optional<AdjustmentLut> build_adjustment_lut(const AdjustmentSettings& settings);

}  // namespace patchy
