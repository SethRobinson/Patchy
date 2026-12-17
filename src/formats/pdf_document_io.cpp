#include "formats/pdf_document_io.hpp"

#include "core/layer_metadata.hpp"
#include "core/layer_tree.hpp"
#include "core/smart_object.hpp"
#include "core/vector_raster.hpp"
#include "formats/gradient_placement.hpp"
#include "formats/pdf_content.hpp"
#include "core/gray_conversion.hpp"
#include "formats/pdf_png_writer.hpp"
#include "formats/pdf_shape_content.hpp"
#include "formats/pdf_soft_mask.hpp"
#include "formats/pdf_text_layers.hpp"
#include "formats/stb/stb_image.h"
#include "formats/vector_fill_rule.hpp"
#include "psd/psd_smart_objects.hpp"
#include "psd/psd_text_runs.hpp"
#include "support/translate_noop.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace patchy::pdf {

// PageReader::images(): the list, and for each entry the stream to read and the resource
// dictionary its colour space names resolve against.
struct EmbeddedImageIndex {
  struct Source {
    Object image;
    Object resources;
  };
  EmbeddedImageList list;
  std::vector<Source> sources;
};

namespace {

using formats::Affine;

// A page bigger than this in either axis is refused rather than allocating it; the
// PSD ceiling is the same order and nothing useful is larger.
constexpr int kMaximumCanvasPixels = 30000;

std::string format_number(double value) {
  if (!std::isfinite(value)) {
    value = 0.0;
  }
  std::ostringstream stream;
  stream.imbue(std::locale::classic());
  stream << std::setprecision(10) << value;
  return stream.str();
}

std::string format_affine(const Affine& matrix) {
  return format_number(matrix.a) + " " + format_number(matrix.b) + " " + format_number(matrix.c) + " " +
         format_number(matrix.d) + " " + format_number(matrix.e) + " " + format_number(matrix.f);
}

std::string hex_color(RgbColor color) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string text = "#";
  for (const auto channel : {color.red, color.green, color.blue}) {
    text.push_back(kDigits[(channel >> 4) & 0xF]);
    text.push_back(kDigits[channel & 0xF]);
  }
  return text;
}

// The PDF's own resource name is meaningless to a person, so layers are named after
// what they are, numbered in page order like Photoshop names pasted shapes.
std::string numbered_name(std::string_view prefix, int index) {
  return std::string(prefix) + " " + std::to_string(index);
}

// A short, human-readable stand-in for a text layer's name.
std::string text_layer_name(const std::string& utf8) {
  constexpr std::size_t kMaximum = 32;
  std::string name;
  for (const char character : utf8) {
    if (static_cast<unsigned char>(character) < 0x20) {
      name.push_back(' ');
      continue;
    }
    name.push_back(character);
    if (name.size() >= kMaximum) {
      break;
    }
  }
  while (!name.empty() && name.back() == ' ') {
    name.pop_back();
  }
  return name.empty() ? std::string("Text") : name;
}

// Run offsets are UTF-16 code units, matching the text model.
std::int32_t utf16_length(std::string_view utf8) {
  std::int32_t units = 0;
  for (std::size_t index = 0; index < utf8.size();) {
    const auto lead = static_cast<unsigned char>(utf8[index]);
    const int length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : 4;
    units += length == 4 ? 2 : 1;  // astral characters are a surrogate pair
    index += static_cast<std::size_t>(length);
  }
  return units;
}

// The style runs of a text run: one for the whole string, or, for a run whose letters sit at
// different heights (TextRun::steps), one per stretch with its height as the baseline shift.
// The space the file leaves before a stretch is tracking on the character before it, which is
// where both Patchy and Photoshop add tracking: after a character.
std::vector<psd::PsdTextStyleRun> stepped_style_runs(const TextRun& run, const psd::PsdTextStyleRun& whole) {
  std::vector<psd::PsdTextStyleRun> runs;
  const auto add = [&](std::size_t from, std::size_t to, double rise, double tracking) {
    if (to <= from) {
      return;
    }
    auto piece = whole;
    piece.start = utf16_length(std::string_view(run.utf8).substr(0, from));
    piece.length = utf16_length(std::string_view(run.utf8).substr(from, to - from));
    piece.baseline_shift = rise;
    piece.tracking += tracking;
    runs.push_back(std::move(piece));
  };
  // The start of the character that ends just before `end`.
  const auto last_character_start = [&run](std::size_t begin, std::size_t end) {
    std::size_t at = end;
    while (at > begin + 1 && (static_cast<unsigned char>(run.utf8[at - 1]) & 0xC0U) == 0x80U) {
      --at;
    }
    return at > begin ? at - 1 : begin;
  };
  const double em = run.font_size * run.horizontal_scale;
  std::size_t from = 0;
  double rise = 0.0;
  for (std::size_t index = 0; index <= run.steps.size(); ++index) {
    const bool last = index == run.steps.size();
    const std::size_t to = last ? run.utf8.size() : std::min(run.steps[index].utf8_start, run.utf8.size());
    // Thousandths of an em, as the tracking of the whole run is.
    const double gap_tracking = !last && std::abs(em) > 0.0 ? run.steps[index].gap / em * 1000.0 : 0.0;
    if (std::abs(gap_tracking) > 1e-6 && to > from) {
      const std::size_t tail = last_character_start(from, to);
      add(from, tail, rise, 0.0);
      add(tail, to, rise, gap_tracking);
    } else {
      add(from, to, rise, 0.0);
    }
    if (!last) {
      from = std::max(from, to);
      rise = run.steps[index].rise;
    }
  }
  if (runs.empty()) {
    runs.push_back(whole);
  }
  return runs;
}

// Appends where each UTF-16 unit of `run` starts to a kLayerMetadataPdfTextCharacterStarts
// list: document pixels along the baseline from the layer's left edge. `origin` is where the
// run itself starts and `scale` takes its text-space units to document pixels.
void append_character_starts(std::vector<double>& starts, const TextRun& run, double origin, double scale) {
  std::size_t character = 0;
  for (std::size_t index = 0; index < run.utf8.size() && character < run.character_starts.size(); ++character) {
    const auto lead = static_cast<unsigned char>(run.utf8[index]);
    const std::size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : 4;
    starts.insert(starts.end(), length == 4 ? 2U : 1U, origin + run.character_starts[character] * scale);
    index += length;
  }
}

std::string number_list(const std::vector<double>& numbers) {
  std::string list;
  for (const double number : numbers) {
    if (!list.empty()) {
      list.push_back(' ');
    }
    list += format_number(number);
  }
  return list;
}

// Builds the document and receives everything the interpreter emits, in page order,
// which is also bottom-to-top layer order until finish() lists a page of text top down.
class LayerSink final : public ContentSink {
public:
  LayerSink(const File& file, Document& document, Rect canvas, const VectorReadOptions& options)
      : file_(file), document_(document), canvas_(canvas), options_(options) {}

  void on_path(const PaintedPath& painted) override {
    if (painted.path.subpaths.empty()) {
      return;
    }
    flush_text();
    const bool fill_visible = painted.has_fill && paint_is_visible(painted.fill);
    const bool stroke_visible = painted.has_stroke && paint_is_visible(painted.stroke);
    if (!fill_visible && !stroke_visible) {
      return;
    }
    if (options_.discard_offscreen && !intersects_canvas(painted.path)) {
      return;
    }
    if (painted.fill.kind == Paint::Kind::Tiling ||
        (painted.fill.kind == Paint::Kind::Shading && painted.fill.shading == nullptr)) {
      unmodelled_ = true;
      notice(painted.fill.kind == Paint::Kind::Tiling
                 ? "A PDF pattern fill was imported as a flat colour."
                 : "A PDF gradient mesh was imported as a flat colour.");
    }

    auto content = *shape_content_from_painted_path(painted, canvas_);

    Layer layer(document_.allocate_layer_id(), numbered_name("Shape", ++shape_count_), LayerKind::Pixel);
    layer.metadata()[kLayerMetadataVectorShape] = "1";
    mark_layer_vector_block_dirty(layer);
    layer.set_blend_mode(painted.blend);
    // A path's constant alpha becomes layer opacity; the stroke's is relative to it.
    layer.set_opacity(static_cast<float>(shape_layer_opacity(painted)));
    layer.set_vector_shape(std::move(content));
    if (!clip_contains(painted.clip, painted_box(painted), kClipSlackPixels)) {
      attach_clip(layer, painted.clip);
    }
    update_vector_shape_raster(layer, canvas_, &document_.metadata().patterns);
    update_vector_mask_raster(layer, canvas_);
    document_.add_layer(std::move(layer));
  }

  // Runs wait until something else is painted: the ones that carry on a line or a paragraph
  // become one layer (TextBlockBuilder).
  void on_text(const TextRun& run) override {
    // Render mode 7 is clip-only and 3 is invisible; the interpreter already drops
    // those, so anything here is meant to be seen.
    if (!run.utf8.empty() && paint_is_visible(run.render_mode == 1 ? run.stroke : run.fill)) {
      text_.add(run);
    }
  }

  void on_image(const PlacedImage& image) override {
    flush_text();
    std::vector<std::uint8_t> bytes;
    std::string filetype;
    if (image.codec == FilterKind::Dct) {
      // The original JPEG, untranscoded: the smart object holds exactly the bytes
      // the PDF carried.
      bytes = image.encoded;
      filetype = "JPEG";
    } else if (image.codec != FilterKind::None) {
      unmodelled_ = true;
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF image used a codec Patchy cannot import and was skipped."));
      return;
    } else {
      bytes = formats::encode_png_rgba8(image.rgba, image.width, image.height);
      filetype = "png ";
    }
    if (bytes.empty()) {
      return;
    }

    // The CTM maps the unit square onto the placement, so its four corners are the
    // quad. This is why images are smart objects rather than plain pixel layers: a
    // rotated or sheared image survives intact.
    const std::array<std::pair<double, double>, 4> unit = {
        std::pair{0.0, 1.0}, std::pair{1.0, 1.0}, std::pair{1.0, 0.0}, std::pair{0.0, 0.0}};
    SmartObjectPlacement placement;
    placement.uuid = generate_smart_object_uuid();
    for (std::size_t corner = 0; corner < unit.size(); ++corner) {
      const auto point = formats::map_point(image.transform, unit[corner].first, unit[corner].second);
      placement.transform[corner * 2] = point[0];
      placement.transform[corner * 2 + 1] = point[1];
    }
    placement.width = image.width;
    placement.height = image.height;
    placement.placed_type = 2;  // raster

    const auto shared = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
    document_.metadata().smart_objects.add_embedded(placement.uuid,
                                                    numbered_name("Image", image_count_ + 1) +
                                                        (filetype == "JPEG" ? ".jpg" : ".png"),
                                                    filetype, shared);

    Layer layer(document_.allocate_layer_id(), numbered_name("Image", ++image_count_), LayerKind::Pixel);
    // The placed-layer record a PSD save needs (GitHub #828): without it the saved file
    // held the image's bytes with no layer that used them, which Photoshop refuses to
    // open, and the layer came back as plain pixels. It rides the normal
    // preserve-unless-edited machinery, like a smart object made by Place or Convert.
    const auto placed_instance = generate_smart_object_uuid();
    set_layer_smart_object_metadata(layer, placement, placed_instance, "SoLd", {}, {});
    layer.unknown_psd_blocks().push_back(
        UnknownPsdBlock{"SoLd", psd::author_placed_layer_sold_payload(placement, placed_instance)});
    layer.metadata()[kLayerMetadataPdfPendingImage] = "1";
    layer.set_blend_mode(image.blend);
    layer.set_opacity(static_cast<float>(image.alpha));
    layer.set_bounds(placement_bounds(placement));
    if (!clip_contains(image.clip, quad_box(placement.transform), kClipSlackPixels)) {
      attach_clip(layer, image.clip);
    }
    document_.add_layer(std::move(layer));
  }

  void on_shading(std::shared_ptr<const ResolvedShading> shading, const VectorPath& clip) override {
    flush_text();
    if (shading == nullptr) {
      unmodelled_ = true;
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF gradient mesh was not imported."));
      return;
    }
    auto content = shape_content_from_shading(*shading, clip, canvas_);

    Layer layer(document_.allocate_layer_id(), numbered_name("Shape", ++shape_count_), LayerKind::Pixel);
    layer.metadata()[kLayerMetadataVectorShape] = "1";
    mark_layer_vector_block_dirty(layer);
    layer.set_vector_shape(std::move(content));
    update_vector_shape_raster(layer, canvas_, &document_.metadata().patterns);
    document_.add_layer(std::move(layer));
  }

  void on_notice(const std::string& text) override { notice(text); }

  // A transparency group drawn under a blend mode or an alpha: its layers are whatever
  // arrives before the matching end.
  void on_group_begin(const GroupStyle& style) override {
    flush_text();
    groups_.push_back(OpenGroup{document_.layers().size(), style});
  }

  void on_group_end() override {
    flush_text();
    if (groups_.empty()) {
      return;
    }
    const auto group = groups_.back();
    groups_.pop_back();
    auto& layers = document_.layers();
    if (layers.size() <= group.first_layer) {
      return;  // nothing in it was visible
    }
    const float alpha = static_cast<float>(std::clamp(group.style.alpha, 0.0, 1.0));
    const bool plain = group.style.blend == BlendMode::Normal && alpha >= 1.0F;
    if (plain && group.style.masked) {
      // A group under a soft mask is one picture to the mask: several objects get a Normal
      // folder (which composites them by themselves first) for the mask to sit on, where a
      // Pass Through folder would fade each object separately and let the lower ones show
      // through the upper. One object needs no folder.
      if (layers.size() == group.first_layer + 1) {
        return;
      }
    } else if (plain) {
      // Announced only for being isolated: that matters when something inside blends in a
      // mode of its own, which must then stop at the group instead of reaching the page
      // behind it. A folder that is not Pass Through does exactly that. Otherwise the
      // group's layers are ordinary layers.
      const auto blends = [](const auto& self, const Layer& layer) -> bool {
        if (layer.blend_mode() != BlendMode::Normal && layer.blend_mode() != BlendMode::PassThrough) {
          return true;
        }
        return std::any_of(layer.children().begin(), layer.children().end(),
                           [&self](const Layer& child) { return self(self, child); });
      };
      const auto first_layer = layers.begin() + static_cast<std::ptrdiff_t>(group.first_layer);
      if (!std::any_of(first_layer, layers.end(), [&blends](const Layer& layer) { return blends(blends, layer); })) {
        return;
      }
    } else if (layers.size() == group.first_layer + 1) {
      // One object: the group's mode and alpha are that layer's own, with nothing to
      // wrap. Opacities multiply. Only an object that already blends some other way
      // needs the folder below to keep both modes.
      auto& only = layers.back();
      if (only.blend_mode() == BlendMode::Normal ||
          (group.style.blend == BlendMode::Normal && !group.style.isolated)) {
        if (group.style.blend != BlendMode::Normal) {
          only.set_blend_mode(group.style.blend);
        }
        only.set_opacity(only.opacity() * alpha);
        return;
      }
    }
    // Several objects: a folder with the group's mode and opacity around layers that keep
    // their own. A folder that is not Pass Through composites its layers by themselves
    // first, which is what an isolated group does; a non-isolated group differs only when
    // a layer inside has a blend mode of its own, and knockout is not modelled.
    Layer folder(document_.allocate_layer_id(), numbered_name("Group", ++group_count_), LayerKind::Group);
    folder.set_blend_mode(group.style.blend);
    folder.set_opacity(alpha);
    const auto first = layers.begin() + static_cast<std::ptrdiff_t>(group.first_layer);
    for (auto it = first; it != layers.end(); ++it) {
      folder.add_child(std::move(*it));
    }
    layers.erase(first, layers.end());
    document_.add_layer(std::move(folder));
  }

  // Everything painted under one soft mask: the layers that arrive before the matching end.
  void on_soft_mask_begin(const SoftMask& mask) override {
    flush_text();
    masks_.push_back(OpenMask{document_.layers().size(), mask});
  }

  // The mask becomes a layer mask, drawn at the import's resolution: on the one layer it
  // covers, or on a folder around several (Pass Through, so the folder changes nothing but
  // the masking). A mask that cannot be drawn faithfully leaves the artwork as it is, with
  // the notice.
  void on_soft_mask_end() override {
    flush_text();
    if (masks_.empty()) {
      return;
    }
    const auto open = std::move(masks_.back());
    masks_.pop_back();
    auto& layers = document_.layers();
    if (layers.size() <= open.first_layer) {
      return;  // nothing under it was visible
    }
    auto rendered = render_soft_mask(file_, open.mask, canvas_, notices_);
    if (!rendered.has_value()) {
      unmodelled_ = true;
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A PDF soft mask was not applied; the affected artwork imported without it."));
      return;
    }
    if (layers.size() == open.first_layer + 1 && !layers.back().mask().has_value()) {
      layers.back().set_mask(std::move(rendered->mask));
      return;
    }
    Layer folder(document_.allocate_layer_id(), numbered_name("Group", ++group_count_), LayerKind::Group);
    folder.set_blend_mode(BlendMode::PassThrough);
    const auto first = layers.begin() + static_cast<std::ptrdiff_t>(open.first_layer);
    for (auto it = first; it != layers.end(); ++it) {
      folder.add_child(std::move(*it));
    }
    layers.erase(first, layers.end());
    folder.set_mask(std::move(rendered->mask));
    document_.add_layer(std::move(folder));
  }

  // After the page's last object: the text still waiting, and the order of the text layers.
  void finish() {
    flush_text();
    order_text_layers(document_.layers());
  }

  [[nodiscard]] std::vector<std::string> take_notices() { return std::move(notices_); }
  [[nodiscard]] int shape_layers() const noexcept { return shape_count_; }
  [[nodiscard]] int text_layers() const noexcept { return text_count_; }
  [[nodiscard]] int image_layers() const noexcept { return image_count_; }
  [[nodiscard]] bool has_unmodelled_content() const noexcept { return unmodelled_; }

private:
  static bool style_is_plain(const std::string& style) {
    // Anything Patchy can express with the bold and italic flags alone.
    static constexpr std::string_view kPlain[] = {"Regular", "Normal",     "Bold",   "Italic",
                                                  "Oblique", "BoldItalic", "BoldOblique"};
    return std::any_of(std::begin(kPlain), std::end(kPlain),
                       [&style](std::string_view candidate) { return style == candidate; });
  }

  // Half a pixel: a clip that cuts less than that off an object changes nothing.
  static constexpr double kClipSlackPixels = 0.5;

  static InkBox quad_box(const std::array<double, 8>& quad) {
    InkBox box{quad[0], quad[1], quad[0], quad[1]};
    for (std::size_t corner = 1; corner < 4; ++corner) {
      box.unite({quad[corner * 2], quad[corner * 2 + 1], quad[corner * 2], quad[corner * 2 + 1]});
    }
    return box;
  }

  // Everything a path can paint: its outline, and half its stroke around it, as far as the
  // tip of the sharpest corner the miter limit lets stand.
  static InkBox painted_box(const PaintedPath& painted) {
    const auto bounds = painted.path.bounds();
    InkBox box;
    if (bounds.has_value()) {
      box = {bounds->left, bounds->top, bounds->right, bounds->bottom};
    }
    if (painted.has_stroke && paint_is_visible(painted.stroke)) {
      const double reach = painted.stroke_style.width / 2.0 *
                           (painted.stroke_style.join == VectorStrokeJoin::Miter
                                ? std::max(1.5, painted.stroke_style.miter_limit)
                                : 1.5);
      box = {box.left - reach, box.top - reach, box.right + reach, box.bottom + reach};
    }
    return box;
  }

  void flush_text() {
    for (const auto& block : text_.take()) {
      add_text_layer(block);
    }
  }

  // One layer per block: the first run places it, every run is a style run (or several, for
  // letters at other heights), and the lines stand apart by a fixed leading.
  void add_text_layer(const TextBlock& block) {
    const TextRun& first = block.lines.front().pieces.front().run;
    const auto& paint = first.render_mode == 1 ? first.stroke : first.fill;
    const bool paragraph = block.lines.size() > 1;
    const double first_em = first.font_size * first.horizontal_scale;
    // A file may write a size below zero under a matrix that turns it back.
    const auto file_size = [](const TextRun& run) {
      return std::abs(run.font_size) > 1e-6 ? run.font_size : 1e-6;
    };
    const auto em_height = [](const TextRun& run) { return std::hypot(run.transform.c, run.transform.d); };
    // A line counts in ems of its own first run; this is that em in the layer's.
    const auto line_scale = [&](const RunLine& line) {
      const double scale = em_height(line.pieces.front().run) / std::max(em_height(first), 1e-12);
      return std::abs(scale - 1.0) < 1e-6 ? 1.0 : scale;
    };
    // The advance is in text space; the transform's horizontal scale takes it to document
    // pixels.
    const double to_pixels = std::hypot(first.transform.a, first.transform.b) / file_size(first);
    // The layer's own size is a whole number, and the transform takes one such em to the
    // file's: so the first run gets exactly that number, and the others, the heights and the
    // leading follow it. No run may come out under 1, which the text model reads as 1.
    double smallest = 1.0;
    for (const auto& line : block.lines) {
      for (const auto& piece : line.pieces) {
        smallest = std::min(smallest, piece.scale * line_scale(line));
      }
    }
    double layer_size = std::max(1.0, std::round(std::abs(first.font_size)));
    if (layer_size * smallest < 1.0) {
      layer_size = 100.0;
    }

    std::string text;
    std::vector<psd::PsdTextStyleRun> runs;
    std::vector<psd::PsdTextParagraphRun> paragraphs;
    std::vector<double> starts;
    double width = 0.0;
    bool width_is_known = true;
    bool starts_are_known = true;
    StackedLayer stacked;
    InkBox box;
    bool first_piece = true;
    std::size_t characters = 0;
    for (std::size_t index = 0; index < block.lines.size(); ++index) {
      const auto& line = block.lines[index];
      const int line_start = utf16_length(text);
      const double line_em = line_scale(line);
      for (const auto& piece : line.pieces) {
        const TextRun& run = piece.run;
        // This run's text-space units in the first one's (a file can write one size as "16 Tf"
        // and another as "1 Tf" under a scaled matrix), and in the layer's.
        const double scale = piece.scale * line_em;
        const double unit = first.font_size * scale / file_size(run);
        const double size_unit = layer_size * scale / file_size(run);
        const int offset = utf16_length(text);
        for (auto style : stepped_style_runs(run, text_style(run))) {
          style.start += offset;
          style.size *= size_unit;
          style.baseline_shift *= size_unit;
          if (paragraph) {
            style.leading = block.leading * layer_size;
          }
          runs.push_back(std::move(style));
        }
        const double origin = piece.start * line_em * first_em * to_pixels;
        append_character_starts(starts, run, origin, unit * to_pixels);
        width = origin + run.intended_width * unit * to_pixels;
        width_is_known = width_is_known && run.width_is_known;
        starts_are_known = starts_are_known && !run.character_starts.empty();
        if (const auto piece_box = text_run_box(run); first_piece) {
          box = piece_box;
        } else {
          box.unite(piece_box);
        }
        first_piece = false;
        text += run.utf8;
      }
      characters += static_cast<std::size_t>(utf16_length(text) - line_start);
      if (index + 1 < block.lines.size()) {
        // The break belongs to the line it ends, in the style and at the place the line ends.
        text.push_back('\n');
        ++runs.back().length;
        starts.push_back(width);
      }
      psd::PsdTextParagraphRun line_paragraph;
      line_paragraph.start = line_start;
      line_paragraph.length = utf16_length(text) - line_start;
      line_paragraph.justification = block.align == LineAlign::Center ? 2 : block.align == LineAlign::Right ? 1 : 0;
      paragraphs.push_back(line_paragraph);
    }

    Layer layer(document_.allocate_layer_id(), text_layer_name(text), LayerKind::Pixel);
    auto& metadata = layer.metadata();
    metadata[kLayerMetadataText] = text;
    metadata[kLayerMetadataTextFlow] = "point";
    metadata[kLayerMetadataTextFont] = first.family;
    metadata[kLayerMetadataTextSize] = std::to_string(static_cast<int>(layer_size));
    metadata[kLayerMetadataTextColor] = hex_color(paint.color);
    // "true"/"false" as every other reader writes them: the text engine reads nothing else, so
    // "1" lost the layer's own flags when the import finished the layer (GitHub issue 851).
    metadata[kLayerMetadataTextBold] = first.bold ? "true" : "false";
    metadata[kLayerMetadataTextItalic] = first.italic ? "true" : "false";
    metadata[kLayerMetadataTextRuns] = psd::serialize_patchy_text_runs(runs);
    if (paragraph) {
      metadata[kLayerMetadataTextParagraphRuns] = psd::serialize_patchy_paragraph_runs(paragraphs);
      // A fixed leading only lays out under the Photoshop line model.
      metadata[kLayerMetadataTextLayoutMode] = kTextLayoutModePhotoshop;
    }

    // The Qt side finishes the job: it needs font metrics to rasterize and to
    // correct tracking against the width the PDF laid the run out at.
    metadata[kLayerMetadataPdfPendingText] = "1";
    // Centered and right aligned lines hang from their shared center or right edge, so a font of
    // other widths keeps them on it.
    Affine anchored = first.transform;
    const auto anchor = formats::map_point(first.transform, block.anchor, 0.0);
    anchored.e = anchor[0];
    anchored.f = anchor[1];
    metadata[kLayerMetadataPdfTextXfrm] = format_affine(anchored);
    if (width_is_known) {
      metadata[kLayerMetadataPdfTextIntendedWidth] = format_number(width);
      // One character has nothing to keep in place but its start.
      if (starts_are_known && characters > 1) {
        metadata[kLayerMetadataPdfTextCharacterStarts] = number_list(starts);
      }
    }

    layer.set_blend_mode(first.blend);
    layer.set_opacity(static_cast<float>(paint.alpha));
    // Provisional bounds; the render pass sets the real ones from the glyphs.
    layer.set_bounds(Rect{static_cast<std::int32_t>(std::lround(first.transform.e)),
                          static_cast<std::int32_t>(std::lround(first.transform.f)), 1, 1});
    attach_clip(layer, first.clip);

    stacked.box = box;
    auto& place = stacked.text.emplace();
    place.x = first.transform.e;
    place.y = first.transform.f;
    place.em = std::hypot(first.transform.c, first.transform.d);
    place.characters = characters;
    place.one_character = characters == 1;
    const bool one_color = std::all_of(runs.begin(), runs.end(), [&runs](const psd::PsdTextStyleRun& style) {
      return hex_color(style.color) == hex_color(runs.front().color);
    });
    if (one_color && paint.alpha >= 1.0 && first.blend == BlendMode::Normal) {
      place.plain_color = paint.color;
    }
    placed_text_.emplace(layer.id(), stacked);
    document_.add_layer(std::move(layer));
    ++text_count_;
  }

  // The style of a whole run, in the file's own size units. It carries the family the
  // missing-font machinery reads.
  static psd::PsdTextStyleRun text_style(const TextRun& run) {
    psd::PsdTextStyleRun style;
    style.start = 0;
    style.length = utf16_length(run.utf8);
    style.family = run.family;
    style.size = run.font_size;
    style.color = (run.render_mode == 1 ? run.stroke : run.fill).color;
    style.bold = run.bold;
    style.italic = run.italic;
    // Photoshop's rule, which Patchy follows: only Regular and Bold flatten into the
    // bold flag; any other face keeps its name so the right weight resolves.
    if (!run.style.empty() && !style_is_plain(run.style)) {
      style.style = run.style;
    }
    style.horizontal_scale = run.horizontal_scale;
    // PDF character spacing is in unscaled text-space units, the same units
    // Photoshop tracking measures in thousandths of an em.
    if (run.font_size > 0.0) {
      style.tracking = run.character_spacing / run.font_size * 1000.0;
    }
    return style;
  }

  // Where a finished layer is for the ordering: a text layer by its runs, since its pixels
  // come later, a folder by what it holds.
  StackedLayer stacked_layer(const Layer& layer) const {
    if (const auto text = placed_text_.find(layer.id()); text != placed_text_.end()) {
      auto placed = text->second;
      if (layer.blend_mode() != BlendMode::Normal || layer.opacity() < 1.0F) {
        placed.text->plain_color.reset();  // a group gave it its mode or its alpha
      }
      return placed;
    }
    StackedLayer stacked;
    bool any = false;
    for (const auto& child : layer.children()) {
      const auto box = stacked_layer(child).box;
      if (any) {
        stacked.box.unite(box);
      } else {
        stacked.box = box;
      }
      any = true;
    }
    if (!any) {
      const auto bounds = layer.bounds();
      stacked.box = {static_cast<double>(bounds.x), static_cast<double>(bounds.y),
                     static_cast<double>(bounds.x) + bounds.width, static_cast<double>(bounds.y) + bounds.height};
    }
    return stacked;
  }

  // Lists the text layers of the page, and of each folder on it, from the top of the page down
  // where that changes nothing that is drawn (text_layers_top_down).
  void order_text_layers(std::vector<Layer>& layers) {
    for (auto& layer : layers) {
      if (!std::as_const(layer).children().empty()) {
        order_text_layers(layer.children());
      }
    }
    std::vector<StackedLayer> stack;
    stack.reserve(layers.size());
    for (const auto& layer : std::as_const(layers)) {
      stack.push_back(stacked_layer(layer));
    }
    const auto order = text_layers_top_down(stack);
    if (std::is_sorted(order.begin(), order.end())) {
      return;
    }
    std::vector<Layer> sorted;
    sorted.reserve(layers.size());
    for (const auto index : order) {
      sorted.push_back(std::move(layers[index]));
    }
    layers = std::move(sorted);
  }

  Rect placement_bounds(const SmartObjectPlacement& placement) const {
    double left = placement.transform[0];
    double top = placement.transform[1];
    double right = left;
    double bottom = top;
    for (std::size_t corner = 1; corner < 4; ++corner) {
      left = std::min(left, placement.transform[corner * 2]);
      right = std::max(right, placement.transform[corner * 2]);
      top = std::min(top, placement.transform[corner * 2 + 1]);
      bottom = std::max(bottom, placement.transform[corner * 2 + 1]);
    }
    return Rect{static_cast<std::int32_t>(std::floor(left)), static_cast<std::int32_t>(std::floor(top)),
                std::max(1, static_cast<std::int32_t>(std::ceil(right - left))),
                std::max(1, static_cast<std::int32_t>(std::ceil(bottom - top)))};
  }

  void attach_clip(Layer& layer, const VectorPath& clip) {
    if (clip.subpaths.empty()) {
      return;
    }
    LayerVectorMask mask;
    mask.path = clip;
    layer.set_vector_mask(std::move(mask));
    update_vector_mask_raster(layer, canvas_);
  }

  bool intersects_canvas(const VectorPath& path) const {
    const auto bounds = path.bounds();
    if (!bounds.has_value()) {
      return false;
    }
    return bounds->right >= 0.0 && bounds->bottom >= 0.0 &&
           bounds->left <= static_cast<double>(canvas_.width) &&
           bounds->top <= static_cast<double>(canvas_.height);
  }

  void notice(const std::string& text) { add_pdf_notice(notices_, text); }

  const File& file_;
  Document& document_;
  Rect canvas_;
  VectorReadOptions options_;
  std::vector<std::string> notices_;
  int shape_count_{0};
  int text_count_{0};
  int image_count_{0};
  int group_count_{0};
  bool unmodelled_{false};
  // Open transparency groups, innermost last: where each one's layers start.
  struct OpenGroup {
    std::size_t first_layer{0};
    GroupStyle style;
  };
  std::vector<OpenGroup> groups_;
  // Open soft masks, innermost last, the same way.
  struct OpenMask {
    std::size_t first_layer{0};
    SoftMask mask;
  };
  std::vector<OpenMask> masks_;
  // Text runs painted one after the other, not yet layers.
  TextBlockBuilder text_;
  // Where each text layer stands on the page.
  std::map<LayerId, StackedLayer> placed_text_;
};

// The Grayscale import mode: every primitive is copied with its colours made gray and
// handed on, so LayerSink builds exactly what it would from a gray original.
class GraySink final : public ContentSink {
public:
  explicit GraySink(ContentSink& target) : target_(target) {}

  void on_path(const PaintedPath& path) override {
    PaintedPath gray = path;
    gray_paint(gray.fill);
    gray_paint(gray.stroke);
    target_.on_path(gray);
  }

  void on_text(const TextRun& run) override {
    TextRun gray = run;
    gray_paint(gray.fill);
    gray_paint(gray.stroke);
    target_.on_text(gray);
  }

  void on_image(const PlacedImage& image) override {
    PlacedImage gray = image;
    gray_paint(gray.stencil_fill);
    if (gray.codec == FilterKind::Dct && !gray.encoded.empty()) {
      // A JPEG cannot be grayed without decoding it; the gray samples go on as RGBA and
      // the sink writes them as PNG.
      int width = 0;
      int height = 0;
      int components = 0;
      stbi_uc* decoded = stbi_load_from_memory(gray.encoded.data(), static_cast<int>(gray.encoded.size()), &width,
                                               &height, &components, 4);
      if (decoded != nullptr && width > 0 && height > 0) {
        gray.rgba.assign(decoded, decoded + static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
        gray.width = width;
        gray.height = height;
        gray.codec = FilterKind::None;
        gray.encoded.clear();
      } else {
        // CMYK, 12-bit and arithmetic-coded JPEGs: kept as they are, and said so.
        target_.on_notice(
            PATCHY_TRANSLATE_NOOP("QObject", "A PDF image could not be made gray and kept its colors."));
      }
      stbi_image_free(decoded);
    }
    if (gray.codec == FilterKind::None) {
      for (std::size_t index = 0; index + 3U < gray.rgba.size(); index += 4U) {
        const auto value = gray_from_rgb(gray.rgba[index], gray.rgba[index + 1U], gray.rgba[index + 2U]);
        gray.rgba[index] = value;
        gray.rgba[index + 1U] = value;
        gray.rgba[index + 2U] = value;
      }
    }
    target_.on_image(gray);
  }

  void on_shading(std::shared_ptr<const ResolvedShading> shading, const VectorPath& clip) override {
    target_.on_shading(gray_shading(shading), clip);
  }

  void on_notice(const std::string& text) override { target_.on_notice(text); }
  void on_group_begin(const GroupStyle& style) override { target_.on_group_begin(style); }
  void on_group_end() override { target_.on_group_end(); }
  // A mask is luminosity or alpha either way: the target draws it from the file as written.
  void on_soft_mask_begin(const SoftMask& mask) override { target_.on_soft_mask_begin(mask); }
  void on_soft_mask_end() override { target_.on_soft_mask_end(); }

private:
  static void gray_color(RgbColor& color) {
    const auto value = gray_from_rgb(color.red, color.green, color.blue);
    color = RgbColor{value, value, value};
  }

  static std::shared_ptr<const ResolvedShading> gray_shading(const std::shared_ptr<const ResolvedShading>& shading) {
    if (shading == nullptr) {
      return nullptr;
    }
    auto gray = std::make_shared<ResolvedShading>(*shading);
    for (auto& stop : gray->stops) {
      gray_color(stop.second);
    }
    return gray;
  }

  static void gray_paint(Paint& paint) {
    gray_color(paint.color);
    paint.shading = gray_shading(paint.shading);
  }

  ContentSink& target_;
};

}  // namespace

std::vector<std::string> pdf_extensions() {
  return {"pdf"};
}

bool sniff(std::span<const std::uint8_t> bytes) {
  // The header may sit up to 1024 bytes in (clause 7.5.2).
  const std::string_view window(reinterpret_cast<const char*>(bytes.data()),
                                std::min<std::size_t>(bytes.size(), 1029));
  return window.find("%PDF-") != std::string_view::npos;
}

int page_count(std::span<const std::uint8_t> bytes) {
  auto file = File::open({bytes.begin(), bytes.end()}, nullptr);
  return file.has_value() ? static_cast<int>(file->pages().size()) : 0;
}

std::array<int, 2> page_size_in_pixels(std::span<const std::uint8_t> bytes, int page, double pixels_per_point) {
  auto file = File::open({bytes.begin(), bytes.end()}, nullptr);
  if (!file.has_value() || page < 0 || page >= static_cast<int>(file->pages().size())) {
    return {0, 0};
  }
  return page_pixel_size(file->pages()[static_cast<std::size_t>(page)], pixels_per_point);
}

namespace {

std::optional<Affine> inverted(const Affine& matrix) {
  const double det = formats::determinant(matrix);
  if (!(std::abs(det) > 1e-12)) {
    return std::nullopt;
  }
  const double a = matrix.d / det;
  const double b = -matrix.b / det;
  const double c = -matrix.c / det;
  const double d = matrix.a / det;
  return Affine{a, b, c, d, -(a * matrix.e + c * matrix.f), -(b * matrix.e + d * matrix.f)};
}

// Counts what a page paints and remembers the last image that hides everything before it.
class ProbeSink final : public ContentSink {
public:
  ProbeSink(const File& file, double width, double height) : file_(file), width_(width), height_(height) {}

  void on_path(const PaintedPath&) override { ++probe_.painted_paths; }
  void on_text(const TextRun&) override { ++probe_.text_runs; }
  void on_shading(std::shared_ptr<const ResolvedShading>, const VectorPath&) override { ++probe_.shadings; }
  void on_notice(const std::string&) override {}
  // An image inside a group drawn under a blend mode or an alpha is not opaque, whatever
  // its own state says: the group's style is its style.
  void on_group_begin(const GroupStyle& style) override {
    open_groups_.push_back(style.blend != BlendMode::Normal || style.alpha < 1.0);
    styled_groups_ += open_groups_.back() ? 1 : 0;
  }
  void on_group_end() override {
    if (!open_groups_.empty()) {
      styled_groups_ -= open_groups_.back() ? 1 : 0;
      open_groups_.pop_back();
    }
  }
  // Nor is an image under a soft mask.
  void on_soft_mask_begin(const SoftMask&) override { ++styled_groups_; }
  void on_soft_mask_end() override { --styled_groups_; }

  void on_image(const PlacedImage& image) override {
    const bool undecodable =
        image.codec == FilterKind::Jpx || image.codec == FilterKind::CcittFax || image.codec == FilterKind::Jbig2;
    const bool whole_page = covers_canvas(image) && clip_contains(image.clip, {0.0, 0.0, width_, height_}, 0.5);
    if (whole_page && is_opaque(image)) {
      // Everything painted so far is under this image and cannot be seen.
      probe_ = PageProbe{};
      undecodable_area_ = 0.0;
      cover_ = image;
    }
    ++probe_.images;
    if (undecodable) {
      ++probe_.undecodable_images;
      undecodable_area_ += std::min(std::abs(formats::determinant(image.transform)), width_ * height_);
    }
  }

  // `cover` is set only when the page's visible content is that one image.
  [[nodiscard]] PageProbe finish(std::optional<PlacedImage>& cover) {
    probe_.undecodable_coverage =
        width_ * height_ > 0.0 ? std::min(1.0, undecodable_area_ / (width_ * height_)) : 0.0;
    const bool sole = cover_.has_value() && probe_.images == 1 && probe_.painted_paths == 0 &&
                      probe_.text_runs == 0 && probe_.shadings == 0;
    cover = sole ? cover_ : std::nullopt;
    return probe_;
  }

private:
  // Every canvas corner must land inside the image's unit square.
  [[nodiscard]] bool covers_canvas(const PlacedImage& image) const {
    const auto inverse = inverted(image.transform);
    if (!inverse.has_value()) {
      return false;
    }
    constexpr double kSlack = 1e-3;  // a thousandth of the image: under a pixel on any real scan
    for (const auto& corner : {std::pair{0.0, 0.0}, std::pair{width_, 0.0}, std::pair{0.0, height_},
                               std::pair{width_, height_}}) {
      const auto unit = formats::map_point(*inverse, corner.first, corner.second);
      if (unit[0] < -kSlack || unit[0] > 1.0 + kSlack || unit[1] < -kSlack || unit[1] > 1.0 + kSlack) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] bool is_opaque(const PlacedImage& image) const {
    if (image.is_stencil || image.alpha < 0.999 || image.blend != BlendMode::Normal || !image.source.is_stream() ||
        styled_groups_ > 0) {
      return false;
    }
    if (!file_.get(image.source, "SMask").is_null() || !file_.get(image.source, "Mask").is_null()) {
      return false;
    }
    // A JPEG 2000 codestream can carry its own alpha channel (clause 8.9.5.1).
    return file_.get(image.source, "SMaskInData").integer(0) == 0;
  }

  const File& file_;
  double width_;
  double height_;
  PageProbe probe_;
  double undecodable_area_{0.0};
  std::optional<PlacedImage> cover_;
  // Open groups, innermost last: whether each is drawn under a mode or an alpha.
  std::vector<bool> open_groups_;
  int styled_groups_{0};
};

// The cover image as something an export can write back, or null when any part of it
// is outside what the image writer reproduces exactly.
std::shared_ptr<const PdfSourcePage> source_page_from(const File& file, const Page& page, const PlacedImage& image,
                                                      const Affine& base_transform) {
  if (image.codec != FilterKind::Dct && image.codec != FilterKind::Jpx) {
    return nullptr;
  }
  auto source = std::make_shared<PdfSourcePage>();
  source->filter = image.codec == FilterKind::Dct ? "DCTDecode" : "JPXDecode";
  source->image_width = image.width;
  source->image_height = image.height;
  source->bits_per_component = static_cast<int>(file.get(image.source, "BitsPerComponent").integer(8));

  const auto& color_space = file.get(image.source, "ColorSpace");
  if (color_space.is_name()) {
    if (color_space.name() == "DeviceGray") {
      source->color_space = "/DeviceGray";
    } else if (color_space.name() == "DeviceRGB") {
      source->color_space = "/DeviceRGB";
    } else {
      return nullptr;  // CMYK JPEGs need producer-specific /Decode handling; patterns and the rest never apply
    }
  } else if (const auto* array = color_space.array(); array != nullptr) {
    if (array->size() != 2U || file.resolve((*array)[0]).name() != "ICCBased") {
      return nullptr;  // Indexed, Cal*, Lab, Separation: not reproduced here
    }
    const auto& profile_stream = file.resolve((*array)[1]);
    const auto components = static_cast<int>(file.get(profile_stream, "N").integer(0));
    auto profile = file.stream_data(profile_stream);
    if ((components != 1 && components != 3) || !profile.error.empty() || profile.data.empty() ||
        profile.image_codec != FilterKind::None) {
      return nullptr;
    }
    source->icc_profile = std::make_shared<const std::vector<std::uint8_t>>(std::move(profile.data));
    source->icc_components = components;
    source->color_space = "[/ICCBased]";
  } else if (!(color_space.is_null() && image.codec == FilterKind::Jpx)) {
    return nullptr;
  }

  if (const auto& decode = file.get(image.source, "Decode"); !decode.is_null()) {
    const auto numbers = file.numbers(decode);
    if (numbers.empty()) {
      return nullptr;
    }
    std::string text = "[";
    for (std::size_t index = 0; index < numbers.size(); ++index) {
      text += (index == 0 ? "" : " ") + format_number(numbers[index]);
    }
    source->decode = text + "]";
  }

  auto data = file.stream_data(image.source);
  if (!data.error.empty() || data.data.empty() || data.image_codec != image.codec) {
    return nullptr;
  }
  source->image_bytes = std::make_shared<const std::vector<std::uint8_t>>(std::move(data.data));

  // The placement in the page's own (unrotated) space, crop-box corner at the origin,
  // so the exported page can repeat the source's /Rotate and matrix instead of guessing.
  const auto to_user = inverted(base_transform);
  if (!to_user.has_value()) {
    return nullptr;
  }
  Affine placement = formats::multiply(*to_user, image.transform);
  placement.e -= page.crop_box[0];
  placement.f -= page.crop_box[1];
  source->image_matrix = {placement.a, placement.b, placement.c, placement.d, placement.e, placement.f};
  source->page_width_points = page.crop_box[2] - page.crop_box[0];
  source->page_height_points = page.crop_box[3] - page.crop_box[1];
  source->rotate = page.rotate;
  if (!(source->page_width_points > 0.0) || !(source->page_height_points > 0.0)) {
    return nullptr;
  }
  return source;
}

// Collects each image XObject once, in the order the pages paint them.
class ImageListSink final : public ContentSink {
public:
  ImageListSink(const File& file, EmbeddedImageIndex& index) : file_(file), index_(index) {}

  void set_page(int page) noexcept { page_ = page; }

  void on_path(const PaintedPath&) override {}
  void on_text(const TextRun&) override {}
  void on_shading(std::shared_ptr<const ResolvedShading>, const VectorPath&) override {}
  void on_notice(const std::string&) override {}

  void on_image(const PlacedImage& image) override {
    const auto* stream = image.source.stream();
    if (stream == nullptr) {
      return;  // an inline image
    }
    // The same XObject painted again (a logo on every page, a tile repeated) is one image.
    // The stream's place in the file tells two apart; the object number covers a stream
    // parsed twice.
    if (!seen_.insert({stream->owner_number, stream->data_offset}).second) {
      return;
    }
    if (image.codec == FilterKind::Jpx || image.codec == FilterKind::CcittFax || image.codec == FilterKind::Jbig2) {
      ++index_.list.unreadable;
      return;
    }
    EmbeddedImageInfo info;
    info.page = page_;
    info.width = image.width;
    info.height = image.height;
    info.jpeg = image.codec == FilterKind::Dct;
    info.has_mask = !image.is_stencil && (file_.get(image.source, "SMask").stream() != nullptr ||
                                          !file_.get(image.source, "Mask").is_null());
    index_.list.images.push_back(info);
    index_.sources.push_back({image.source, image.resources});
  }

private:
  const File& file_;
  EmbeddedImageIndex& index_;
  std::set<std::pair<std::uint32_t, std::size_t>> seen_;
  int page_{0};
};

}  // namespace

PageReader::PageReader(std::vector<std::uint8_t> bytes, std::string_view password) {
  auto file = File::open(std::move(bytes), &open_notices_, password);
  if (!file.has_value()) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "This file is not a readable PDF."));
  }
  if (!file->decryption_ok()) {
    // Emitting ciphertext as if it were artwork would be worse than refusing.
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "This PDF is password protected."));
  }
  file_ = std::make_unique<File>(std::move(*file));
}

PageReader::~PageReader() = default;
PageReader::PageReader(PageReader&&) noexcept = default;
PageReader& PageReader::operator=(PageReader&&) noexcept = default;

int PageReader::page_count() const noexcept {
  return static_cast<int>(file_->pages().size());
}

PageProbe PageReader::probe_page(int page_index) const {
  if (page_index < 0 || page_index >= page_count()) {
    return {};
  }
  try {
    const auto& page = file_->pages()[static_cast<std::size_t>(page_index)];
    // One pixel per point: the probe only compares shapes, so any scale would do.
    const bool swapped = page.rotate == 90 || page.rotate == 270;
    const double crop_width = page.crop_box[2] - page.crop_box[0];
    const double crop_height = page.crop_box[3] - page.crop_box[1];
    ProbeSink sink(*file_, swapped ? crop_height : crop_width, swapped ? crop_width : crop_height);
    probe_page_content(*file_, page, 1.0, sink);
    std::optional<PlacedImage> cover;
    PageProbe probe = sink.finish(cover);
    if (const auto* annotations = file_->get(page.dict, "Annots").array(); annotations != nullptr) {
      probe.has_annotations = !annotations->empty();
    }
    if (cover.has_value()) {
      probe.source_page = source_page_from(*file_, page, *cover, page_base_transform(page, 1.0));
    }
    return probe;
  } catch (const std::exception&) {
    return {};
  }
}

const EmbeddedImageList& PageReader::images() const {
  if (image_index_ == nullptr) {
    auto index = std::make_unique<EmbeddedImageIndex>();
    ImageListSink sink(*file_, *index);
    for (std::size_t page = 0; page < file_->pages().size(); ++page) {
      sink.set_page(static_cast<int>(page));
      try {
        // Any scale would do: only which images a page paints matters here.
        probe_page_content(*file_, file_->pages()[page], 1.0, sink);
      } catch (const std::exception&) {
        // A page the interpreter cannot follow lists what it painted before that.
      }
    }
    image_index_ = std::move(index);
  }
  return image_index_->list;
}

EmbeddedImage PageReader::read_image(std::size_t index) const {
  (void)images();
  const auto& source = image_index_->sources.at(index);  // std::out_of_range for a bad index
  auto decoded = decode_image_xobject(*file_, source.image, source.resources);
  auto& placed = decoded.image;
  EmbeddedImage result;
  result.width = placed.width;
  result.height = placed.height;
  result.notices = std::move(decoded.notices);
  const auto any_transparent = [](const std::vector<std::uint8_t>& bytes, std::size_t first, std::size_t step) {
    for (std::size_t at = first; at < bytes.size(); at += step) {
      if (bytes[at] != 255) {
        return true;
      }
    }
    return false;
  };
  if (placed.codec == FilterKind::Dct && !placed.encoded.empty()) {
    result.jpeg = std::move(placed.encoded);
    result.has_alpha = any_transparent(decoded.alpha, 0, 1);
    if (result.has_alpha) {
      result.jpeg_alpha = std::move(decoded.alpha);
    }
    return result;
  }
  const auto expected = static_cast<std::size_t>(std::max(0, placed.width)) *
                        static_cast<std::size_t>(std::max(0, placed.height)) * 4U;
  if (placed.codec != FilterKind::None || expected == 0U || placed.rgba.size() != expected) {
    // The interpreter's own notice says why; a stream with no data left none.
    throw std::runtime_error(
        result.notices.empty()
            ? std::string(PATCHY_TRANSLATE_NOOP(
                  "QObject", "A PDF image used a colour format Patchy could not decode and was skipped."))
            : result.notices.front());
  }
  result.rgba = std::move(placed.rgba);
  result.has_alpha = any_transparent(result.rgba, 3, 4);
  return result;
}

VectorReadResult PageReader::read_page(const VectorReadOptions& options) const {
  if (file_->pages().empty()) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "This PDF has no pages."));
  }
  if (options.page < 0 || options.page >= static_cast<int>(file_->pages().size())) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "The requested PDF page does not exist."));
  }

  const auto& page = file_->pages()[static_cast<std::size_t>(options.page)];
  const double scale = options.pixels_per_point > 0.0 ? options.pixels_per_point : 1.0;
  const auto size = page_pixel_size(page, scale);
  if (size[0] > kMaximumCanvasPixels || size[1] > kMaximumCanvasPixels) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "This PDF page is too large to import at the chosen resolution."));
  }

  VectorReadResult result{Document(size[0], size[1], PixelFormat::rgba8()), {}, 0, 0, 0, false};
  // Points to pixels: the document's resolution is what makes the imported artwork
  // print at the size the PDF intended.
  result.document.print_settings().horizontal_ppi = scale * 72.0;
  result.document.print_settings().vertical_ppi = scale * 72.0;

  const Rect canvas{0, 0, size[0], size[1]};
  LayerSink sink(*file_, result.document, canvas, options);
  if (options.grayscale) {
    GraySink gray(sink);
    execute_page(*file_, page, scale, gray, options.unmapped_text);
  } else {
    execute_page(*file_, page, scale, sink, options.unmapped_text);
  }

  sink.finish();
  result.notices = open_notices_;
  for (auto& text : sink.take_notices()) {
    result.notices.push_back(std::move(text));
  }
  result.shape_layers = sink.shape_layers();
  result.text_layers = sink.text_layers();
  result.image_layers = sink.image_layers();
  result.has_unmodelled_content = sink.has_unmodelled_content();

  if (result.document.layers().empty()) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "This PDF page holds no artwork Patchy could import as shapes or text."));
  }
  if (options.white_background) {
    // Opaque RGB under everything, named like every other importer's paper layer so the
    // Background rules (transparent canvas extension stays white) apply to it.
    PixelBuffer paper(size[0], size[1], PixelFormat::rgb8());
    paper.clear(255);
    Layer background(result.document.allocate_layer_id(), "Background", LayerKind::Pixel);
    background.set_pixels(std::move(paper));
    background.set_bounds(canvas);
    auto& layers = result.document.layers();
    layers.insert(layers.begin(), std::move(background));
  }
  if (const auto default_layer = default_non_group_layer_id(result.document.layers()); default_layer.has_value()) {
    result.document.set_active_layer(*default_layer);
  }
  return result;
}

VectorReadResult read_page_as_vectors(std::span<const std::uint8_t> bytes, const VectorReadOptions& options) {
  const PageReader reader(std::vector<std::uint8_t>(bytes.begin(), bytes.end()), options.password);
  return reader.read_page(options);
}

}  // namespace patchy::pdf
