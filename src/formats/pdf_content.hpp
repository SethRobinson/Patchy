#pragma once

#include "core/vector_shape.hpp"
#include "formats/affine.hpp"
#include "formats/pdf_file.hpp"
#include "formats/pdf_fonts.hpp"
#include "formats/pdf_unmapped_text.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// The PDF content-stream interpreter (ISO 32000-1 clause 8 and 9): it walks the
// operators of a page, maintains the graphics state, and hands finished drawing
// primitives to a sink. Qt-free.
//
// The interpreter deliberately does NOT build layers. It emits paths, text runs,
// and image placements in page order, and the sink decides what each becomes:
// pdf_document_read.cpp turns them into shape layers, text layers, and smart
// objects, while tests use a recording sink. That split is what keeps form-XObject
// recursion and clip accumulation out of the layer-building code.

namespace patchy::pdf {

using formats::Affine;

// An axial or radial shading, already evaluated: geometry in DOCUMENT space and
// the colour ramp sampled from the shading's function through its colour space.
struct ResolvedShading {
  bool radial{false};
  double x0{0.0};
  double y0{0.0};
  double r0{0.0};
  double x1{0.0};
  double y1{0.0};
  double r1{0.0};
  // location 0..1, already sorted.
  std::vector<std::pair<double, RgbColor>> stops;
  bool extend_start{false};
  bool extend_end{false};
};

// A resolved paint. PDF colour spaces are collapsed to sRGB here because every
// consumer downstream is sRGB; the conversion notes live beside the code.
struct Paint {
  enum class Kind {
    None,      // the colour space said "do not paint"
    Solid,
    Shading,   // a shading pattern; `shading` carries the evaluated ramp when modelled
    Tiling,    // a tiling pattern the sink must approximate or rasterize
    Unknown,   // an unmodelled space; the sink should fall back to raster
  };
  Kind kind{Kind::Solid};
  RgbColor color{0, 0, 0};
  // Constant alpha from the ExtGState (/ca for fill, /CA for stroke).
  double alpha{1.0};
  // Set when kind is Shading or Tiling: the pattern or shading dictionary, so the
  // sink can inspect it without the interpreter modelling every shading type.
  Object source;
  // Present for axial/radial shading patterns the interpreter could evaluate; the
  // colour member holds the ramp's midpoint as the flat fallback either way.
  std::shared_ptr<const ResolvedShading> shading;
};

struct StrokeStyle {
  double width{1.0};
  VectorStrokeCap cap{VectorStrokeCap::Butt};
  VectorStrokeJoin join{VectorStrokeJoin::Miter};
  double miter_limit{10.0};
  // Lengths in the same units as `width`: device pixels on a painted path (the CTM's
  // scale applied to all three alike), so the sink's width multiples hold at any
  // resolution.
  std::vector<double> dashes;
  double dash_offset{0.0};
};

// Everything a painted path carries. The path is already in device space: the CTM
// is baked into the anchors, matching how core's vector model stores geometry.
struct PaintedPath {
  VectorPath path;
  bool has_fill{false};
  bool fill_even_odd{false};
  Paint fill;
  bool has_stroke{false};
  Paint stroke;
  StrokeStyle stroke_style;
  BlendMode blend{BlendMode::Normal};
  // The accumulated clip, also in device space, empty when nothing clips.
  VectorPath clip;
};

// One run of text placed by a single show-text operator. PDF has no paragraphs:
// every run is positioned absolutely, so a run is the largest unit the file itself
// gives. The layer builder joins runs into lines and paragraphs (pdf_text_layers.hpp).
struct TextRun {
  std::string utf8;
  // Maps text space to device space at the start of the run, font size folded in.
  Affine transform;
  double font_size{0.0};
  // Family, style, and flags from the font resource, already subset-tag-stripped.
  std::string family;
  std::string style;
  bool bold{false};
  bool italic{false};
  Paint fill;
  Paint stroke;
  // Clause 9.3.6: 0 fill, 1 stroke, 2 fill+stroke, 3 invisible, 4-7 also clip.
  int render_mode{0};
  double character_spacing{0.0};
  double word_spacing{0.0};
  double horizontal_scale{1.0};
  double rise{0.0};
  // The font's declared ascent and descent in ems, both positive; zero when unknown.
  double ascent{0.0};
  double descent{0.0};
  // Advance width the PDF intends for this run, in text-space units before the
  // transform. The sink corrects tracking against it so a substituted font keeps
  // the original run width. Zero when the font declared no widths.
  double intended_width{0.0};
  bool width_is_known{false};
  // Where the run leaves the baseline it started on: letters set at other heights that are
  // still one line (a text rise, or each letter placed by hand). From byte `utf8_start` on,
  // the text sits `rise` above the run's first baseline (negative: below), and `gap` is the
  // space the file leaves before that byte beyond the advance of the letter before it. Both
  // are in the units of `font_size`; the gap is already part of `intended_width`. Ordered by
  // `utf8_start`; empty for a run on one baseline.
  struct Step {
    std::size_t utf8_start{0};
    double rise{0.0};
    double gap{0.0};
  };
  std::vector<Step> steps;
  // Where the file starts each character of `utf8` (one entry per code point), along the
  // baseline from the run's start in the units of `intended_width`: the font's own widths
  // with the kerning, spacing and moves between the letters. A substituted font has other
  // widths, and this is what lets the sink keep each word where the file put it. Empty when
  // the font declared no widths or the text is not the glyphs one for one.
  std::vector<double> character_starts;
  BlendMode blend{BlendMode::Normal};
  VectorPath clip;
};

// An image XObject or inline image, placed by the CTM that maps the unit square.
struct PlacedImage {
  Affine transform;
  int width{0};
  int height{0};
  // Either the still-encoded bytes of an image codec (JPEG, JPEG 2000) with
  // `codec` set, or decoded 8-bit RGBA samples with `codec` None.
  FilterKind codec{FilterKind::None};
  std::vector<std::uint8_t> encoded;
  std::vector<std::uint8_t> rgba;
  // The image XObject itself (null for an inline image), so a sink can read entries the
  // interpreter does not model (/SMask, /Decode, the colour space as written) or fetch
  // the stream on its own terms.
  Object source;
  // The resource dictionary in force where the image was painted (the page's or a form's):
  // a named colour space of the image resolves against it.
  Object resources;
  // A stencil mask paints the current fill colour through a 1-bit mask.
  bool is_stencil{false};
  Paint stencil_fill;
  double alpha{1.0};
  BlendMode blend{BlendMode::Normal};
  VectorPath clip;
};

// What a transparency group is composited with as a whole (clause 11.6.6): the blend mode
// and the nonstroking alpha in force when its form XObject is drawn. Everything emitted
// between on_group_begin and on_group_end is the group's content, which starts again from
// Normal and full opacity.
struct GroupStyle {
  BlendMode blend{BlendMode::Normal};
  double alpha{1.0};
  // /I true: the group's objects blend with each other and nothing behind the group.
  bool isolated{false};
  // Drawn under a soft mask (the pair sits inside that mask's bracket): the mask applies to
  // the group's result as one picture, not to each object in it.
  bool masked{false};
};

// A soft mask set by an ExtGState's /SMask (clause 11.6.5.3): a transparency group whose
// luminosity or alpha scales the opacity of everything painted while it is in force. An
// Illustrator opacity mask, and a gradient with an opacity stop, are written this way.
struct SoftMask {
  // /S /Luminosity: the mask is the luminosity of the group composited over the backdrop
  // colour. Otherwise /Alpha: the group's own alpha.
  bool luminosity{true};
  // The /G group, a form XObject.
  Object group;
  // The group's form space to document pixels: the CTM in force when the graphics state was
  // set (not when something is painted under it), with the form's /Matrix applied.
  Affine transform;
  // Luminosity of the /BC backdrop colour through the group's colour space, 0 (black, the
  // default) to 1. It is also what the mask is outside the group's box.
  double backdrop{0.0};
  // A /TR transfer function other than /Identity is present; it is not applied.
  bool has_transfer{false};
};

class ContentSink {
public:
  virtual ~ContentSink() = default;
  // Brackets everything painted under one soft mask: consecutive objects, or one whole
  // transparency group drawn under it (whose own content starts again without a mask).
  // Pairs nest inside group pairs and around them, never across. A sink that ignores them
  // sees the artwork without the mask. render_soft_mask (pdf_soft_mask.hpp) draws one.
  virtual void on_soft_mask_begin(const SoftMask&) {}
  virtual void on_soft_mask_end() {}
  // Brackets the content of a form XObject with a transparency group drawn under a blend
  // mode other than Normal, an alpha below one or a soft mask, or one that is isolated (its
  // objects' own blend modes then stop at the group). Any other group drawn Normal at full
  // opacity is not announced: its content simply follows. Pairs nest. A sink that ignores them
  // sees the group's objects as plain page content.
  virtual void on_group_begin(const GroupStyle&) {}
  virtual void on_group_end() {}
  virtual void on_path(const PaintedPath& path) = 0;
  virtual void on_text(const TextRun& run) = 0;
  // A run in an invisible render mode (3 or 7): a scanned page's text layer. Nothing draws
  // it, so sinks that build a picture ignore it; a sink that wants what a reader would find
  // on the page overrides this.
  virtual void on_hidden_text(const TextRun&) {}
  virtual void on_image(const PlacedImage& image) = 0;
  // A shading painted directly by `sh`, covering the current clip (empty = the whole
  // page). `shading` is null when the type could not be evaluated.
  virtual void on_shading(std::shared_ptr<const ResolvedShading> shading, const VectorPath& clip) = 0;
  // Reports something the interpreter could not model, once per distinct reason.
  virtual void on_notice(const std::string& text) = 0;
};

struct ContentOptions {
  // Maps PDF user space (y up, origin at the crop box corner) to Patchy document
  // pixels (y down, origin top-left). collect_page_content builds it from the page.
  Affine base_transform;
  // A guard against pathological files: form XObjects can nest, and a malicious or
  // damaged one can nest forever.
  int maximum_form_depth{12};
  // Stops runaway content; a real page is far below this.
  std::size_t maximum_primitives{200000};
  // False skips reading and decoding image XObject streams: on_image still fires with the
  // transform, size, `source`, and `codec` (from the filter chain alone), but `encoded`
  // and `rgba` stay empty. For probing what a page is made of without paying for its
  // pixels; a full-page scan is tens of megabytes decoded.
  bool decode_images{true};
  // Asked about visible text the fonts leave unmapped; without it that text is dropped with
  // a notice, as before.
  UnmappedTextResolver unmapped_text;
};

// Runs one content stream. `resources` is the page's or form's resource dictionary.
void execute_content(const File& file, std::span<const std::uint8_t> content, const Object& resources,
                     const ContentOptions& options, ContentSink& sink);

// Runs a soft mask's group into `sink`: its content under the mask's transform, clipped to
// the group's /BBox. Soft masks set inside the group are reported like any other.
void execute_soft_mask_group(const File& file, const SoftMask& mask, ContentSink& sink);

// Concatenates a page's /Contents (which may be an array of streams that only make
// sense joined) and runs it with the transform that maps the page's crop box onto a
// document of `pixels_per_point` scale.
void execute_page(const File& file, const Page& page, double pixels_per_point, ContentSink& sink,
                  const UnmappedTextResolver& unmapped_text = {});
// The same walk with image decoding off (ContentOptions::decode_images).
void probe_page_content(const File& file, const Page& page, double pixels_per_point, ContentSink& sink);

// One image XObject decoded on its own, outside any page: what a page painting it with the
// default graphics state would hand its sink (decoded RGBA with the /SMask or /Mask already
// in the alpha, or a codec's own bytes), for opening a PDF's images as documents.
struct DecodedImage {
  // Empty (no width) when the image could not be decoded; `notices` says why.
  PlacedImage image;
  // Only for an image kept in its codec's encoding (a JPEG): the alpha its /SMask or /Mask
  // gives it, one byte per pixel at the image's width x height. Empty when it has none.
  std::vector<std::uint8_t> alpha;
  std::vector<std::string> notices;
};
// `resources` is the dictionary the image's colour space names resolve against
// (PlacedImage::resources from a probe).
[[nodiscard]] DecodedImage decode_image_xobject(const File& file, const Object& image, const Object& resources);

// The note for visible text whose font gave no characters names the fonts, subset tags
// stripped, between these two (issue 778): "<prefix>Myriad-Roman, Myriad-Bold<suffix>".
// The UI translates it as one sentence around the names.
[[nodiscard]] const char* unmapped_font_notice_prefix() noexcept;
[[nodiscard]] const char* unmapped_font_notice_suffix() noexcept;
[[nodiscard]] std::string unmapped_font_notice(const std::string& font_names);
// Adds `text` to `notices` once. Unmapped-font notes merge into the one already there,
// which then lists each font once, so an import says it in a single note.
void add_pdf_notice(std::vector<std::string>& notices, std::string text);

// The transform from PDF user space to document pixels for a page, including the
// y flip, the crop-box origin, and /Rotate.
[[nodiscard]] Affine page_base_transform(const Page& page, double pixels_per_point);
// Size in document pixels a page occupies under that transform.
[[nodiscard]] std::array<int, 2> page_pixel_size(const Page& page, double pixels_per_point);

}  // namespace patchy::pdf
