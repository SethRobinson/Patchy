#include "formats/pdf_content.hpp"

#include "color/color_management.hpp"
#include "formats/pdf_function.hpp"
#include "support/translate_noop.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>

namespace patchy::pdf {
namespace {

using formats::map_point;
using formats::multiply;

// The unmapped-font note is built from these around the font names (unmapped_font_notice).
constexpr char kUnmappedFontPrefix[] = "Some PDF text used a font with no Unicode mapping and could not be recovered as text (";
constexpr char kUnmappedFontSuffix[] = ").";

// A /BaseFont as the note names it: the subset tag (six capitals and '+') dropped.
[[nodiscard]] std::string font_display_name(const std::string& base_font) {
  if (base_font.size() > 7 && base_font[6] == '+' &&
      std::all_of(base_font.begin(), base_font.begin() + 6, [](char c) { return c >= 'A' && c <= 'Z'; })) {
    return base_font.substr(7);
  }
  return base_font;
}

// --- Colour spaces -------------------------------------------------------------

enum class SpaceKind { Gray, Rgb, Cmyk, Indexed, Separation, Lab, Pattern, Unknown };

struct ColorSpace {
  SpaceKind kind{SpaceKind::Gray};
  int components{1};
  // Indexed: the base space's components and the decoded lookup table.
  std::shared_ptr<ColorSpace> base;
  std::vector<std::uint8_t> lookup;
  int high_value{0};
  // Pattern: the space patterns paint through, when the pattern is uncoloured.
  Object pattern_dict;
  // Separation/DeviceN: the tint transform into `base` (reused as the alternate
  // space). Null when the function could not be loaded; the grey fallback applies.
  std::shared_ptr<PdfFunction> tint;
  // ICCBased with four components: the embedded profile. Null for DeviceCMYK and for a
  // profile that could not be used, which convert through the working CMYK space.
  std::shared_ptr<const CmykWorkingSpace> cmyk_profile;
};

RgbColor to_rgb_color(double red, double green, double blue) {
  const auto clamp_byte = [](double value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0, 1.0) * 255.0));
  };
  return RgbColor{clamp_byte(red), clamp_byte(green), clamp_byte(blue)};
}

// CMYK to sRGB through a CMYK space: the profile an ICCBased space embeds, else Patchy's
// working CMYK space (docs/cmyk.md), the profile every other untagged CMYK number in the
// application goes through. Without a profile that space is the ink formula
// ((1 - ink) * (1 - black)), which is what this reader always used; with one, process
// colours come out as Illustrator and other PDF readers show them instead of neon.
RgbColor cmyk_to_rgb(const CmykWorkingSpace& space, double cyan, double magenta, double yellow, double black) {
  const auto percent = [](double ink) { return std::clamp(ink, 0.0, 1.0) * 100.0; };
  return space.rgb_from_cmyk(CmykPercent{percent(cyan), percent(magenta), percent(yellow), percent(black)});
}

BlendMode blend_mode_from_name(std::string_view name) {
  // Clause 11.3.5. The names match Patchy's modes one for one except Compatible,
  // which is a legacy alias for Normal.
  if (name == "Multiply") return BlendMode::Multiply;
  if (name == "Screen") return BlendMode::Screen;
  if (name == "Overlay") return BlendMode::Overlay;
  if (name == "Darken") return BlendMode::Darken;
  if (name == "Lighten") return BlendMode::Lighten;
  if (name == "ColorDodge") return BlendMode::ColorDodge;
  if (name == "ColorBurn") return BlendMode::ColorBurn;
  if (name == "HardLight") return BlendMode::HardLight;
  if (name == "SoftLight") return BlendMode::SoftLight;
  if (name == "Difference") return BlendMode::Difference;
  if (name == "Exclusion") return BlendMode::Exclusion;
  if (name == "Hue") return BlendMode::Hue;
  if (name == "Saturation") return BlendMode::Saturation;
  if (name == "Color") return BlendMode::Color;
  if (name == "Luminosity") return BlendMode::Luminosity;
  return BlendMode::Normal;
}

// --- Graphics state ------------------------------------------------------------

struct TextState {
  double character_spacing{0.0};
  double word_spacing{0.0};
  double horizontal_scale{1.0};
  double leading{0.0};
  double font_size{0.0};
  double rise{0.0};
  int render_mode{0};
  std::string font_resource;
};

struct GraphicsState {
  Affine ctm;
  ColorSpace fill_space;
  ColorSpace stroke_space;
  Paint fill;
  Paint stroke;
  StrokeStyle stroke_style;
  BlendMode blend{BlendMode::Normal};
  VectorPath clip;
  bool has_clip{false};
  // Changes whenever the clip does, so two moments can be compared without comparing paths.
  std::uint64_t clip_id{0};
  // The soft mask in force: 0 for none, else one past its index in the interpreter's list.
  std::size_t soft_mask{0};
  TextState text;
};

// --- Path building -------------------------------------------------------------

// Accumulates PDF path operators into a core VectorPath, mapping through the CTM as
// it goes so the result is already in document space (core anchors are absolute).
class PathBuilder {
public:
  void move_to(const Affine& ctm, double x, double y) {
    flush();
    const auto point = map_point(ctm, x, y);
    current_.anchors.clear();
    current_.closed = false;
    append_anchor(point[0], point[1]);
    open_ = true;
    start_x_ = x;
    start_y_ = y;
    last_x_ = x;
    last_y_ = y;
  }

  void line_to(const Affine& ctm, double x, double y) {
    if (!open_) {
      move_to(ctm, x, y);
      return;
    }
    const auto point = map_point(ctm, x, y);
    append_anchor(point[0], point[1]);
    last_x_ = x;
    last_y_ = y;
  }

  // A cubic segment: the previous anchor gains an outgoing handle, the new anchor an
  // incoming one, which is exactly how core stores beziers.
  void curve_to(const Affine& ctm, double c1x, double c1y, double c2x, double c2y, double x, double y) {
    if (!open_) {
      move_to(ctm, c1x, c1y);
    }
    const auto control1 = map_point(ctm, c1x, c1y);
    const auto control2 = map_point(ctm, c2x, c2y);
    const auto end = map_point(ctm, x, y);
    if (!current_.anchors.empty()) {
      auto& previous = current_.anchors.back();
      previous.out_x = control1[0];
      previous.out_y = control1[1];
    }
    append_anchor(end[0], end[1]);
    auto& anchor = current_.anchors.back();
    anchor.in_x = control2[0];
    anchor.in_y = control2[1];
    last_x_ = x;
    last_y_ = y;
  }

  void close() {
    if (open_ && current_.anchors.size() > 1) {
      current_.closed = true;
      flush();
      // PDF leaves the current point at the subpath start after `h`.
      open_ = false;
      last_x_ = start_x_;
      last_y_ = start_y_;
    }
  }

  void rectangle(const Affine& ctm, double x, double y, double width, double height) {
    flush();
    current_.anchors.clear();
    for (const auto& corner : {std::pair{x, y}, std::pair{x + width, y}, std::pair{x + width, y + height},
                               std::pair{x, y + height}}) {
      const auto point = map_point(ctm, corner.first, corner.second);
      append_anchor(point[0], point[1]);
    }
    current_.closed = true;
    flush();
    open_ = false;
    last_x_ = x;
    last_y_ = y;
  }

  [[nodiscard]] VectorPath take(bool even_odd) {
    flush();
    // Even-odd is core's within-group rule, so every subpath shares group 0.
    // Nonzero needs the containment decomposition, which the sink applies because
    // it owns the shared helper; the flag rides along on fill_rule_value.
    for (auto& subpath : path_.subpaths) {
      subpath.shape_group = 0;
      subpath.op = PathCombineOp::Add;
    }
    path_.fill_rule_value = even_odd ? 1 : 0;
    auto result = std::move(path_);
    path_ = VectorPath{};
    open_ = false;
    return result;
  }

  [[nodiscard]] bool empty() const noexcept { return path_.subpaths.empty() && current_.anchors.empty(); }
  [[nodiscard]] double current_x() const noexcept { return last_x_; }
  [[nodiscard]] double current_y() const noexcept { return last_y_; }
  [[nodiscard]] bool has_current_point() const noexcept { return open_ || !path_.subpaths.empty(); }

  void reset() {
    path_ = VectorPath{};
    current_ = PathSubpath{};
    open_ = false;
  }

private:
  void append_anchor(double x, double y) {
    PathAnchor anchor;
    anchor.anchor_x = x;
    anchor.anchor_y = y;
    anchor.in_x = x;
    anchor.in_y = y;
    anchor.out_x = x;
    anchor.out_y = y;
    current_.anchors.push_back(anchor);
  }

  void flush() {
    if (current_.anchors.size() >= 2) {
      path_.subpaths.push_back(current_);
    }
    current_ = PathSubpath{};
  }

  VectorPath path_;
  PathSubpath current_;
  bool open_{false};
  double start_x_{0.0};
  double start_y_{0.0};
  double last_x_{0.0};
  double last_y_{0.0};
};

// --- The interpreter -----------------------------------------------------------

class Interpreter {
public:
  Interpreter(const File& file, const ContentOptions& options, ContentSink& sink)
      : file_(file), options_(options), sink_(sink) {}

  void run(std::span<const std::uint8_t> content, const Object& resources, int form_depth) {
    if (form_depth > options_.maximum_form_depth) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF form was nested too deeply and was skipped."));
      return;
    }
    Lexer lexer(content);
    std::vector<Object> operands;

    while (primitives_ < options_.maximum_primitives) {
      const auto before = lexer.position();
      auto token = lexer.next();
      if (!token.has_value() || lexer.position() == before) {
        break;
      }
      if (!token->is_keyword()) {
        if (operands.size() < 64) {
          operands.push_back(std::move(token->object));
        }
        continue;
      }
      // "BI ... ID <bytes> EI" needs the raw byte range, so it is handled by the
      // lexer position rather than by operand collection.
      if (token->keyword == "BI") {
        read_inline_image(lexer, resources);
        operands.clear();
        continue;
      }
      execute(token->keyword, operands, resources, form_depth);
      operands.clear();
    }
    if (form_depth == 0) {
      emit_open_run();
      sync_soft_mask(0);
    }
  }

  // The content of a soft mask's group (execute_soft_mask_group): the form's stream under
  // this interpreter's CTM, clipped to its /BBox.
  void run_mask_group(const Object& form) {
    if (auto box = file_.numbers(form.get("BBox")); box.size() >= 4) {
      PathBuilder clip_builder;
      clip_builder.rectangle(state_.ctm, std::min(box[0], box[2]), std::min(box[1], box[3]),
                             std::abs(box[2] - box[0]), std::abs(box[3] - box[1]));
      pending_clip_ = PendingClip::NonZero;
      apply_pending_clip(clip_builder.take(false));
    }
    const auto data = file_.stream_data(form);
    run(data.data, file_.get(form, "Resources"), 0);
  }

  [[nodiscard]] GraphicsState& state() { return state_; }
  void set_state(GraphicsState state) { state_ = std::move(state); }

  // One image XObject outside any content stream (decode_image_xobject): the sink gets it
  // as a page painting it with this interpreter's state would.
  void paint_image(const Object& image_object, const Object& resources) { emit_image(image_object, resources); }
  [[nodiscard]] std::vector<std::uint8_t> image_mask_alpha(const Object& image_object, int width, int height) {
    return mask_alpha(image_object, width, height);
  }

private:
  double operand(const std::vector<Object>& operands, std::size_t index_from_end, double fallback = 0.0) const {
    if (index_from_end >= operands.size()) {
      return fallback;
    }
    return operands[operands.size() - 1 - index_from_end].number(fallback);
  }

  void notice(const std::string& text) {
    if (reported_.insert(text).second) {
      sink_.on_notice(text);
    }
  }

  // --- Colour --------------------------------------------------------------

  ColorSpace resolve_color_space(const Object& spec, const Object& resources, int depth = 0) {
    ColorSpace space;
    if (depth > 8) {
      space.kind = SpaceKind::Unknown;
      return space;
    }
    const auto& resolved = file_.resolve(spec);

    if (resolved.is_name()) {
      const auto name = resolved.name();
      if (name == "DeviceGray" || name == "G" || name == "CalGray") {
        space.kind = SpaceKind::Gray;
        space.components = 1;
        return space;
      }
      if (name == "DeviceRGB" || name == "RGB" || name == "CalRGB") {
        space.kind = SpaceKind::Rgb;
        space.components = 3;
        return space;
      }
      if (name == "DeviceCMYK" || name == "CMYK") {
        space.kind = SpaceKind::Cmyk;
        space.components = 4;
        return space;
      }
      if (name == "Pattern") {
        space.kind = SpaceKind::Pattern;
        space.components = 1;
        return space;
      }
      // A named space defined in the resource dictionary.
      const auto& named = file_.get(file_.get(resources, "ColorSpace"), name);
      if (!named.is_null()) {
        return resolve_color_space(named, resources, depth + 1);
      }
      space.kind = SpaceKind::Unknown;
      return space;
    }

    const auto* array = resolved.array();
    if (array == nullptr || array->empty()) {
      space.kind = SpaceKind::Unknown;
      return space;
    }
    const auto family = file_.resolve((*array)[0]).name();

    if (family == "ICCBased") {
      // Gray and RGB profiles are not applied: /N tells us the component count, and PDF
      // requires the alternate to be the matching device space anyway. A CMYK profile is
      // what turns its inks into colours, so that one is used.
      const auto& stream = array->size() > 1 ? file_.resolve((*array)[1]) : null_object();
      const auto components = static_cast<int>(file_.get(stream, "N").integer(3));
      space.components = components;
      space.kind = components == 4 ? SpaceKind::Cmyk : components == 1 ? SpaceKind::Gray : SpaceKind::Rgb;
      if (components == 4) {
        space.cmyk_profile = embedded_cmyk_profile(stream);
      }
      return space;
    }
    if (family == "CalRGB") {
      space.kind = SpaceKind::Rgb;
      space.components = 3;
      return space;
    }
    if (family == "CalGray") {
      space.kind = SpaceKind::Gray;
      space.components = 1;
      return space;
    }
    if (family == "Lab") {
      space.kind = SpaceKind::Lab;
      space.components = 3;
      return space;
    }
    if (family == "Indexed" || family == "I") {
      space.kind = SpaceKind::Indexed;
      space.components = 1;
      if (array->size() >= 4) {
        space.base = std::make_shared<ColorSpace>(resolve_color_space((*array)[1], resources, depth + 1));
        space.high_value = static_cast<int>(file_.resolve((*array)[2]).integer(0));
        const auto& table = file_.resolve((*array)[3]);
        if (table.is_string()) {
          const auto text = table.string();
          space.lookup.assign(text.begin(), text.end());
        } else if (table.stream() != nullptr) {
          space.lookup = file_.stream_data(table).data;
        }
      }
      return space;
    }
    if (family == "Separation" || family == "DeviceN") {
      space.kind = SpaceKind::Separation;
      if (family == "Separation") {
        space.components = 1;
      } else {
        const auto& names = array->size() > 1 ? file_.resolve((*array)[1]) : null_object();
        const auto* name_array = names.array();
        space.components = name_array != nullptr ? static_cast<int>(name_array->size()) : 1;
      }
      // [/Separation name alternateSpace tintTransform]: the function turns a tint
      // into alternate-space components, which is the colour the file really means.
      if (array->size() >= 4) {
        space.base = std::make_shared<ColorSpace>(resolve_color_space((*array)[2], resources, depth + 1));
        space.tint = load_function(file_, (*array)[3]);
      }
      if (space.tint == nullptr || space.base == nullptr || space.base->kind == SpaceKind::Unknown) {
        space.tint = nullptr;
        // Without the transform the honest approximation is "more ink is darker",
        // right for the spot colours these spaces almost always carry.
        notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF spot or separation colour was approximated as a shade of grey."));
      }
      return space;
    }
    if (family == "Pattern") {
      space.kind = SpaceKind::Pattern;
      space.components = 1;
      if (array->size() > 1) {
        space.base = std::make_shared<ColorSpace>(resolve_color_space((*array)[1], resources, depth + 1));
      }
      return space;
    }

    space.kind = SpaceKind::Unknown;
    return space;
  }

  // The space a CMYK colour space's inks mean.
  const CmykWorkingSpace& cmyk_space(const ColorSpace& space) const {
    return space.cmyk_profile != nullptr ? *space.cmyk_profile : *working_cmyk_;
  }

  // The profile of an ICCBased CMYK space, read once per stream. Null when it is not a
  // usable CMYK profile; the working space stands in.
  std::shared_ptr<const CmykWorkingSpace> embedded_cmyk_profile(const Object& stream) {
    if (stream.stream() == nullptr) {
      return nullptr;
    }
    const auto found = cmyk_profiles_.find(&stream);
    if (found != cmyk_profiles_.end()) {
      return found->second;
    }
    std::shared_ptr<const CmykWorkingSpace> profile;
    auto data = file_.stream_data(stream);
    // A profile is a megabyte or two; anything far beyond that is not one.
    if (data.error.empty() && data.image_codec == FilterKind::None && !data.data.empty() &&
        data.data.size() <= 32U * 1024U * 1024U) {
      profile = CmykWorkingSpace::from_icc_profile(std::move(data.data), RenderingIntent::RelativeColorimetric, true);
    }
    cmyk_profiles_.emplace(&stream, profile);
    return profile;
  }

  // Whole rows of 8-bit CMYK samples through a profile, which one colour at a time would
  // take seconds for on a photograph. Null for the formula (nothing to speed up) and for a
  // profile the converter refuses.
  const CmykToRgbTransform* cmyk_row_transform(const CmykWorkingSpace& space) {
    if (!space.has_profile()) {
      return nullptr;
    }
    const auto found = cmyk_row_transforms_.find(&space);
    if (found != cmyk_row_transforms_.end()) {
      return found->second.get();
    }
    std::shared_ptr<const CmykToRgbTransform> transform;
    if (auto made = CmykToRgbTransform::from_icc_profile(space.profile_bytes()); made.has_value()) {
      transform = std::make_shared<const CmykToRgbTransform>(std::move(*made));
    }
    return cmyk_row_transforms_.emplace(&space, std::move(transform)).first->second.get();
  }

  RgbColor color_from_components(const ColorSpace& space, const std::vector<double>& values) {
    switch (space.kind) {
      case SpaceKind::Gray: {
        const double gray = values.empty() ? 0.0 : values.back();
        return to_rgb_color(gray, gray, gray);
      }
      case SpaceKind::Rgb: {
        if (values.size() < 3) {
          return to_rgb_color(0.0, 0.0, 0.0);
        }
        const auto base = values.size() - 3;
        return to_rgb_color(values[base], values[base + 1], values[base + 2]);
      }
      case SpaceKind::Cmyk: {
        if (values.size() < 4) {
          return to_rgb_color(0.0, 0.0, 0.0);
        }
        const auto base = values.size() - 4;
        return cmyk_to_rgb(cmyk_space(space), values[base], values[base + 1], values[base + 2], values[base + 3]);
      }
      case SpaceKind::Lab: {
        // L* alone is a close enough neutral for the rare Lab fill; a full
        // conversion would need the white point and gains little here.
        const double lightness = values.empty() ? 0.0 : std::clamp(values.front() / 100.0, 0.0, 1.0);
        return to_rgb_color(lightness, lightness, lightness);
      }
      case SpaceKind::Separation: {
        if (space.tint != nullptr && space.base != nullptr) {
          std::vector<double> alternate;
          space.tint->evaluate(values, alternate);
          return color_from_components(*space.base, alternate);
        }
        // Tint 0 is no ink (white), tint 1 is full ink (black).
        const double tint = values.empty() ? 0.0 : *std::max_element(values.begin(), values.end());
        const double level = 1.0 - std::clamp(tint, 0.0, 1.0);
        return to_rgb_color(level, level, level);
      }
      case SpaceKind::Indexed: {
        if (space.base == nullptr || space.lookup.empty()) {
          return to_rgb_color(0.0, 0.0, 0.0);
        }
        const auto index = static_cast<std::size_t>(
            std::clamp(values.empty() ? 0.0 : values.back(), 0.0, static_cast<double>(space.high_value)));
        const auto components = static_cast<std::size_t>(space.base->components);
        std::vector<double> base_values;
        base_values.reserve(components);
        for (std::size_t offset = 0; offset < components; ++offset) {
          const auto position = index * components + offset;
          base_values.push_back(position < space.lookup.size() ? space.lookup[position] / 255.0 : 0.0);
        }
        return color_from_components(*space.base, base_values);
      }
      case SpaceKind::Pattern:
      case SpaceKind::Unknown: break;
    }
    return to_rgb_color(0.0, 0.0, 0.0);
  }

  // --- Painting ------------------------------------------------------------

  // Every painting operator ends the current path, and a pending W clip uses that
  // same path, so both are served from one take().
  void paint(bool fill, bool stroke, bool even_odd) {
    auto path = builder_.take(even_odd);
    if (!path.subpaths.empty() && (fill || stroke)) {
      emit_open_run();
      PaintedPath painted;
      painted.path = path;
      painted.has_fill = fill;
      painted.fill_even_odd = even_odd;
      painted.fill = state_.fill;
      painted.has_stroke = stroke;
      painted.stroke = state_.stroke;
      painted.stroke_style = state_.stroke_style;
      // A stroke width is a length, so a non-uniform CTM cannot be expressed
      // exactly; the area scale is the same approximation the SVG reader makes.
      // The dash lengths are lengths too: left in user units they came out half as long
      // as the stroke was wide at 144 ppi (issue 778's Illustrator battery).
      const double stroke_scale = formats::average_scale(state_.ctm);
      painted.stroke_style.width *= stroke_scale;
      for (auto& dash : painted.stroke_style.dashes) {
        dash *= stroke_scale;
      }
      painted.stroke_style.dash_offset *= stroke_scale;
      painted.blend = state_.blend;
      if (state_.has_clip) {
        painted.clip = state_.clip;
      }
      sync_soft_mask(state_.soft_mask);
      sink_.on_path(painted);
      ++primitives_;
    }
    apply_pending_clip(std::move(path));
    builder_.reset();
  }

  void apply_pending_clip(VectorPath clip_path) {
    if (pending_clip_ == PendingClip::None) {
      return;
    }
    // The clip takes effect after the painting operator that follows W (clause
    // 8.5.4). Intersecting is expressed as separate shape groups combined with
    // Intersect, which is what core's rasterizer does between groups.
    if (!clip_path.subpaths.empty()) {
      if (!state_.has_clip) {
        state_.clip = std::move(clip_path);
        for (auto& subpath : state_.clip.subpaths) {
          subpath.shape_group = 0;
          subpath.op = PathCombineOp::Add;
        }
        state_.has_clip = true;
      } else {
        const auto group = state_.clip.next_shape_group();
        for (auto& subpath : clip_path.subpaths) {
          subpath.shape_group = group;
          subpath.op = PathCombineOp::Intersect;
          state_.clip.subpaths.push_back(subpath);
        }
      }
      state_.clip_id = ++clip_counter_;
    }
    pending_clip_ = PendingClip::None;
  }

  // --- Text ----------------------------------------------------------------

  const Font& font_for(const std::string& resource_name, const Object& resources) {
    const auto cached = fonts_.find(resource_name);
    if (cached != fonts_.end()) {
      return cached->second;
    }
    const auto& font_dict = file_.get(file_.get(resources, "Font"), resource_name);
    auto font = load_font(file_, font_dict);
    if (font.family.empty()) {
      font.family = "Helvetica";
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF font resource was missing and was substituted."));
    }
    return fonts_.emplace(resource_name, std::move(font)).first->second;
  }

  // The run being gathered. PDF kerns by splitting a word into the strings of a TJ array
  // with numbers between them, and some producers go further and write every letter as
  // its own Tj with a Td between (Illustrator 9, Qt's PDF engine). A word or a line is
  // still one object to the user, so the run stays OPEN after its operator: the next
  // show-text operator continues it when it draws in the same style and starts where
  // this one left the pen (continues_open_run). Everything the sink needs is copied when
  // the run starts, because the graphics state has moved on by the time it is emitted.
  struct PendingRun {
    bool started{false};
    TextRun run;
    double advance{0.0};  // text-space units (font size x Th), like TextRun::intended_width
    bool recovered_any{false};
    bool width_is_known{true};
    const Font* font{nullptr};
    std::uint64_t clip_id{0};
    std::size_t soft_mask{0};  // GraphicsState::soft_mask when the run began
    // Every glyph shown, in order, with what its font says it is (U+FFFD: nothing).
    struct ShownGlyph {
      std::uint32_t code{0};
      char32_t unicode{0xFFFD};
      double start{0.0};  // where it starts along the baseline, from the run's start, like `advance`
    };
    std::vector<ShownGlyph> glyphs;
    bool unmapped{false};  // some glyph above is U+FFFD
    // Device-space points inside the first and the last glyph (the last one's in its right
    // half), and inside the glyph shown just before the run began, if any.
    std::array<double, 2> first_point{};
    std::array<double, 2> last_point{};
    bool has_anchor{false};
    std::array<double, 2> anchor_point{};
    // Letters at another height than the run's first (continues_open_run): the index in
    // `glyphs` each stretch starts at, its height above the first baseline in ems, and the
    // space written before it in text-space units (zero when it is only kerning).
    struct Step {
      std::size_t glyph{0};
      double rise_em{0.0};
      double gap{0.0};
    };
    std::vector<Step> steps;
    double rise_em{0.0};   // the height the run's last letter sits at
    bool spaced{false};    // some step came with a gap wider than kerning
    std::size_t operator_glyphs{0};  // glyphs the last show-text operator put in
  };

  // How far the next operator's start may sit from where the open run left the pen and
  // still continue it, in ems along the baseline: kerning (Illustrator folds pair kerning
  // into its Td moves) but not a word gap written as a move, a tab or a column, which are
  // a fifth of an em and up. Across the baseline only rounding noise is allowed.
  static constexpr double kRunJoinAlongEm = 0.15;
  static constexpr double kRunJoinAcrossEm = 0.01;
  // Letters of one line set at different heights (a text rise, or lettering whose letters
  // each sit a little higher or lower, issue 778's "RÉPUBLIQUE") continue the run as a
  // step: the next letter starts where the pen is, at most kRunJoinStepEm above or below the
  // letter before it and kRunJoinRiseEm from the run's first baseline. A line below is a
  // whole leading away and starts back at the margin, so it never qualifies. A step may not
  // start behind the pen (a shadow or a faked bold drawn over the letter).
  static constexpr double kRunJoinStepEm = 0.75;
  static constexpr double kRunJoinRiseEm = 1.0;
  static constexpr double kRunJoinStepBackEm = 0.05;
  // Such lettering is usually letterspaced as well, every letter placed by its own
  // operator. A gap of up to an em joins only between two operators of one glyph each, and
  // only together with a change of height (or in a run that already has one): on one
  // baseline a gap that wide is a word gap, a tab or a column.
  static constexpr double kRunJoinSpacedAlongEm = 1.0;

  // What continues_open_run found: the distance along the baseline between the run's pen
  // and the new start, in the run's text-space units, and for a step the new height.
  struct RunJoin {
    double gap{0.0};
    bool step{false};
    double rise_em{0.0};
    bool spaced{false};
  };

  [[nodiscard]] Affine current_render_matrix() const {
    // Clause 9.4.4: the rendering matrix is [size*Th 0 0 size 0 rise] x Tm x CTM.
    const Affine parameters{state_.text.font_size * state_.text.horizontal_scale,
                            0.0,
                            0.0,
                            state_.text.font_size,
                            0.0,
                            state_.text.rise};
    return multiply(state_.ctm, multiply(text_matrix_, parameters));
  }

  static bool same_paint(const Paint& a, const Paint& b) {
    // A tiling pattern is identified by a dictionary this cannot compare cheaply; such
    // text is rare enough to stay one run per operator.
    return a.kind == b.kind && a.kind != Paint::Kind::Tiling && a.kind != Paint::Kind::Unknown &&
           a.color.red == b.color.red && a.color.green == b.color.green && a.color.blue == b.color.blue &&
           a.alpha == b.alpha && a.shading == b.shading;
  }

  // True when text shown now, in `font`, carries on the open run: the same font, size,
  // spacing, paint, blend and clip, the same glyph matrix apart from its origin, and a
  // start where the run's advance ended, on its baseline or a step above or below it (the
  // text rise is part of the matrix, so a `Ts` and a moved origin compare alike).
  // `glyph_count` is how many glyphs the operator shows; `join` receives the distance
  // between pen and start (kerning, or a step's letterspacing) and the step.
  [[nodiscard]] bool continues_open_run(const Font& font, const Affine& matrix, std::size_t glyph_count,
                                        RunJoin& join) const {
    const auto& run = open_run_.run;
    const auto& text = state_.text;
    if (open_run_.font != &font || !font.has_widths || !open_run_.width_is_known) {
      return false;  // without widths nobody knows where the pen is
    }
    const bool invisible = text.render_mode == 3 || text.render_mode == 7;
    if (invisible || text.render_mode != run.render_mode || text.font_size != run.font_size ||
        text.character_spacing != run.character_spacing || text.word_spacing != run.word_spacing ||
        text.horizontal_scale != run.horizontal_scale) {
      return false;
    }
    if (!same_paint(state_.fill, run.fill) || !same_paint(state_.stroke, run.stroke) || state_.blend != run.blend ||
        state_.has_clip != !run.clip.subpaths.empty() || (state_.has_clip && state_.clip_id != open_run_.clip_id)) {
      return false;
    }
    const Affine& start = run.transform;
    const double scale = std::max({std::abs(start.a), std::abs(start.b), std::abs(start.c), std::abs(start.d)});
    const double determinant = formats::determinant(start);
    if (!(scale > 0.0) || !(std::abs(determinant) > scale * scale * 1e-12)) {
      return false;
    }
    const double linear_slack = scale * 1e-6;
    if (std::abs(matrix.a - start.a) > linear_slack || std::abs(matrix.b - start.b) > linear_slack ||
        std::abs(matrix.c - start.c) > linear_slack || std::abs(matrix.d - start.d) > linear_slack) {
      return false;
    }
    // The new origin in the run's glyph space: x in ems along the baseline, y across it.
    const double dx = matrix.e - start.e;
    const double dy = matrix.f - start.f;
    const double along = (start.d * dx - start.c * dy) / determinant;
    const double across = (start.a * dy - start.b * dx) / determinant;
    const double em = text.font_size * text.horizontal_scale;  // one glyph-space unit in text space
    if (!(std::abs(em) > 0.0)) {
      return false;
    }
    const double gap_em = along - open_run_.advance / em;
    // The height is compared with the letter before, so a run that has stepped carries on
    // at its new height like any other.
    const double step_em = across - open_run_.rise_em;
    const bool level = std::abs(step_em) <= kRunJoinAcrossEm;
    const bool kerned = std::abs(gap_em) <= kRunJoinAlongEm;
    join = RunJoin{};
    join.gap = gap_em * em;
    if (level && kerned) {
      return true;
    }
    if (!(std::abs(step_em) <= kRunJoinStepEm) || !(std::abs(across) <= kRunJoinRiseEm) ||
        !(gap_em >= -kRunJoinStepBackEm)) {
      return false;
    }
    join.step = true;
    join.rise_em = level ? open_run_.rise_em : across;
    if (kerned) {
      return true;
    }
    join.spaced = true;
    return gap_em <= kRunJoinSpacedAlongEm && glyph_count == 1 && open_run_.operator_glyphs == 1 &&
           (!level || open_run_.spaced);
  }

  // `same_operator` is set for the later strings of one TJ array, which belong to the
  // run their array started whatever the join test would say. Returns whether the string
  // put anything into the open run.
  bool accumulate_text(std::string_view bytes, const Object& resources, bool same_operator = false) {
    if (state_.text.font_resource.empty()) {
      return false;
    }
    const auto& font = font_for(state_.text.font_resource, resources);
    const auto glyphs = font.decode(bytes);
    if (glyphs.empty()) {
      return false;
    }
    if (font.vertical) {
      return accumulate_vertical_text(font, glyphs);
    }
    auto& pending = open_run_;
    if (pending.started && !same_operator) {
      RunJoin join;
      if (pending.soft_mask == state_.soft_mask &&
          continues_open_run(font, current_render_matrix(), glyphs.size(), join)) {
        // The move between the operators is kerning: it belongs to the run's width, as a
        // number inside a TJ array does. A step's wider gap does too, and is also kept
        // with the step so the letters land where the file put them.
        pending.advance += join.gap;
        if (join.step) {
          pending.steps.push_back({pending.glyphs.size(), join.rise_em, join.spaced ? join.gap : 0.0});
          pending.rise_em = join.rise_em;
          pending.spaced = pending.spaced || join.spaced;
        }
      } else {
        emit_open_run();
      }
    }
    if (!pending.started) {
      start_run(font, current_render_matrix());
    }
    pending.operator_glyphs = (same_operator ? pending.operator_glyphs : 0) + glyphs.size();
    // Glyph space (ems along the baseline) to device pixels, for this string.
    const Affine glyph_space = current_render_matrix();
    double advance = 0.0;
    for (const auto& glyph : glyphs) {
      const double start_em = state_.text.font_size != 0.0 ? advance / state_.text.font_size : 0.0;
      note_glyph(glyph, multiply(glyph_space, Affine{1.0, 0.0, 0.0, 1.0, start_em, 0.0}),
                 pending.advance + advance * state_.text.horizontal_scale);
      advance += glyph.width * state_.text.font_size + state_.text.character_spacing +
                 (glyph.is_word_space ? state_.text.word_spacing : 0.0);
    }
    advance *= state_.text.horizontal_scale;
    pending.advance += advance;
    pending.width_is_known = pending.width_is_known && font.has_widths;
    // The text position advances even for invisible text, which is how scanned
    // pages carry their OCR layer.
    text_matrix_ = multiply(text_matrix_, Affine{1.0, 0.0, 0.0, 1.0, advance, 0.0});
    return true;
  }

  // Vertical writing (a font under Identity-V or another -V CMap, clause 9.7.4.3): the pen
  // moves down the page after each glyph, and a glyph hangs from the pen by its position
  // vector instead of starting at it. Patchy's text layers are horizontal, so each
  // character becomes its own run, placed where the file puts it: the line reads and looks
  // right, as one layer per character (the same compromise as text on a path).
  struct VerticalGlyph {
    Glyph glyph;
    Affine origin;  // the glyph's own origin (glyph space to document pixels)
  };

  // Appends the string's glyphs with where each lands, moving the pen down past them.
  void place_vertical_glyphs(const std::vector<Glyph>& glyphs, std::vector<VerticalGlyph>& placed) {
    for (const auto& glyph : glyphs) {
      // Back from the pen by the position vector, in glyph space.
      placed.push_back({glyph, multiply(current_render_matrix(), Affine{1.0, 0.0, 0.0, 1.0, -glyph.vertical_origin_x,
                                                                         -glyph.vertical_origin_y})});
      const double advance = glyph.vertical_advance * state_.text.font_size + state_.text.character_spacing +
                             (glyph.is_word_space ? state_.text.word_spacing : 0.0);
      text_matrix_ = multiply(text_matrix_, Affine{1.0, 0.0, 0.0, 1.0, 0.0, advance});
    }
  }

  // Everything one show operator placed (a string, or all the strings of a TJ array), as
  // one run per character. Where the font says nothing, one question covers the whole
  // operator first: its answer is matched to the glyphs by their order, which holds where a
  // point inside a lone glyph would not (vertical kerning lets neighbours overlap).
  bool emit_vertical_glyphs(const Font& font, const std::vector<VerticalGlyph>& placed) {
    emit_open_run();
    const bool visible = state_.text.render_mode != 3 && state_.text.render_mode != 7;
    if (visible && options_.unmapped_text && placed.size() >= 2) {
      auto& learned = learned_codes_[font.base_font];
      const bool unknown = std::any_of(placed.begin(), placed.end(), [&learned](const VerticalGlyph& item) {
        return item.glyph.unicode == 0xFFFD && learned.find(item.glyph.code) == learned.end();
      });
      if (unknown) {
        auto answer = resolved_code_points(options_.unmapped_text(UnmappedTextSpan{
            user_space_point(glyph_points(placed.front().glyph, placed.front().origin).left),
            user_space_point(glyph_points(placed.back().glyph, placed.back().origin).right), placed.size()}));
        if (answer.size() != placed.size()) {
          // A text extractor adds spaces at wide gaps; without them the count may fit.
          std::erase_if(answer, [](char32_t code) { return code == U' ' || code == 0x3000; });
        }
        if (answer.size() == placed.size()) {
          for (std::size_t index = 0; index < placed.size(); ++index) {
            if (placed[index].glyph.unicode == 0xFFFD) {
              learned[placed[index].glyph.code] = answer[index];
            }
          }
        }
      }
    }
    bool any = false;
    for (const auto& item : placed) {
      const auto unicode = item.glyph.unicode;
      if (unicode == U' ' || unicode == 0x3000 || unicode == 0x09 || unicode == 0x0A || unicode == 0x0D) {
        remember_shown_point(item.glyph, item.origin);
        continue;
      }
      start_run(font, item.origin);
      note_glyph(item.glyph, item.origin, 0.0);
      open_run_.advance = item.glyph.width * state_.text.font_size * state_.text.horizontal_scale;
      emit_open_run();
      any = true;
    }
    return any;
  }

  bool accumulate_vertical_text(const Font& font, const std::vector<Glyph>& glyphs) {
    std::vector<VerticalGlyph> placed;
    place_vertical_glyphs(glyphs, placed);
    return emit_vertical_glyphs(font, placed);
  }

  // A TJ array in a vertical font: its numbers move the pen along y, and all its strings
  // are one stretch of the line.
  void show_vertical_text_array(const Font& font, const std::vector<Object>& entries) {
    std::vector<VerticalGlyph> placed;
    for (const auto& entry : entries) {
      if (entry.is_string()) {
        place_vertical_glyphs(font.decode(entry.string()), placed);
      } else if (entry.is_number()) {
        text_matrix_ = multiply(text_matrix_, Affine{1.0, 0.0, 0.0, 1.0, 0.0,
                                                     -entry.number(0.0) / 1000.0 * state_.text.font_size});
      }
    }
    emit_vertical_glyphs(font, placed);
  }

  // Two points inside a glyph whose origin `origin` maps to device space: one in its left
  // half and one in its right half as the PAGE runs (not the baseline), because that is how
  // the resolver's reader tells whether a span's last glyph is included.
  struct GlyphPoints {
    std::array<double, 2> left;
    std::array<double, 2> right;
  };
  [[nodiscard]] static GlyphPoints glyph_points(const Glyph& glyph, const Affine& origin) {
    const double width = glyph.width > 0.0 ? glyph.width : 0.5;
    const auto center = formats::map_point(origin, width / 2.0, 0.3);
    // Half the glyph box's extent along the page's x axis: its width and its height both
    // count, whichever way the text is turned.
    const double along = std::abs(origin.a) * width;
    const double up = std::abs(origin.c) * 0.6;
    const double reach = std::max(along, up) * 0.3;
    return GlyphPoints{{center[0] - reach, center[1]}, {center[0] + reach, center[1]}};
  }

  void remember_shown_point(const Glyph& glyph, const Affine& origin) {
    shown_point_ = glyph_points(glyph, origin).left;
    has_shown_point_ = true;
  }

  // Adds one glyph to the open run: its character when the font gives one, and where it
  // sits either way.
  void note_glyph(const Glyph& glyph, const Affine& origin, double start) {
    auto& pending = open_run_;
    const auto points = glyph_points(glyph, origin);
    if (glyph.blank_control) {
      // Draws nothing and says nothing: not a character of the run, and not unmapped text.
      return;
    }
    if (pending.glyphs.empty()) {
      pending.first_point = points.left;
    }
    pending.last_point = points.right;
    pending.glyphs.push_back({glyph.code, glyph.unicode, start});
    if (glyph.unicode != 0xFFFD) {
      // A ToUnicode entry can name a control character for the space glyph (Qt's
      // subset writer picks the lowest code point sharing the glyph); nothing in a
      // run ever draws a tab or a line break, so they read as spaces.
      append_utf8(pending.run.utf8, readable(glyph.unicode));
      pending.recovered_any = true;
    } else {
      pending.unmapped = true;
    }
    shown_point_ = points.left;
    has_shown_point_ = true;
  }

  [[nodiscard]] static char32_t readable(char32_t unicode) {
    return unicode == 0x09 || unicode == 0x0A || unicode == 0x0D ? U' ' : unicode;
  }

  // Opens a run at `matrix` (glyph space to document pixels) with the text state of now.
  void start_run(const Font& font, const Affine& matrix) {
    auto& pending = open_run_;
    auto& run = pending.run;
    run.transform = matrix;
    run.font_size = state_.text.font_size;
    run.family = font.family;
    run.style = font.style;
    run.bold = font.bold;
    run.italic = font.italic;
    run.fill = state_.fill;
    run.stroke = state_.stroke;
    run.render_mode = state_.text.render_mode;
    run.character_spacing = state_.text.character_spacing;
    run.word_spacing = state_.text.word_spacing;
    run.horizontal_scale = state_.text.horizontal_scale;
    run.rise = state_.text.rise;
    run.ascent = font.ascent;
    run.descent = font.descent;
    run.blend = state_.blend;
    if (state_.has_clip) {
      run.clip = state_.clip;
    }
    pending.clip_id = state_.clip_id;
    pending.soft_mask = state_.soft_mask;
    pending.font = &font;
    pending.width_is_known = font.has_widths;
    pending.has_anchor = has_shown_point_;
    pending.anchor_point = shown_point_;
    pending.started = true;
  }

  // The code points of what the resolver answered, without the line ends and markers a
  // text extractor adds.
  [[nodiscard]] static std::vector<char32_t> resolved_code_points(const std::string& utf8) {
    std::vector<char32_t> points;
    for (std::size_t index = 0; index < utf8.size();) {
      const auto lead = static_cast<unsigned char>(utf8[index]);
      const std::size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : 4;
      if (index + length > utf8.size()) {
        break;
      }
      char32_t code = length == 1 ? lead : lead & (0xFFU >> (length + 1));
      for (std::size_t offset = 1; offset < length; ++offset) {
        code = (code << 6) | (static_cast<unsigned char>(utf8[index + offset]) & 0x3FU);
      }
      index += length;
      if (code == 0 || code == 0x0D || code == 0x0A || code == 0x02 || code == 0xFFFD || code == 0xFFFE ||
          code == 0xFEFF) {
        continue;
      }
      points.push_back(code);
    }
    return points;
  }

  // Document pixels back to the page's user space, which is what a resolver is asked in.
  [[nodiscard]] std::array<double, 2> user_space_point(const std::array<double, 2>& device) const {
    const Affine& base = options_.base_transform;
    const double det = formats::determinant(base);
    if (!(std::abs(det) > 1e-12)) {
      return device;
    }
    const double x = device[0] - base.e;
    const double y = device[1] - base.f;
    return {(base.d * x - base.c * y) / det, (base.a * y - base.b * x) / det};
  }

  // Fills in the glyphs of the open run whose font gave no character: from what earlier
  // spans of the same font taught, then by asking the resolver for the run (or, for a run
  // of one glyph, for the stretch from the glyph shown before it, whose last character is
  // this one). A span the resolver reads with another count than its glyphs (a ligature, a
  // space it inserts at a wide gap) becomes the run's text as it reads it.
  void resolve_unmapped_glyphs() {
    auto& pending = open_run_;
    if (!pending.unmapped || pending.font == nullptr) {
      return;
    }
    auto& learned = learned_codes_[pending.font->base_font];
    bool missing = false;
    for (auto& glyph : pending.glyphs) {
      if (glyph.unicode == 0xFFFD) {
        if (const auto found = learned.find(glyph.code); found != learned.end()) {
          glyph.unicode = found->second;
        } else {
          missing = true;
        }
      }
    }
    const bool visible = pending.run.render_mode != 3 && pending.run.render_mode != 7;
    if (missing && visible && options_.unmapped_text) {
      if (pending.glyphs.size() >= 2) {
        const auto answer = resolved_code_points(options_.unmapped_text(UnmappedTextSpan{
            user_space_point(pending.first_point), user_space_point(pending.last_point), pending.glyphs.size()}));
        if (answer.size() == pending.glyphs.size()) {
          for (std::size_t index = 0; index < answer.size(); ++index) {
            auto& glyph = pending.glyphs[index];
            if (glyph.unicode == 0xFFFD) {
              glyph.unicode = answer[index];
              learned[glyph.code] = answer[index];
            }
          }
        } else if (!answer.empty() && answer.size() <= pending.glyphs.size() * 8 + 8) {
          pending.run.utf8.clear();
          for (const auto code : answer) {
            append_utf8(pending.run.utf8, readable(code));
          }
          pending.recovered_any = true;
          pending.unmapped = false;
          return;
        }
      } else if (pending.has_anchor) {
        auto answer = resolved_code_points(options_.unmapped_text(
            UnmappedTextSpan{user_space_point(pending.anchor_point), user_space_point(pending.last_point), 2}));
        // Believed only when it is exactly the two glyphs asked about (a space the reader
        // put between them aside): a point that landed in a neighbour gives another count.
        if (answer.size() == 3 && (answer[1] == U' ' || answer[1] == 0x3000)) {
          answer.erase(answer.begin() + 1);
        }
        if (answer.size() == 2) {
          pending.glyphs.front().unicode = answer.back();
          learned[pending.glyphs.front().code] = answer.back();
        }
      }
    }
    pending.run.utf8.clear();
    pending.recovered_any = false;
    pending.unmapped = false;
    for (const auto& glyph : pending.glyphs) {
      if (glyph.unicode == 0xFFFD) {
        pending.unmapped = true;
        continue;
      }
      append_utf8(pending.run.utf8, readable(glyph.unicode));
      pending.recovered_any = true;
    }
  }

  // Where the open run's text sits, for the sink: the start of every character along the
  // baseline, and the steps as places in the text (each glyph index becomes the byte its
  // character starts at). A glyph without a character has no byte, so its step moves to the
  // next one that has. A run whose text is not its glyphs one for one (the resolver read the
  // span its own way) or whose font declares no widths keeps neither, and a step with
  // nothing after it is dropped.
  static void place_run_text(const PendingRun& pending, TextRun& run) {
    run.steps.clear();
    run.character_starts.clear();
    if (!pending.width_is_known) {
      return;
    }
    std::vector<std::size_t> bytes;  // the byte each glyph's character starts at
    bytes.reserve(pending.glyphs.size());
    std::vector<double> starts;
    std::string rebuilt;
    for (const auto& glyph : pending.glyphs) {
      bytes.push_back(rebuilt.size());
      if (glyph.unicode != 0xFFFD) {
        append_utf8(rebuilt, readable(glyph.unicode));
        starts.push_back(glyph.start);
      }
    }
    if (rebuilt != run.utf8) {
      return;
    }
    run.character_starts = std::move(starts);
    const double size = run.font_size;
    for (const auto& step : pending.steps) {
      if (step.glyph >= bytes.size() || bytes[step.glyph] >= rebuilt.size()) {
        continue;
      }
      const TextRun::Step placed{bytes[step.glyph], step.rise_em * size, step.gap};
      if (!run.steps.empty() && run.steps.back().utf8_start == placed.utf8_start) {
        // Two steps at one character (the first had no character of its own): the later
        // height counts, and both gaps lie before the character.
        run.steps.back().rise = placed.rise;
        run.steps.back().gap += placed.gap;
      } else if (placed.utf8_start > 0) {
        run.steps.push_back(placed);
      }
    }
  }

  // Hands the open run to the sink. Called before anything else is painted, so page
  // order (which is layer order) is kept, and wherever the run's font could go away.
  void emit_open_run() {
    auto& pending = open_run_;
    if (!pending.started) {
      return;
    }
    const bool had_unmapped = pending.unmapped;
    resolve_unmapped_glyphs();
    const bool invisible = pending.run.render_mode == 3 || pending.run.render_mode == 7;
    // A glyph that turned out to be a space once someone could say so draws nothing.
    const bool only_blank = had_unmapped && pending.run.utf8.find_first_not_of(' ') == std::string::npos;
    if (pending.recovered_any && !only_blank) {
      pending.run.intended_width = pending.advance;
      pending.run.width_is_known = pending.width_is_known;
      place_run_text(pending, pending.run);
      if (invisible) {
        // Not a primitive: it paints nothing, so a page that is a scan plus its text layer
        // still counts as the scan alone.
        sink_.on_hidden_text(pending.run);
      } else {
        sync_soft_mask(pending.soft_mask);
        sink_.on_text(pending.run);
        ++primitives_;
      }
    }
    if (pending.unmapped && pending.run.render_mode != 3) {
      const auto name = pending.font != nullptr ? font_display_name(pending.font->base_font) : std::string();
      if (name.empty()) {
        notice(PATCHY_TRANSLATE_NOOP("QObject", "Some PDF text used a font with no Unicode mapping and could not be recovered as text."));
      } else {
        notice(unmapped_font_notice(name));
      }
    }
    pending = PendingRun{};
  }

  // The end of a show-text operator. A visible run stays open for the next operator; an
  // invisible one (a scan's text layer) is one run per operator, as its readers expect.
  void finish_show_text() {
    if (open_run_.started && (open_run_.run.render_mode == 3 || open_run_.run.render_mode == 7)) {
      emit_open_run();
    }
  }

  void show_text(std::string_view bytes, const Object& resources) {
    accumulate_text(bytes, resources);
    finish_show_text();
  }

  static void append_utf8(std::string& out, char32_t code_point) {
    if (code_point < 0x80) {
      out.push_back(static_cast<char>(code_point));
    } else if (code_point < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (code_point >> 6)));
      out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    } else if (code_point < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (code_point >> 12)));
      out.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (code_point >> 18)));
      out.push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    }
  }

  // One TJ array is one run: its strings concatenate and the kerning numbers between
  // them widen or narrow the run's intended width (the editable layer cannot kern per
  // glyph; the width correction keeps the word the right length). A jump of a full em
  // or more is positioning, not kerning (columns, tab stops, faked word gaps), so the
  // run ends there and the next fragment starts its own. The array may itself continue
  // the run the previous operator left open.
  void show_text_array(const Object& array_object, const Object& resources) {
    const auto* array = array_object.array();
    if (array == nullptr) {
      return;
    }
    if (!state_.text.font_resource.empty()) {
      if (const auto& font = font_for(state_.text.font_resource, resources); font.vertical) {
        show_vertical_text_array(font, *array);
        finish_show_text();
        return;
      }
    }
    constexpr double kRunBreakThousandths = 1000.0;
    // Only kerning between strings of THIS array folds into the width; a number before
    // the first string moves the pen, and the join test sees it as a gap.
    bool in_array_run = false;
    for (const auto& entry : *array) {
      if (entry.is_string()) {
        in_array_run = accumulate_text(entry.string(), resources, in_array_run) || in_array_run;
        continue;
      }
      if (!entry.is_number()) {
        continue;
      }
      // A number moves the pen back by that many thousandths of an em (clause
      // 9.4.3), which is how kerning is expressed inside a single run.
      const double thousandths = entry.number(0.0);
      const double shift = -thousandths / 1000.0 * state_.text.font_size * state_.text.horizontal_scale;
      if (std::abs(thousandths) >= kRunBreakThousandths) {
        emit_open_run();
        in_array_run = false;
      } else if (in_array_run) {
        open_run_.advance += shift;
      }
      text_matrix_ = multiply(text_matrix_, Affine{1.0, 0.0, 0.0, 1.0, shift, 0.0});
    }
    finish_show_text();
  }

  // --- XObjects and images -------------------------------------------------

  void draw_xobject(const std::string& name, const Object& resources, int form_depth) {
    const auto& xobject = file_.get(file_.get(resources, "XObject"), name);
    if (xobject.stream() == nullptr) {
      return;
    }
    // A run never continues into or out of an XObject: an image paints over it, and a
    // form has its own fonts.
    emit_open_run();
    const auto subtype = file_.get(xobject, "Subtype").name();
    if (subtype == "Form") {
      const auto saved_state = state_;
      const auto saved_text = text_matrix_;
      if (auto matrix = file_.numbers(xobject.get("Matrix")); matrix.size() >= 6) {
        state_.ctm = multiply(state_.ctm, Affine{matrix[0], matrix[1], matrix[2], matrix[3], matrix[4], matrix[5]});
      }
      // A form's /BBox clips its content.
      if (auto box = file_.numbers(xobject.get("BBox")); box.size() >= 4) {
        PathBuilder clip_builder;
        clip_builder.rectangle(state_.ctm, std::min(box[0], box[2]), std::min(box[1], box[3]),
                               std::abs(box[2] - box[0]), std::abs(box[3] - box[1]));
        pending_clip_ = PendingClip::NonZero;
        apply_pending_clip(clip_builder.take(false));
      }
      // A form with a transparency group is composited as ONE object (clause 11.6.6): the
      // blend mode and nonstroking alpha in force here apply to its result, and its content
      // starts from Normal and full opacity. Illustrator sets the mode before `Do` and
      // Normal as the form's first operator (issue 778: taking that for the mode of every
      // object lost the group's). A form without a group is plain content: the state
      // carries through.
      bool group_announced = false;
      bool is_group = false;
      std::size_t outer_open_mask = 0;
      if (const auto& group = file_.get(xobject, "Group");
          group.is_dictionary() && file_.get(group, "S").name() == "Transparency") {
        const GroupStyle style{state_.blend, state_.fill.alpha, file_.get(group, "I").boolean(false),
                               state_.soft_mask != 0};
        state_.blend = BlendMode::Normal;
        state_.fill.alpha = 1.0;
        state_.stroke.alpha = 1.0;
        // The soft mask in force masks the group as a whole too, and the group's content
        // starts without one: the sink's bracket opens here and stays open around whatever
        // the content opens and closes for itself.
        is_group = true;
        sync_soft_mask(state_.soft_mask);
        outer_open_mask = open_soft_mask_;
        open_soft_mask_ = 0;
        state_.soft_mask = 0;
        if (style.blend != BlendMode::Normal || style.alpha < 1.0 || style.isolated || style.masked) {
          sink_.on_group_begin(style);
          group_announced = true;
        }
      }
      const auto& form_resources = file_.get(xobject, "Resources");
      const auto data = file_.stream_data(xobject);
      // A form has its own font cache scope: the same resource name can mean a
      // different font inside it.
      auto saved_fonts = std::move(fonts_);
      fonts_.clear();
      run(data.data, form_resources.is_dictionary() ? form_resources : resources, form_depth + 1);
      emit_open_run();  // it points into the form's fonts, and belongs to its group
      if (is_group) {
        sync_soft_mask(0);
        open_soft_mask_ = outer_open_mask;
      }
      if (group_announced) {
        sink_.on_group_end();
      }
      fonts_ = std::move(saved_fonts);
      state_ = saved_state;
      text_matrix_ = saved_text;
      return;
    }
    if (subtype == "Image") {
      emit_image(xobject, resources);
    }
  }

  // Decodes an image XObject's samples to RGBA, or keeps the codec's own bytes when
  // Qt will do a better job of it than we would.
  void emit_image(const Object& image_object, const Object& resources) {
    PlacedImage placed;
    placed.transform = state_.ctm;
    placed.width = static_cast<int>(file_.get_any(image_object, "Width", "W").integer(0));
    placed.height = static_cast<int>(file_.get_any(image_object, "Height", "H").integer(0));
    placed.alpha = state_.fill.alpha;
    placed.blend = state_.blend;
    if (state_.has_clip) {
      placed.clip = state_.clip;
    }
    // An image with a soft-mask image of its own is masked by that alone: it overrides the
    // soft mask of the graphics state (clause 11.6.5.2). Illustrator writes a rasterized
    // effect with both, and they are the same mask.
    sync_soft_mask(file_.get(image_object, "SMask").stream() != nullptr ? 0 : state_.soft_mask);
    if (placed.width <= 0 || placed.height <= 0) {
      return;
    }
    // A guard against a damaged /Width that would allocate the world.
    if (static_cast<std::int64_t>(placed.width) * placed.height > 80'000'000) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF image was too large to import and was skipped."));
      return;
    }

    placed.source = image_object;
    placed.resources = resources;
    const bool stencil = file_.get_any(image_object, "ImageMask", "IM").boolean(false);
    if (!options_.decode_images) {
      // The chain names the codec without touching the bytes.
      const auto chain = file_.filter_chain(image_object);
      if (!chain.empty()) {
        const auto last = chain.back().kind;
        if (last == FilterKind::Dct || last == FilterKind::Jpx || last == FilterKind::CcittFax ||
            last == FilterKind::Jbig2) {
          placed.codec = last;
        }
      }
      placed.is_stencil = stencil;
      sink_.on_image(placed);
      ++primitives_;
      return;
    }
    const auto data = file_.stream_data(image_object);
    if (data.image_codec != FilterKind::None) {
      // JPEG and JPEG 2000 go to Qt still encoded, so nothing is transcoded and the
      // original bytes are what land in the smart object.
      placed.codec = data.image_codec;
      placed.encoded = data.data;
      sink_.on_image(placed);
      ++primitives_;
      return;
    }
    if (data.data.empty()) {
      return;
    }

    if (stencil) {
      placed.is_stencil = true;
      placed.stencil_fill = state_.fill;
      const auto decode = file_.numbers(file_.get_any(image_object, "Decode", "D"));
      const bool invert = decode.size() >= 1 && decode[0] == 1.0;
      placed.rgba = expand_stencil(data.data, placed.width, placed.height, invert, state_.fill.color);
      sink_.on_image(placed);
      ++primitives_;
      return;
    }

    const auto bits = static_cast<int>(file_.get_any(image_object, "BitsPerComponent", "BPC").integer(8));
    const auto space = resolve_color_space(file_.get_any(image_object, "ColorSpace", "CS"), resources);
    // /Mask as an array is a colour key: the samples inside its ranges are transparent
    // (clause 8.9.6.4). A soft mask overrides it (clause 11.6.5.3).
    std::vector<double> color_key;
    if (file_.get(image_object, "SMask").stream() == nullptr) {
      if (const auto& mask = file_.get(image_object, "Mask"); mask.is_array()) {
        color_key = file_.numbers(mask);
      }
    }
    placed.rgba = expand_samples(data.data, placed.width, placed.height, bits, space, color_key);
    if (placed.rgba.empty()) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF image used a colour format Patchy could not decode and was skipped."));
      return;
    }
    const auto alpha = mask_alpha(image_object, placed.width, placed.height);
    for (std::size_t pixel = 0; pixel < alpha.size() && pixel * 4 + 3 < placed.rgba.size(); ++pixel) {
      placed.rgba[pixel * 4 + 3] = alpha[pixel];
    }
    sink_.on_image(placed);
    ++primitives_;
  }

  std::vector<std::uint8_t> expand_stencil(const std::vector<std::uint8_t>& data, int width, int height, bool invert,
                                           RgbColor color) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * height * 4, 0);
    const std::size_t row_bytes = (static_cast<std::size_t>(width) + 7) / 8;
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        const std::size_t index = static_cast<std::size_t>(y) * row_bytes + static_cast<std::size_t>(x) / 8;
        if (index >= data.size()) {
          continue;
        }
        const bool bit = (data[index] >> (7 - (x % 8))) & 1U;
        // Sample 0 paints by default (clause 8.9.6.2); /Decode [1 0] flips that.
        const bool paint = invert ? bit : !bit;
        const auto out = (static_cast<std::size_t>(y) * width + x) * 4;
        rgba[out + 0] = color.red;
        rgba[out + 1] = color.green;
        rgba[out + 2] = color.blue;
        rgba[out + 3] = paint ? 255 : 0;
      }
    }
    return rgba;
  }

  // `color_key` is a /Mask array (a minimum and a maximum raw sample value per component):
  // a pixel whose every component lies inside its range is transparent. Empty = no key.
  std::vector<std::uint8_t> expand_samples(const std::vector<std::uint8_t>& data, int width, int height, int bits,
                                           const ColorSpace& space, const std::vector<double>& color_key = {}) {
    const int components = std::max(1, space.components);
    const bool keyed = color_key.size() >= static_cast<std::size_t>(components) * 2U;
    if (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16) {
      return {};
    }
    if (space.kind == SpaceKind::Unknown || space.kind == SpaceKind::Pattern) {
      return {};
    }
    const std::size_t bits_per_row = static_cast<std::size_t>(width) * components * bits;
    const std::size_t row_bytes = (bits_per_row + 7) / 8;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * height * 4, 0);
    const double maximum = static_cast<double>((1U << std::min(bits, 16)) - 1U);

    if (space.kind == SpaceKind::Cmyk && components == 4 && bits == 8) {
      if (const auto* transform = cmyk_row_transform(cmyk_space(space)); transform != nullptr) {
        // The converter takes Photoshop's convention, 255 = no ink; a PDF sample is ink.
        const auto pixels = static_cast<std::size_t>(width);
        std::vector<std::uint8_t> inverted(pixels * 4U, 255);
        std::vector<std::uint8_t> rgb(pixels * 3U, 0);
        for (int y = 0; y < height; ++y) {
          const std::size_t row = static_cast<std::size_t>(y) * row_bytes;
          for (std::size_t index = 0; index < pixels * 4U; ++index) {
            const auto position = row + index;
            inverted[index] = static_cast<std::uint8_t>(255 - (position < data.size() ? data[position] : 0));
          }
          transform->convert(inverted.data(), rgb.data(), pixels);
          auto* out = rgba.data() + static_cast<std::size_t>(y) * pixels * 4U;
          for (std::size_t x = 0; x < pixels; ++x) {
            out[x * 4U + 0U] = rgb[x * 3U + 0U];
            out[x * 4U + 1U] = rgb[x * 3U + 1U];
            out[x * 4U + 2U] = rgb[x * 3U + 2U];
            out[x * 4U + 3U] = 255;
          }
        }
        return rgba;
      }
    }

    std::vector<double> values(static_cast<std::size_t>(components));
    for (int y = 0; y < height; ++y) {
      const std::size_t row = static_cast<std::size_t>(y) * row_bytes;
      for (int x = 0; x < width; ++x) {
        bool inside_key = keyed;
        for (int component = 0; component < components; ++component) {
          const std::size_t sample_index = (static_cast<std::size_t>(x) * components + component);
          double raw = 0.0;
          if (bits == 8) {
            const auto position = row + sample_index;
            raw = position < data.size() ? data[position] : 0.0;
          } else if (bits == 16) {
            const auto position = row + sample_index * 2;
            raw = position + 1 < data.size() ? (data[position] << 8 | data[position + 1]) : 0.0;
          } else {
            const std::size_t bit_offset = sample_index * static_cast<std::size_t>(bits);
            const std::size_t position = row + bit_offset / 8;
            if (position < data.size()) {
              const int shift = 8 - bits - static_cast<int>(bit_offset % 8);
              raw = (data[position] >> shift) & ((1U << bits) - 1U);
            }
          }
          if (keyed) {
            const auto key = static_cast<std::size_t>(component) * 2U;
            inside_key = inside_key && raw >= color_key[key] && raw <= color_key[key + 1U];
          }
          // Indexed samples are palette indices, not fractions.
          values[static_cast<std::size_t>(component)] =
              space.kind == SpaceKind::Indexed ? raw : raw / maximum;
        }
        const auto color = color_from_components(space, values);
        const auto out = (static_cast<std::size_t>(y) * width + x) * 4;
        rgba[out + 0] = color.red;
        rgba[out + 1] = color.green;
        rgba[out + 2] = color.blue;
        rgba[out + 3] = inside_key ? 0 : 255;
      }
    }
    return rgba;
  }

  // The alpha a separate mask image gives an image, one byte per pixel at the image's own
  // width x height; empty when it has none or the mask cannot be read. /SMask is a grayscale
  // image whose level is the alpha (clause 11.6.5.3); without one, a /Mask stream is a 1-bit
  // stencil that paints where its sample is 0 (clause 8.9.6.3). A /Mask array is a colour
  // key, which expand_samples applies.
  std::vector<std::uint8_t> mask_alpha(const Object& image_object, int width, int height) {
    const auto& soft_mask = file_.get(image_object, "SMask");
    const bool soft = soft_mask.stream() != nullptr;
    const auto& mask = soft ? soft_mask : file_.get(image_object, "Mask");
    if (mask.stream() == nullptr || width <= 0 || height <= 0) {
      return {};
    }
    const auto mask_width = static_cast<int>(file_.get(mask, "Width").integer(0));
    const auto mask_height = static_cast<int>(file_.get(mask, "Height").integer(0));
    if (mask_width <= 0 || mask_height <= 0) {
      return {};
    }
    // Same guard as the image itself: a damaged /Width must not allocate the world.
    if (static_cast<std::int64_t>(mask_width) * mask_height > 80'000'000) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF image transparency mask was too large to import; the image imported opaque."));
      return {};
    }
    const auto mask_data = file_.stream_data(mask);
    if (mask_data.image_codec != FilterKind::None || mask_data.data.empty()) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF image's transparency mask used a codec Patchy could not decode; the image imported opaque."));
      return {};
    }
    std::vector<std::uint8_t> mask_rgba;
    if (soft) {
      const auto bits = static_cast<int>(file_.get(mask, "BitsPerComponent").integer(8));
      ColorSpace gray;
      gray.kind = SpaceKind::Gray;
      gray.components = 1;
      mask_rgba = expand_samples(mask_data.data, mask_width, mask_height, bits, gray);
      // The grey level is the alpha.
      for (std::size_t index = 0; index + 3 < mask_rgba.size(); index += 4) {
        mask_rgba[index + 3] = mask_rgba[index];
      }
    } else {
      const auto decode = file_.numbers(file_.get(mask, "Decode"));
      mask_rgba = expand_stencil(mask_data.data, mask_width, mask_height, !decode.empty() && decode[0] == 1.0,
                                 RgbColor{0, 0, 0});
    }
    if (mask_rgba.empty()) {
      return {};
    }
    // The mask may be a different resolution; sample it nearest-neighbour.
    std::vector<std::uint8_t> alpha(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 255);
    for (int y = 0; y < height; ++y) {
      const int mask_y = mask_height == height ? y : y * mask_height / height;
      for (int x = 0; x < width; ++x) {
        const int mask_x = mask_width == width ? x : x * mask_width / width;
        const auto source = (static_cast<std::size_t>(mask_y) * mask_width + mask_x) * 4;
        if (source + 3 < mask_rgba.size()) {
          alpha[static_cast<std::size_t>(y) * width + x] = mask_rgba[source + 3];
        }
      }
    }
    return alpha;
  }

  void read_inline_image(Lexer& lexer, const Object& resources) {
    emit_open_run();
    // BI <key value pairs> ID <bytes> EI. The dictionary uses abbreviated keys.
    Dictionary dict;
    while (true) {
      const auto before = lexer.position();
      auto token = lexer.next();
      if (!token.has_value() || lexer.position() == before) {
        return;
      }
      if (token->is_keyword()) {
        if (token->keyword == "ID") {
          break;
        }
        continue;
      }
      if (!token->object.is_name()) {
        continue;
      }
      auto key = std::string(token->object.name());
      auto value = lexer.next_object();
      dict.emplace(std::move(key), std::move(value));
    }
    // Exactly one whitespace byte separates ID from the data.
    lexer.seek(lexer.position() + 1);
    const auto data_start = lexer.position();

    // Scan for "EI" delimited by whitespace, which is the only way to find the end:
    // an inline image's length is not required to be declared.
    const auto haystack = lexer.remaining();
    std::size_t end = haystack.size();
    for (std::size_t index = 0; index + 1 < haystack.size(); ++index) {
      if (haystack[index] != 'E' || haystack[index + 1] != 'I') {
        continue;
      }
      const bool before_ok = index == 0 || is_whitespace(haystack[index - 1]);
      const bool after_ok = index + 2 >= haystack.size() || !is_regular(haystack[index + 2]);
      if (before_ok && after_ok) {
        end = index;
        break;
      }
    }
    std::size_t length = end;
    while (length > 0 && is_whitespace(haystack[length - 1])) {
      --length;
    }
    lexer.seek(data_start + std::min(end + 2, haystack.size()));

    // Reuse the XObject path by presenting the inline image as a stream object.
    Object inline_stream(RawStream{std::move(dict), data_start, length});
    emit_inline_image(inline_stream, haystack.subspan(0, length), resources);
  }

  void emit_inline_image(const Object& stream_object, std::span<const std::uint8_t> data, const Object& resources) {
    PlacedImage placed;
    placed.transform = state_.ctm;
    placed.width = static_cast<int>(file_.get_any(stream_object, "Width", "W").integer(0));
    placed.height = static_cast<int>(file_.get_any(stream_object, "Height", "H").integer(0));
    placed.alpha = state_.fill.alpha;
    placed.blend = state_.blend;
    if (state_.has_clip) {
      placed.clip = state_.clip;
    }
    if (placed.width <= 0 || placed.height <= 0 ||
        static_cast<std::int64_t>(placed.width) * placed.height > 80'000'000) {
      return;
    }

    auto decoded = apply_filter_chain(data, file_.filter_chain(stream_object));
    if (decoded.image_codec != FilterKind::None) {
      placed.codec = decoded.image_codec;
      placed.encoded = std::move(decoded.data);
      sink_.on_image(placed);
      ++primitives_;
      return;
    }
    if (decoded.data.empty()) {
      return;
    }
    if (file_.get_any(stream_object, "ImageMask", "IM").boolean(false)) {
      const auto decode = file_.numbers(file_.get_any(stream_object, "Decode", "D"));
      placed.is_stencil = true;
      placed.stencil_fill = state_.fill;
      placed.rgba = expand_stencil(decoded.data, placed.width, placed.height,
                                   !decode.empty() && decode[0] == 1.0, state_.fill.color);
    } else {
      const auto bits = static_cast<int>(file_.get_any(stream_object, "BitsPerComponent", "BPC").integer(8));
      const auto space = resolve_color_space(file_.get_any(stream_object, "ColorSpace", "CS"), resources);
      placed.rgba = expand_samples(decoded.data, placed.width, placed.height, bits, space);
    }
    if (placed.rgba.empty()) {
      return;
    }
    sink_.on_image(placed);
    ++primitives_;
  }

  // --- ExtGState -----------------------------------------------------------

  void apply_ext_gstate(const std::string& name, const Object& resources) {
    const auto& gstate = file_.get(file_.get(resources, "ExtGState"), name);
    if (!gstate.is_dictionary()) {
      return;
    }
    if (const auto& value = file_.get(gstate, "ca"); value.is_number()) {
      state_.fill.alpha = std::clamp(value.number(1.0), 0.0, 1.0);
    }
    if (const auto& value = file_.get(gstate, "CA"); value.is_number()) {
      state_.stroke.alpha = std::clamp(value.number(1.0), 0.0, 1.0);
    }
    if (const auto& value = file_.get(gstate, "LW"); value.is_number()) {
      state_.stroke_style.width = value.number(1.0);
    }
    if (const auto& value = file_.get(gstate, "LC"); value.is_number()) {
      state_.stroke_style.cap = cap_from_code(static_cast<int>(value.integer(0)));
    }
    if (const auto& value = file_.get(gstate, "LJ"); value.is_number()) {
      state_.stroke_style.join = join_from_code(static_cast<int>(value.integer(0)));
    }
    if (const auto& value = file_.get(gstate, "ML"); value.is_number()) {
      state_.stroke_style.miter_limit = value.number(10.0);
    }
    const auto& blend = file_.get(gstate, "BM");
    if (blend.is_name()) {
      state_.blend = blend_mode_from_name(blend.name());
    } else if (const auto* array = blend.array(); array != nullptr && !array->empty()) {
      state_.blend = blend_mode_from_name(file_.resolve((*array)[0]).name());
    }
    const auto& soft_mask = file_.get(gstate, "SMask");
    if (soft_mask.is_name()) {
      state_.soft_mask = 0;  // /None
    } else if (soft_mask.is_dictionary()) {
      set_soft_mask(soft_mask);
    }
    if (const auto& font = file_.get(gstate, "Font"); font.is_array()) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF graphics state set a font directly; that text may be positioned differently."));
    }
  }

  // /SMask in an ExtGState (clause 11.6.5.3). The mask keeps the CTM of this moment: what
  // is painted under it later may sit in another coordinate system.
  void set_soft_mask(const Object& dictionary) {
    const auto& group = file_.get(dictionary, "G");
    if (group.stream() == nullptr) {
      state_.soft_mask = 0;
      return;
    }
    SoftMask mask;
    mask.luminosity = file_.get(dictionary, "S").name() != "Alpha";
    mask.group = group;
    mask.transform = state_.ctm;
    if (auto matrix = file_.numbers(group.get("Matrix")); matrix.size() >= 6) {
      mask.transform =
          multiply(mask.transform, Affine{matrix[0], matrix[1], matrix[2], matrix[3], matrix[4], matrix[5]});
    }
    if (const auto& transfer = file_.get(dictionary, "TR"); !transfer.is_null() && transfer.name() != "Identity") {
      mask.has_transfer = true;
    }
    if (mask.luminosity) {
      // The backdrop colour is in the group's colour space; black when absent.
      const auto backdrop = file_.numbers(dictionary.get("BC"));
      const auto& space_spec = file_.get(file_.get(group, "Group"), "CS");
      if (!backdrop.empty() && !space_spec.is_null()) {
        const auto space = resolve_color_space(space_spec, file_.get(group, "Resources"));
        if (space.kind != SpaceKind::Unknown && space.kind != SpaceKind::Pattern) {
          const auto color = color_from_components(space, backdrop);
          mask.backdrop =
              std::clamp((0.30 * color.red + 0.59 * color.green + 0.11 * color.blue) / 255.0, 0.0, 1.0);
        }
      }
    }
    // Illustrator sets the same graphics state before each object it masks: one mask then,
    // not one per object.
    if (!soft_masks_.empty()) {
      const auto& last = soft_masks_.back();
      if (last.group.stream() == mask.group.stream() && last.luminosity == mask.luminosity &&
          last.backdrop == mask.backdrop && last.has_transfer == mask.has_transfer &&
          last.transform.a == mask.transform.a && last.transform.b == mask.transform.b &&
          last.transform.c == mask.transform.c && last.transform.d == mask.transform.d &&
          last.transform.e == mask.transform.e && last.transform.f == mask.transform.f) {
        state_.soft_mask = soft_masks_.size();
        return;
      }
    }
    soft_masks_.push_back(std::move(mask));
    state_.soft_mask = soft_masks_.size();
  }

  // Tells the sink which soft mask the next object is painted under, when that changed.
  void sync_soft_mask(std::size_t wanted) {
    if (wanted == open_soft_mask_) {
      return;
    }
    if (open_soft_mask_ != 0) {
      sink_.on_soft_mask_end();
    }
    open_soft_mask_ = wanted;
    if (wanted != 0) {
      sink_.on_soft_mask_begin(soft_masks_[wanted - 1]);
    }
  }

  static VectorStrokeCap cap_from_code(int code) {
    switch (code) {
      case 1: return VectorStrokeCap::Round;
      case 2: return VectorStrokeCap::Square;
      default: return VectorStrokeCap::Butt;
    }
  }

  static VectorStrokeJoin join_from_code(int code) {
    switch (code) {
      case 1: return VectorStrokeJoin::Round;
      case 2: return VectorStrokeJoin::Bevel;
      default: return VectorStrokeJoin::Miter;
    }
  }

  // --- The operator table --------------------------------------------------

  void execute(const std::string& op, const std::vector<Object>& operands, const Object& resources,
               int form_depth) {
    // Graphics state
    if (op == "q") {
      if (stack_.size() < 64) {
        stack_.push_back(state_);
      }
      return;
    }
    if (op == "Q") {
      if (!stack_.empty()) {
        state_ = stack_.back();
        stack_.pop_back();
      }
      return;
    }
    if (op == "cm") {
      if (operands.size() >= 6) {
        const Affine matrix{operand(operands, 5), operand(operands, 4), operand(operands, 3),
                            operand(operands, 2), operand(operands, 1), operand(operands, 0)};
        state_.ctm = multiply(state_.ctm, matrix);
      }
      return;
    }
    if (op == "w") {
      state_.stroke_style.width = operand(operands, 0, 1.0);
      return;
    }
    if (op == "J") {
      state_.stroke_style.cap = cap_from_code(static_cast<int>(operand(operands, 0)));
      return;
    }
    if (op == "j") {
      state_.stroke_style.join = join_from_code(static_cast<int>(operand(operands, 0)));
      return;
    }
    if (op == "M") {
      state_.stroke_style.miter_limit = operand(operands, 0, 10.0);
      return;
    }
    if (op == "d") {
      state_.stroke_style.dashes.clear();
      state_.stroke_style.dash_offset = operand(operands, 0);
      if (operands.size() >= 2) {
        if (const auto* array = operands[operands.size() - 2].array(); array != nullptr) {
          for (const auto& entry : *array) {
            state_.stroke_style.dashes.push_back(entry.number(0.0));
          }
        }
      }
      return;
    }
    if (op == "gs") {
      if (!operands.empty() && operands.back().is_name()) {
        apply_ext_gstate(std::string(operands.back().name()), resources);
      }
      return;
    }
    if (op == "i" || op == "ri" || op == "MP" || op == "DP" || op == "BMC" || op == "BDC" || op == "EMC" ||
        op == "BX" || op == "EX") {
      return;  // rendering hints and marked content have no bearing on the artwork
    }

    // Path construction
    if (op == "m") {
      builder_.move_to(state_.ctm, operand(operands, 1), operand(operands, 0));
      return;
    }
    if (op == "l") {
      builder_.line_to(state_.ctm, operand(operands, 1), operand(operands, 0));
      return;
    }
    if (op == "c") {
      builder_.curve_to(state_.ctm, operand(operands, 5), operand(operands, 4), operand(operands, 3),
                        operand(operands, 2), operand(operands, 1), operand(operands, 0));
      return;
    }
    if (op == "v") {
      // The first control point is the current point.
      const double x = operand(operands, 1);
      const double y = operand(operands, 0);
      builder_.curve_to(state_.ctm, builder_.current_x(), builder_.current_y(), operand(operands, 3),
                        operand(operands, 2), x, y);
      return;
    }
    if (op == "y") {
      // The second control point is the endpoint.
      const double x = operand(operands, 1);
      const double y = operand(operands, 0);
      builder_.curve_to(state_.ctm, operand(operands, 3), operand(operands, 2), x, y, x, y);
      return;
    }
    if (op == "h") {
      builder_.close();
      return;
    }
    if (op == "re") {
      builder_.rectangle(state_.ctm, operand(operands, 3), operand(operands, 2), operand(operands, 1),
                         operand(operands, 0));
      return;
    }

    // Path painting
    if (op == "n") {
      // Paints nothing; its only job is to end a path, usually after W.
      paint(false, false, pending_clip_ == PendingClip::EvenOdd);
      return;
    }
    if (op == "f" || op == "F" || op == "f*") {
      paint(true, false, op == "f*");
      return;
    }
    if (op == "S" || op == "s") {
      if (op == "s") {
        builder_.close();
      }
      paint(false, true, false);
      return;
    }
    if (op == "B" || op == "B*" || op == "b" || op == "b*") {
      if (op == "b" || op == "b*") {
        builder_.close();
      }
      const bool even_odd = op == "B*" || op == "b*";
      paint(true, true, even_odd);
      return;
    }
    if (op == "W") {
      pending_clip_ = PendingClip::NonZero;
      return;
    }
    if (op == "W*") {
      pending_clip_ = PendingClip::EvenOdd;
      return;
    }

    // Colour
    if (op == "g" || op == "G") {
      auto& space = op == "g" ? state_.fill_space : state_.stroke_space;
      space = ColorSpace{SpaceKind::Gray, 1, nullptr, {}, 0, {}, nullptr, nullptr};
      set_color(op == "g", to_rgb_color(operand(operands, 0), operand(operands, 0), operand(operands, 0)));
      return;
    }
    if (op == "rg" || op == "RG") {
      auto& space = op == "rg" ? state_.fill_space : state_.stroke_space;
      space = ColorSpace{SpaceKind::Rgb, 3, nullptr, {}, 0, {}, nullptr, nullptr};
      set_color(op == "rg", to_rgb_color(operand(operands, 2), operand(operands, 1), operand(operands, 0)));
      return;
    }
    if (op == "k" || op == "K") {
      auto& space = op == "k" ? state_.fill_space : state_.stroke_space;
      space = ColorSpace{SpaceKind::Cmyk, 4, nullptr, {}, 0, {}, nullptr, nullptr};
      set_color(op == "k", cmyk_to_rgb(*working_cmyk_, operand(operands, 3), operand(operands, 2),
                                       operand(operands, 1), operand(operands, 0)));
      return;
    }
    if (op == "cs" || op == "CS") {
      if (operands.empty()) {
        return;
      }
      auto space = resolve_color_space(operands.back(), resources);
      const bool is_fill = op == "cs";
      (is_fill ? state_.fill_space : state_.stroke_space) = space;
      // Setting a space resets the colour to its initial value (clause 8.6.8):
      // black for the device spaces, which is what the default components give.
      auto& paint = is_fill ? state_.fill : state_.stroke;
      paint.kind = space.kind == SpaceKind::Pattern ? Paint::Kind::None : Paint::Kind::Solid;
      paint.color = space.kind == SpaceKind::Cmyk ? cmyk_to_rgb(cmyk_space(space), 0, 0, 0, 1) : to_rgb_color(0, 0, 0);
      return;
    }
    if (op == "sc" || op == "SC" || op == "scn" || op == "SCN") {
      const bool is_fill = op == "sc" || op == "scn";
      const auto& space = is_fill ? state_.fill_space : state_.stroke_space;
      auto& paint = is_fill ? state_.fill : state_.stroke;
      if (!operands.empty() && operands.back().is_name()) {
        // A pattern name rather than components.
        const auto& pattern = file_.get(file_.get(resources, "Pattern"), operands.back().name());
        const auto pattern_type = file_.get(pattern, "PatternType").integer(0);
        paint.kind = pattern_type == 2 ? Paint::Kind::Shading : Paint::Kind::Tiling;
        paint.source = pattern;
        paint.shading.reset();
        if (pattern_type == 2) {
          // Pattern space is the page's DEFAULT user space, not the CTM in force
          // when the pattern is used (clause 8.7.3.1), so the geometry maps through
          // the base transform and the pattern's own /Matrix.
          Affine to_device = options_.base_transform;
          if (auto matrix = file_.numbers(pattern.get("Matrix")); matrix.size() >= 6) {
            to_device = multiply(to_device,
                                 Affine{matrix[0], matrix[1], matrix[2], matrix[3], matrix[4], matrix[5]});
          }
          paint.shading = resolve_shading(file_.get(pattern, "Shading"), resources, to_device);
          if (paint.shading != nullptr && !paint.shading->stops.empty()) {
            // The ramp midpoint is the flat fallback wherever a gradient cannot go
            // (a stroke, an unmodelled consumer).
            paint.color = paint.shading->stops[paint.shading->stops.size() / 2].second;
          }
        }
        // An uncoloured tiling pattern paints in the components that precede the
        // name; a shading pattern carries its own colours.
        if (pattern_type != 2 && operands.size() > 1 && space.base != nullptr) {
          std::vector<double> values;
          for (std::size_t index = 0; index + 1 < operands.size(); ++index) {
            values.push_back(operands[index].number(0.0));
          }
          paint.color = color_from_components(*space.base, values);
        }
        return;
      }
      std::vector<double> values;
      values.reserve(operands.size());
      for (const auto& item : operands) {
        values.push_back(item.number(0.0));
      }
      paint.kind = Paint::Kind::Solid;
      paint.color = color_from_components(space, values);
      paint.shading.reset();
      return;
    }

    // Text
    if (op == "BT") {
      text_matrix_ = Affine{};
      text_line_matrix_ = Affine{};
      return;
    }
    if (op == "ET") {
      return;
    }
    if (op == "Tf") {
      state_.text.font_size = operand(operands, 0);
      if (operands.size() >= 2 && operands[operands.size() - 2].is_name()) {
        state_.text.font_resource = std::string(operands[operands.size() - 2].name());
      }
      return;
    }
    if (op == "Td") {
      text_line_matrix_ = multiply(text_line_matrix_,
                                   Affine{1.0, 0.0, 0.0, 1.0, operand(operands, 1), operand(operands, 0)});
      text_matrix_ = text_line_matrix_;
      return;
    }
    if (op == "TD") {
      state_.text.leading = -operand(operands, 0);
      text_line_matrix_ = multiply(text_line_matrix_,
                                   Affine{1.0, 0.0, 0.0, 1.0, operand(operands, 1), operand(operands, 0)});
      text_matrix_ = text_line_matrix_;
      return;
    }
    if (op == "Tm") {
      if (operands.size() >= 6) {
        text_line_matrix_ = Affine{operand(operands, 5), operand(operands, 4), operand(operands, 3),
                                   operand(operands, 2), operand(operands, 1), operand(operands, 0)};
        text_matrix_ = text_line_matrix_;
      }
      return;
    }
    if (op == "T*") {
      text_line_matrix_ = multiply(text_line_matrix_, Affine{1.0, 0.0, 0.0, 1.0, 0.0, -state_.text.leading});
      text_matrix_ = text_line_matrix_;
      return;
    }
    if (op == "TL") {
      state_.text.leading = operand(operands, 0);
      return;
    }
    if (op == "Tc") {
      state_.text.character_spacing = operand(operands, 0);
      return;
    }
    if (op == "Tw") {
      state_.text.word_spacing = operand(operands, 0);
      return;
    }
    if (op == "Tz") {
      state_.text.horizontal_scale = operand(operands, 0, 100.0) / 100.0;
      return;
    }
    if (op == "Ts") {
      state_.text.rise = operand(operands, 0);
      return;
    }
    if (op == "Tr") {
      state_.text.render_mode = static_cast<int>(operand(operands, 0));
      return;
    }
    if (op == "Tj") {
      if (!operands.empty() && operands.back().is_string()) {
        show_text(operands.back().string(), resources);
      }
      return;
    }
    if (op == "TJ") {
      if (!operands.empty()) {
        show_text_array(operands.back(), resources);
      }
      return;
    }
    if (op == "'" || op == "\"") {
      if (op == "\"" && operands.size() >= 3) {
        state_.text.word_spacing = operand(operands, 2);
        state_.text.character_spacing = operand(operands, 1);
      }
      text_line_matrix_ = multiply(text_line_matrix_, Affine{1.0, 0.0, 0.0, 1.0, 0.0, -state_.text.leading});
      text_matrix_ = text_line_matrix_;
      if (!operands.empty() && operands.back().is_string()) {
        show_text(operands.back().string(), resources);
      }
      return;
    }
    if (op == "d0" || op == "d1") {
      return;  // Type3 glyph metrics
    }

    // XObjects and shadings
    if (op == "Do") {
      if (!operands.empty() && operands.back().is_name()) {
        draw_xobject(std::string(operands.back().name()), resources, form_depth);
      }
      return;
    }
    if (op == "sh") {
      if (!operands.empty() && operands.back().is_name()) {
        const auto& shading = file_.get(file_.get(resources, "Shading"), operands.back().name());
        if (!shading.is_null()) {
          emit_open_run();
          sync_soft_mask(state_.soft_mask);
          // Unlike a shading PATTERN, `sh` paints in the current user space.
          sink_.on_shading(resolve_shading(shading, resources, state_.ctm),
                           state_.has_clip ? state_.clip : VectorPath{});
          ++primitives_;
        }
      }
      return;
    }
  }

  // Evaluates an axial (type 2) or radial (type 3) shading into document space.
  // Mesh and function-based shadings (1, 4-7) return null; the caller reports.
  std::shared_ptr<const ResolvedShading> resolve_shading(const Object& shading_object, const Object& resources,
                                                         const Affine& to_device) {
    const auto& shading = file_.resolve(shading_object);
    const auto type = file_.get(shading, "ShadingType").integer(0);
    if (type != 2 && type != 3) {
      return nullptr;
    }
    const auto coords = file_.numbers(shading.get("Coords"));
    if ((type == 2 && coords.size() < 4) || (type == 3 && coords.size() < 6)) {
      return nullptr;
    }
    auto functions = FunctionSet::load(file_, file_.get(shading, "Function"));
    if (!functions.valid()) {
      return nullptr;
    }
    const auto space = resolve_color_space(file_.get(shading, "ColorSpace"), resources);
    if (space.kind == SpaceKind::Unknown || space.kind == SpaceKind::Pattern) {
      return nullptr;
    }

    auto resolved = std::make_shared<ResolvedShading>();
    resolved->radial = type == 3;
    if (type == 2) {
      const auto start = map_point(to_device, coords[0], coords[1]);
      const auto end = map_point(to_device, coords[2], coords[3]);
      resolved->x0 = start[0];
      resolved->y0 = start[1];
      resolved->x1 = end[0];
      resolved->y1 = end[1];
    } else {
      const auto start = map_point(to_device, coords[0], coords[1]);
      const auto end = map_point(to_device, coords[3], coords[4]);
      const double radius_scale = formats::average_scale(to_device);
      resolved->x0 = start[0];
      resolved->y0 = start[1];
      resolved->r0 = coords[2] * radius_scale;
      resolved->x1 = end[0];
      resolved->y1 = end[1];
      resolved->r1 = coords[5] * radius_scale;
    }

    auto domain = file_.numbers(shading.get("Domain"));
    if (domain.size() < 2) {
      domain = {0.0, 1.0};
    }
    // Sixteen segments approximate any of the function types well; the PSD gradient
    // model interpolates linearly between stops, matching how the samples are taken.
    constexpr int kSampleCount = 17;
    for (int sample = 0; sample < kSampleCount; ++sample) {
      const double fraction = static_cast<double>(sample) / (kSampleCount - 1);
      const double t = domain[0] + fraction * (domain[1] - domain[0]);
      const auto components = functions.evaluate(t);
      resolved->stops.emplace_back(fraction, color_from_components(space, components));
    }

    const auto& extend = file_.get(shading, "Extend");
    if (const auto* array = extend.array(); array != nullptr && array->size() >= 2) {
      resolved->extend_start = file_.resolve((*array)[0]).boolean(false);
      resolved->extend_end = file_.resolve((*array)[1]).boolean(false);
    }
    return resolved;
  }

  void set_color(bool is_fill, RgbColor color) {
    auto& paint = is_fill ? state_.fill : state_.stroke;
    paint.kind = Paint::Kind::Solid;
    paint.color = color;
    paint.source = Object();
    paint.shading.reset();
  }

  const File& file_;
  ContentOptions options_;
  ContentSink& sink_;
  GraphicsState state_;
  std::vector<GraphicsState> stack_;
  PathBuilder builder_;
  Affine text_matrix_;
  Affine text_line_matrix_;
  PendingRun open_run_;
  std::uint64_t clip_counter_{0};
  // Captured once: the working CMYK space can be replaced while a page is read.
  std::shared_ptr<const CmykWorkingSpace> working_cmyk_{working_cmyk_space()};
  // ICCBased CMYK profiles by their stream, and a row converter per space with a profile.
  std::unordered_map<const Object*, std::shared_ptr<const CmykWorkingSpace>> cmyk_profiles_;
  std::unordered_map<const CmykWorkingSpace*, std::shared_ptr<const CmykToRgbTransform>> cmyk_row_transforms_;
  std::unordered_map<std::string, Font> fonts_;
  std::set<std::string> reported_;
  std::size_t primitives_{0};
  // What resolved spans taught about each unmapped font (by its /BaseFont, subset tag and
  // all): the next run with the same codes needs no question.
  std::map<std::string, std::map<std::uint32_t, char32_t>> learned_codes_;
  // A point inside the glyph shown last on this page, in device space.
  bool has_shown_point_{false};
  std::array<double, 2> shown_point_{};
  // Every soft mask a graphics state set, in order; GraphicsState::soft_mask indexes it.
  std::vector<SoftMask> soft_masks_;
  // The one the sink was last told is open (0: none), in the same numbering.
  std::size_t open_soft_mask_{0};

  enum class PendingClip { None, NonZero, EvenOdd };
  PendingClip pending_clip_{PendingClip::None};
};

}  // namespace

Affine page_base_transform(const Page& page, double pixels_per_point) {
  const double width = page.crop_box[2] - page.crop_box[0];
  const double height = page.crop_box[3] - page.crop_box[1];
  const double scale = pixels_per_point;

  // PDF user space is y-up with the origin at the crop box's lower-left corner;
  // document space is y-down from the top-left. The flip lives here so every path,
  // text run, and image downstream is already in document pixels.
  Affine flip{scale, 0.0, 0.0, -scale, -page.crop_box[0] * scale, page.crop_box[3] * scale};

  switch (page.rotate) {
    case 90:
      // Rotate clockwise about the origin, then shift back into view.
      return multiply(Affine{0.0, 1.0, -1.0, 0.0, height * scale, 0.0}, flip);
    case 180:
      return multiply(Affine{-1.0, 0.0, 0.0, -1.0, width * scale, height * scale}, flip);
    case 270:
      return multiply(Affine{0.0, -1.0, 1.0, 0.0, 0.0, width * scale}, flip);
    default: return flip;
  }
}

std::array<int, 2> page_pixel_size(const Page& page, double pixels_per_point) {
  const double width = (page.crop_box[2] - page.crop_box[0]) * pixels_per_point;
  const double height = (page.crop_box[3] - page.crop_box[1]) * pixels_per_point;
  const bool swapped = page.rotate == 90 || page.rotate == 270;
  return {std::max(1, static_cast<int>(std::lround(swapped ? height : width))),
          std::max(1, static_cast<int>(std::lround(swapped ? width : height)))};
}

DecodedImage decode_image_xobject(const File& file, const Object& image, const Object& resources) {
  struct OneImageSink final : ContentSink {
    void on_path(const PaintedPath&) override {}
    void on_text(const TextRun&) override {}
    void on_image(const PlacedImage& placed) override { result.image = placed; }
    void on_shading(std::shared_ptr<const ResolvedShading>, const VectorPath&) override {}
    void on_notice(const std::string& text) override { result.notices.push_back(text); }
    DecodedImage result;
  };
  OneImageSink sink;
  if (image.stream() == nullptr) {
    return {};
  }
  const ContentOptions options;
  Interpreter interpreter(file, options, sink);
  interpreter.paint_image(image, resources);
  auto& placed = sink.result.image;
  if (!placed.encoded.empty()) {
    // Kept in its codec's encoding, so the mask could not go into pixels: hand it over.
    sink.result.alpha = interpreter.image_mask_alpha(image, placed.width, placed.height);
  }
  return std::move(sink.result);
}

void execute_content(const File& file, std::span<const std::uint8_t> content, const Object& resources,
                     const ContentOptions& options, ContentSink& sink) {
  Interpreter interpreter(file, options, sink);
  interpreter.state().ctm = options.base_transform;
  interpreter.run(content, resources, 0);
}

void execute_soft_mask_group(const File& file, const SoftMask& mask, ContentSink& sink) {
  if (mask.group.stream() == nullptr) {
    return;
  }
  ContentOptions options;
  options.base_transform = mask.transform;
  Interpreter interpreter(file, options, sink);
  interpreter.state().ctm = mask.transform;
  interpreter.run_mask_group(mask.group);
}

namespace {
void run_page(const File& file, const Page& page, double pixels_per_point, ContentSink& sink, bool decode_images,
              const UnmappedTextResolver& unmapped_text);
}  // namespace

const char* unmapped_font_notice_prefix() noexcept {
  return kUnmappedFontPrefix;
}

const char* unmapped_font_notice_suffix() noexcept {
  return kUnmappedFontSuffix;
}

std::string unmapped_font_notice(const std::string& font_names) {
  return std::string(kUnmappedFontPrefix) + font_names + kUnmappedFontSuffix;
}

void add_pdf_notice(std::vector<std::string>& notices, std::string text) {
  if (std::find(notices.begin(), notices.end(), text) != notices.end()) {
    return;
  }
  const std::string_view prefix(kUnmappedFontPrefix);
  const std::string_view suffix(kUnmappedFontSuffix);
  const auto names_of = [&](const std::string& note) -> std::optional<std::string_view> {
    const std::string_view view(note);
    if (view.size() > prefix.size() + suffix.size() && view.starts_with(prefix) && view.ends_with(suffix)) {
      return view.substr(prefix.size(), view.size() - prefix.size() - suffix.size());
    }
    return std::nullopt;
  };
  const auto added = names_of(text);
  if (added.has_value()) {
    for (auto& note : notices) {
      const auto listed = names_of(note);
      if (!listed.has_value()) {
        continue;
      }
      // Both lists are ", "-separated; add each new name the note does not have yet.
      std::vector<std::string> names;
      const auto split = [&names](std::string_view list) {
        while (!list.empty()) {
          const auto comma = list.find(", ");
          const auto name = std::string(list.substr(0, comma));
          if (std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(name);
          }
          list = comma == std::string_view::npos ? std::string_view() : list.substr(comma + 2);
        }
      };
      split(*listed);
      split(*added);
      std::string joined;
      for (const auto& name : names) {
        joined += joined.empty() ? name : ", " + name;
      }
      note = unmapped_font_notice(joined);
      return;
    }
  }
  notices.push_back(std::move(text));
}

void execute_page(const File& file, const Page& page, double pixels_per_point, ContentSink& sink,
                  const UnmappedTextResolver& unmapped_text) {
  run_page(file, page, pixels_per_point, sink, true, unmapped_text);
}

void probe_page_content(const File& file, const Page& page, double pixels_per_point, ContentSink& sink) {
  run_page(file, page, pixels_per_point, sink, false, {});
}

namespace {
void run_page(const File& file, const Page& page, double pixels_per_point, ContentSink& sink, bool decode_images,
              const UnmappedTextResolver& unmapped_text) {
  // /Contents may be an array whose members only parse when joined: a producer is
  // free to split an operator across two streams (clause 7.7.3.3).
  std::vector<std::uint8_t> content;
  const auto& contents = file.get(page.dict, "Contents");
  const auto append = [&](const Object& stream_object) {
    const auto data = file.stream_data(stream_object);
    content.insert(content.end(), data.data.begin(), data.data.end());
    content.push_back('\n');
  };
  if (contents.stream() != nullptr) {
    append(contents);
  } else if (const auto* array = contents.array(); array != nullptr) {
    for (const auto& entry : *array) {
      const auto& stream_object = file.resolve(entry);
      if (stream_object.stream() != nullptr) {
        append(stream_object);
      }
    }
  }
  if (content.empty()) {
    return;
  }

  ContentOptions options;
  options.base_transform = page_base_transform(page, pixels_per_point);
  options.decode_images = decode_images;
  options.unmapped_text = unmapped_text;
  execute_content(file, content, page.resources, options, sink);
}
}  // namespace

}  // namespace patchy::pdf
