#include "formats/svg_document_io.hpp"

#include "core/layer_metadata.hpp"
#include "core/pattern_resource.hpp"
#include "core/rect_utils.hpp"
#include "core/vector_live_shapes.hpp"
#include "core/vector_raster.hpp"
#include "formats/miniz/miniz.h"
#include "formats/stb/stb_image.h"
#include "formats/svg_io_internal.hpp"
#include "formats/gradient_placement.hpp"
#include "formats/vector_fill_rule.hpp"
#include "formats/svg_xml.hpp"
#include "support/translate_noop.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

// SVG import: builds a Document of editable shape layers (groups -> folders,
// rect/circle/ellipse/line -> live shapes, gradients -> gradient fills, simple
// patterns -> PatternStore tiles, clip paths -> vector masks) from the parsed
// XML. Unsupported features degrade with an import notice instead of failing;
// files past the supported subset throw, and the UI's QImageReader fallback
// (the qsvg plugin) then imports them as flattened raster.
//
// Ordering: SVG paints first-to-last = bottom-to-top, exactly Patchy's
// layers()[0]-is-the-bottom convention, so elements append in document order
// with no reversal anywhere (the compositor's composite_sibling_layers walks
// index 0 first).
namespace patchy::svg {
namespace {

using detail::Affine;

// Above this many drawable elements the editable import refuses (one layer
// per element would drown the layer panel); the thrown message reaches the
// user only if the raster fallback also fails.
constexpr std::size_t kMaximumDrawables = 2000;
constexpr int kMaximumUseDepth = 32;
// Markers have their own budget, so arrowheads never push a file past kMaximumDrawables
// (which would flatten it). Past either limit the remaining markers are left out with a
// notice. Layers: everything made from marker content, its folders included. Cost: one
// unit per marker placed and per content element visited, plus one per 64 bytes of that
// element's attributes and text, which bounds path data and embedded images as well.
constexpr std::size_t kMaximumMarkerLayers = 2000;
constexpr std::size_t kMaximumMarkerCost = 250000;
constexpr std::size_t kMarkerCostBytes = 64;
constexpr std::size_t kMaximumInflatedBytes = 256U * 1024U * 1024U;
constexpr std::int32_t kMaximumCanvasSize = 30000;  // matches the PSD writer's .psd cap
constexpr double kEpsilon = 1e-9;
// One side of a pattern tile, in pixels: a larger tile is rasterized at this size and
// scaled up by the fill's pattern_scale.
constexpr std::int32_t kMaximumPatternTileSize = 4096;

// UI-side post-open markers (decoded/rendered by MainWindow after the open:
// placed images go through QImage, which reads more than the vendored stb_image,
// and the formats library has no font engine). The shared key strings live in
// core/layer_metadata.hpp.
constexpr const char* kPendingImageKey = kLayerMetadataSvgPendingImage;
constexpr const char* kPendingTextKey = kLayerMetadataSvgPendingText;
constexpr const char* kTextAnchorKey = kLayerMetadataSvgTextAnchor;
constexpr const char* kTextBaselineXKey = kLayerMetadataSvgTextBaselineX;
constexpr const char* kTextBaselineYKey = kLayerMetadataSvgTextBaselineY;

bool is_ascii_space(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

std::string_view trimmed(std::string_view value) noexcept {
  while (!value.empty() && is_ascii_space(value.front())) {
    value.remove_prefix(1);
  }
  while (!value.empty() && is_ascii_space(value.back())) {
    value.remove_suffix(1);
  }
  return value;
}

std::string lower_ascii(std::string_view value) {
  std::string result(value);
  for (char& c : result) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return result;
}

// Strict whole-string parse (sizes, offsets: trailing junk is a failure).
bool parse_double(std::string_view text, double& value) {
  text = trimmed(text);
  if (text.empty()) {
    return false;
  }
  std::size_t consumed = 0;
  return detail::parse_double_prefix(text, consumed, value) && consumed == text.size();
}

// Leading-number parse with a fallback: CSS-ish values keep their trailing
// units ("stroke-width: 2px" reads as 2).
double number_or(std::string_view text, double fallback) {
  const auto lead = trimmed(text);
  std::size_t consumed = 0;
  double value = fallback;
  return detail::parse_double_prefix(lead, consumed, value) ? value : fallback;
}

// Numbers separated by whitespace and/or commas (the SVG list grammar).
std::vector<double> number_list(std::string_view text) {
  std::vector<double> result;
  std::size_t position = 0;
  while (position < text.size()) {
    while (position < text.size() && (is_ascii_space(text[position]) || text[position] == ',')) {
      ++position;
    }
    if (position >= text.size()) {
      break;
    }
    double value = 0.0;
    std::size_t consumed = 0;
    if (!detail::parse_double_prefix(text.substr(position), consumed, value)) {
      break;
    }
    result.push_back(value);
    position += consumed;
  }
  return result;
}

// --- CSS-lite ---------------------------------------------------------------

// A marker-start/-mid/-end value this reader takes: `none`, a url() reference or a
// CSS-wide keyword. Anything else is an invalid declaration, which the cascade skips.
bool is_marker_value(std::string_view raw) {
  const auto value = lower_ascii(trimmed(raw));
  return value == "none" || value == "inherit" || value == "initial" || value == "unset" ||
         (value.starts_with("url(") && value.ends_with(')'));
}

constexpr std::array<const char*, 3> kMarkerProperties{"marker-start", "marker-mid", "marker-end"};

// "name: value; ..." declarations. Property names lower-case; values keep
// their case (paint references and font names are case-sensitive). The `marker`
// shorthand becomes its three longhands here, where the declaration order is still
// known: "marker: none" after "marker-end: url(#a)" clears it.
std::map<std::string, std::string, std::less<>> parse_declarations(std::string_view text) {
  std::map<std::string, std::string, std::less<>> result;
  std::size_t start = 0;
  while (start < text.size()) {
    auto end = text.find(';', start);
    if (end == std::string_view::npos) {
      end = text.size();
    }
    const auto declaration = text.substr(start, end - start);
    if (const auto colon = declaration.find(':'); colon != std::string_view::npos) {
      auto name = lower_ascii(trimmed(declaration.substr(0, colon)));
      auto value = std::string(trimmed(declaration.substr(colon + 1)));
      if (name == "marker" || name == "marker-start" || name == "marker-mid" || name == "marker-end") {
        if (const auto important = lower_ascii(value).rfind("!important"); important != std::string::npos) {
          value = std::string(trimmed(std::string_view(value).substr(0, important)));
        }
        if (is_marker_value(value)) {
          for (const auto* property : kMarkerProperties) {
            if (name == "marker" || name == property) {
              result[property] = value;
            }
          }
        }
      } else if (!name.empty()) {
        result[std::move(name)] = std::move(value);
      }
    }
    start = end + 1;
  }
  return result;
}

// The subset real exporters emit: flat type/.class/#id selectors (Illustrator
// writes ".st0{fill:#FF0000;}" blocks). Combinators and pseudo-classes are
// skipped whole.
struct CssRule {
  enum class Kind { Type, Class, Id } kind{Kind::Type};
  std::string selector;
  std::map<std::string, std::string, std::less<>> values;
  int order{0};
};

void collect_css_rules(const XmlNode& node, std::vector<CssRule>& rules, int& order) {
  if (node.name == "style") {
    const auto css = node.all_text();
    std::size_t position = 0;
    while (position < css.size()) {
      const auto open = css.find('{', position);
      if (open == std::string::npos) {
        break;
      }
      const auto close = css.find('}', open + 1);
      if (close == std::string::npos) {
        break;
      }
      const auto body = parse_declarations(std::string_view(css).substr(open + 1, close - open - 1));
      const std::string_view selectors = std::string_view(css).substr(position, open - position);
      std::size_t selector_start = 0;
      while (selector_start <= selectors.size()) {
        auto comma = selectors.find(',', selector_start);
        if (comma == std::string_view::npos) {
          comma = selectors.size();
        }
        const auto selector = trimmed(selectors.substr(selector_start, comma - selector_start));
        if (!selector.empty() && selector.find_first_of(" \t\n>+~[:") == std::string_view::npos) {
          CssRule rule;
          rule.kind = selector.front() == '#'   ? CssRule::Kind::Id
                      : selector.front() == '.' ? CssRule::Kind::Class
                                                : CssRule::Kind::Type;
          rule.selector = std::string(rule.kind == CssRule::Kind::Type ? selector : selector.substr(1));
          rule.values = body;
          rule.order = order++;
          rules.push_back(std::move(rule));
        }
        selector_start = comma + 1;
      }
      position = close + 1;
    }
  }
  for (const auto& child : node.children) {
    if (!child.is_text()) {
      collect_css_rules(child, rules, order);
    }
  }
}

bool node_has_class(const XmlNode& node, std::string_view wanted) {
  const auto* classes = node.attribute("class");
  if (classes == nullptr) {
    return false;
  }
  std::string_view remaining = *classes;
  while (!remaining.empty()) {
    while (!remaining.empty() && is_ascii_space(remaining.front())) {
      remaining.remove_prefix(1);
    }
    auto end = std::size_t{0};
    while (end < remaining.size() && !is_ascii_space(remaining[end])) {
      ++end;
    }
    if (remaining.substr(0, end) == wanted) {
      return true;
    }
    remaining.remove_prefix(end);
  }
  return false;
}

bool rule_matches(const CssRule& rule, const XmlNode& node) {
  switch (rule.kind) {
    case CssRule::Kind::Type:
      return node.name == rule.selector;
    case CssRule::Kind::Class:
      return node_has_class(node, rule.selector);
    case CssRule::Kind::Id: {
      const auto* id = node.attribute("id");
      return id != nullptr && *id == rule.selector;
    }
  }
  return false;
}

// --- style model ------------------------------------------------------------

struct Style {
  // Paint values keep their original case: url(#SVGID_1_) references are
  // case-sensitive ids.
  std::string fill{"black"};
  std::string stroke{"none"};
  std::string color{"black"};
  double fill_opacity{1.0};
  double stroke_opacity{1.0};
  double opacity{1.0};  // not inherited
  double stroke_width{1.0};
  double stroke_miterlimit{4.0};
  double stroke_dashoffset{0.0};
  std::vector<double> stroke_dashes;  // user units ("none" = empty)
  VectorStrokeCap cap{VectorStrokeCap::Butt};
  VectorStrokeJoin join{VectorStrokeJoin::Miter};
  bool even_odd{false};       // fill-rule
  bool display_none{false};   // not inherited (a hidden group hides via the folder)
  bool visible{true};         // visibility, inherited
  std::string blend{"normal"};  // mix-blend-mode, not inherited
  std::string font_family{"Arial"};
  double font_size{16.0};
  bool bold{false};
  bool italic{false};
  std::string text_anchor{"start"};
  std::array<std::string, 3> markers{"none", "none", "none"};  // start, mid, end
  std::string paint_order{"normal"};
  std::string overflow{"hidden"};  // not inherited; read for <marker>, which browsers clip by default
};

void apply_style_value(Style& style, const Style& inherited, std::string_view raw_name, std::string_view raw_value) {
  const auto name = lower_ascii(raw_name);
  const auto value = std::string(trimmed(raw_value));
  const auto keyword = lower_ascii(value);
  for (std::size_t i = 0; i < kMarkerProperties.size(); ++i) {
    if (name == kMarkerProperties[i]) {
      if (is_marker_value(value)) {
        style.markers[i] = keyword == "inherit" || keyword == "unset" ? inherited.markers[i]
                           : keyword == "initial"                     ? std::string("none")
                                                                      : value;
      }
      return;
    }
  }
  if (keyword == "inherit") {
    return;  // keep the inherited value already in `style`
  }
  if (name == "fill") {
    style.fill = value;
  } else if (name == "stroke") {
    style.stroke = value;
  } else if (name == "color") {
    style.color = value;
  } else if (name == "fill-opacity") {
    style.fill_opacity = std::clamp(number_or(value, style.fill_opacity), 0.0, 1.0);
  } else if (name == "stroke-opacity") {
    style.stroke_opacity = std::clamp(number_or(value, style.stroke_opacity), 0.0, 1.0);
  } else if (name == "opacity") {
    style.opacity = std::clamp(number_or(value, style.opacity), 0.0, 1.0);
  } else if (name == "stroke-width") {
    style.stroke_width = std::max(0.0, number_or(value, style.stroke_width));
  } else if (name == "stroke-miterlimit") {
    style.stroke_miterlimit = std::max(1.0, number_or(value, style.stroke_miterlimit));
  } else if (name == "stroke-dashoffset") {
    style.stroke_dashoffset = number_or(value, style.stroke_dashoffset);
  } else if (name == "stroke-dasharray") {
    style.stroke_dashes = keyword == "none" ? std::vector<double>{} : number_list(value);
  } else if (name == "stroke-linecap") {
    style.cap = keyword == "round"    ? VectorStrokeCap::Round
                : keyword == "square" ? VectorStrokeCap::Square
                                      : VectorStrokeCap::Butt;
  } else if (name == "stroke-linejoin") {
    style.join = keyword == "round"   ? VectorStrokeJoin::Round
                 : keyword == "bevel" ? VectorStrokeJoin::Bevel
                                      : VectorStrokeJoin::Miter;
  } else if (name == "fill-rule") {
    style.even_odd = keyword == "evenodd";
  } else if (name == "display") {
    style.display_none = keyword == "none";
  } else if (name == "visibility") {
    style.visible = keyword != "hidden" && keyword != "collapse";
  } else if (name == "mix-blend-mode") {
    style.blend = keyword;
  } else if (name == "font-family") {
    // First family of the list, quotes stripped, case preserved.
    auto family = value.substr(0, value.find(','));
    auto family_view = trimmed(family);
    if (family_view.size() >= 2 && (family_view.front() == '"' || family_view.front() == '\'') &&
        family_view.back() == family_view.front()) {
      family_view = family_view.substr(1, family_view.size() - 2);
    }
    if (!family_view.empty()) {
      style.font_family = std::string(family_view);
    }
  } else if (name == "font-size") {
    style.font_size = std::max(1.0, number_or(value, style.font_size));
  } else if (name == "font-weight") {
    style.bold = keyword == "bold" || keyword == "bolder" || number_or(keyword, 400.0) >= 600.0;
  } else if (name == "font-style") {
    style.italic = keyword == "italic" || keyword == "oblique";
  } else if (name == "text-anchor") {
    style.text_anchor = keyword;
  } else if (name == "paint-order") {
    style.paint_order = keyword;
  } else if (name == "overflow") {
    style.overflow = keyword;
  }
}

// CSS cascade order: presentation attributes lose to stylesheet rules, which
// lose to the inline style attribute (specificity within the sheet:
// type < class < id, later rules win ties).
Style resolve_style(const XmlNode& node, const Style& inherited, const std::vector<CssRule>& rules) {
  Style style = inherited;
  style.opacity = 1.0;
  style.display_none = false;
  style.blend = "normal";
  style.overflow = "hidden";
  for (const auto& [name, value] : node.attributes) {
    if (name != "style") {
      apply_style_value(style, inherited, name, value);
    }
  }
  std::vector<const CssRule*> applicable;
  for (const auto& rule : rules) {
    if (rule_matches(rule, node)) {
      applicable.push_back(&rule);
    }
  }
  std::stable_sort(applicable.begin(), applicable.end(), [](const CssRule* left, const CssRule* right) {
    const auto rank = [](CssRule::Kind kind) {
      return kind == CssRule::Kind::Id ? 2 : kind == CssRule::Kind::Class ? 1 : 0;
    };
    if (rank(left->kind) != rank(right->kind)) {
      return rank(left->kind) < rank(right->kind);
    }
    return left->order < right->order;
  });
  for (const auto* rule : applicable) {
    for (const auto& [name, value] : rule->values) {
      apply_style_value(style, inherited, name, value);
    }
  }
  if (const auto* inline_style = node.attribute("style")) {
    for (const auto& [name, value] : parse_declarations(*inline_style)) {
      apply_style_value(style, inherited, name, value);
    }
  }
  return style;
}

// --- colors -----------------------------------------------------------------

struct ColorEntry {
  const char* name;
  std::uint32_t rgb;
};

// The CSS/SVG named colors (both gray/grey spellings ride the table).
constexpr ColorEntry kNamedColors[] = {
    {"aliceblue", 0xF0F8FF},    {"antiquewhite", 0xFAEBD7},    {"aqua", 0x00FFFF},
    {"aquamarine", 0x7FFFD4},   {"azure", 0xF0FFFF},           {"beige", 0xF5F5DC},
    {"bisque", 0xFFE4C4},       {"black", 0x000000},           {"blanchedalmond", 0xFFEBCD},
    {"blue", 0x0000FF},         {"blueviolet", 0x8A2BE2},      {"brown", 0xA52A2A},
    {"burlywood", 0xDEB887},    {"cadetblue", 0x5F9EA0},       {"chartreuse", 0x7FFF00},
    {"chocolate", 0xD2691E},    {"coral", 0xFF7F50},           {"cornflowerblue", 0x6495ED},
    {"cornsilk", 0xFFF8DC},     {"crimson", 0xDC143C},         {"cyan", 0x00FFFF},
    {"darkblue", 0x00008B},     {"darkcyan", 0x008B8B},        {"darkgoldenrod", 0xB8860B},
    {"darkgray", 0xA9A9A9},     {"darkgreen", 0x006400},       {"darkgrey", 0xA9A9A9},
    {"darkkhaki", 0xBDB76B},    {"darkmagenta", 0x8B008B},     {"darkolivegreen", 0x556B2F},
    {"darkorange", 0xFF8C00},   {"darkorchid", 0x9932CC},      {"darkred", 0x8B0000},
    {"darksalmon", 0xE9967A},   {"darkseagreen", 0x8FBC8F},    {"darkslateblue", 0x483D8B},
    {"darkslategray", 0x2F4F4F},{"darkslategrey", 0x2F4F4F},   {"darkturquoise", 0x00CED1},
    {"darkviolet", 0x9400D3},   {"deeppink", 0xFF1493},        {"deepskyblue", 0x00BFFF},
    {"dimgray", 0x696969},      {"dimgrey", 0x696969},         {"dodgerblue", 0x1E90FF},
    {"firebrick", 0xB22222},    {"floralwhite", 0xFFFAF0},     {"forestgreen", 0x228B22},
    {"fuchsia", 0xFF00FF},      {"gainsboro", 0xDCDCDC},       {"ghostwhite", 0xF8F8FF},
    {"gold", 0xFFD700},         {"goldenrod", 0xDAA520},       {"gray", 0x808080},
    {"green", 0x008000},        {"greenyellow", 0xADFF2F},     {"grey", 0x808080},
    {"honeydew", 0xF0FFF0},     {"hotpink", 0xFF69B4},         {"indianred", 0xCD5C5C},
    {"indigo", 0x4B0082},       {"ivory", 0xFFFFF0},           {"khaki", 0xF0E68C},
    {"lavender", 0xE6E6FA},     {"lavenderblush", 0xFFF0F5},   {"lawngreen", 0x7CFC00},
    {"lemonchiffon", 0xFFFACD}, {"lightblue", 0xADD8E6},       {"lightcoral", 0xF08080},
    {"lightcyan", 0xE0FFFF},    {"lightgoldenrodyellow", 0xFAFAD2}, {"lightgray", 0xD3D3D3},
    {"lightgreen", 0x90EE90},   {"lightgrey", 0xD3D3D3},       {"lightpink", 0xFFB6C1},
    {"lightsalmon", 0xFFA07A},  {"lightseagreen", 0x20B2AA},   {"lightskyblue", 0x87CEFA},
    {"lightslategray", 0x778899},{"lightslategrey", 0x778899}, {"lightsteelblue", 0xB0C4DE},
    {"lightyellow", 0xFFFFE0},  {"lime", 0x00FF00},            {"limegreen", 0x32CD32},
    {"linen", 0xFAF0E6},        {"magenta", 0xFF00FF},         {"maroon", 0x800000},
    {"mediumaquamarine", 0x66CDAA}, {"mediumblue", 0x0000CD},  {"mediumorchid", 0xBA55D3},
    {"mediumpurple", 0x9370DB}, {"mediumseagreen", 0x3CB371},  {"mediumslateblue", 0x7B68EE},
    {"mediumspringgreen", 0x00FA9A}, {"mediumturquoise", 0x48D1CC}, {"mediumvioletred", 0xC71585},
    {"midnightblue", 0x191970}, {"mintcream", 0xF5FFFA},       {"mistyrose", 0xFFE4E1},
    {"moccasin", 0xFFE4B5},     {"navajowhite", 0xFFDEAD},     {"navy", 0x000080},
    {"oldlace", 0xFDF5E6},      {"olive", 0x808000},           {"olivedrab", 0x6B8E23},
    {"orange", 0xFFA500},       {"orangered", 0xFF4500},       {"orchid", 0xDA70D6},
    {"palegoldenrod", 0xEEE8AA},{"palegreen", 0x98FB98},       {"paleturquoise", 0xAFEEEE},
    {"palevioletred", 0xDB7093},{"papayawhip", 0xFFEFD5},      {"peachpuff", 0xFFDAB9},
    {"peru", 0xCD853F},         {"pink", 0xFFC0CB},            {"plum", 0xDDA0DD},
    {"powderblue", 0xB0E0E6},   {"purple", 0x800080},          {"rebeccapurple", 0x663399},
    {"red", 0xFF0000},          {"rosybrown", 0xBC8F8F},       {"royalblue", 0x4169E1},
    {"saddlebrown", 0x8B4513},  {"salmon", 0xFA8072},          {"sandybrown", 0xF4A460},
    {"seagreen", 0x2E8B57},     {"seashell", 0xFFF5EE},        {"sienna", 0xA0522D},
    {"silver", 0xC0C0C0},       {"skyblue", 0x87CEEB},         {"slateblue", 0x6A5ACD},
    {"slategray", 0x708090},    {"slategrey", 0x708090},       {"snow", 0xFFFAFA},
    {"springgreen", 0x00FF7F},  {"steelblue", 0x4682B4},       {"tan", 0xD2B48C},
    {"teal", 0x008080},         {"thistle", 0xD8BFD8},         {"tomato", 0xFF6347},
    {"turquoise", 0x40E0D0},    {"violet", 0xEE82EE},          {"wheat", 0xF5DEB3},
    {"white", 0xFFFFFF},        {"whitesmoke", 0xF5F5F5},      {"yellow", 0xFFFF00},
    {"yellowgreen", 0x9ACD32},
};

// RGBA in 0..1; nullopt for "none" and unparseable values.
std::optional<std::array<double, 4>> parse_color(std::string_view raw) {
  const auto value = lower_ascii(trimmed(raw));
  if (value.empty() || value == "none") {
    return std::nullopt;
  }
  if (value == "transparent") {
    return std::array<double, 4>{0.0, 0.0, 0.0, 0.0};
  }
  const auto nibble = [](char c) -> int {
    if (c >= '0' && c <= '9') {
      return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
      return c - 'a' + 10;
    }
    return -1;
  };
  if (value.front() == '#') {
    const std::string_view hex = std::string_view(value).substr(1);
    if (hex.size() == 3 || hex.size() == 4) {
      std::array<double, 4> out{0.0, 0.0, 0.0, 1.0};
      for (std::size_t i = 0; i < hex.size(); ++i) {
        const int n = nibble(hex[i]);
        if (n < 0) {
          return std::nullopt;
        }
        out[i] = static_cast<double>(n * 17) / 255.0;
      }
      return out;
    }
    if (hex.size() == 6 || hex.size() == 8) {
      std::array<double, 4> out{0.0, 0.0, 0.0, 1.0};
      for (std::size_t i = 0; i < hex.size() / 2; ++i) {
        const int high = nibble(hex[i * 2]);
        const int low = nibble(hex[i * 2 + 1]);
        if (high < 0 || low < 0) {
          return std::nullopt;
        }
        out[i] = static_cast<double>(high * 16 + low) / 255.0;
      }
      return out;
    }
    return std::nullopt;
  }
  const auto open = value.find('(');
  const auto close = value.rfind(')');
  if (open != std::string::npos && close != std::string::npos && close > open) {
    const auto function = value.substr(0, open);
    auto body = value.substr(open + 1, close - open - 1);
    std::replace(body.begin(), body.end(), ',', ' ');
    std::replace(body.begin(), body.end(), '/', ' ');
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start < body.size()) {
      while (start < body.size() && is_ascii_space(body[start])) {
        ++start;
      }
      auto end = start;
      while (end < body.size() && !is_ascii_space(body[end])) {
        ++end;
      }
      if (end > start) {
        parts.push_back(body.substr(start, end - start));
      }
      start = end;
    }
    const auto channel = [](std::string part, double full_scale) {
      const bool percent = part.ends_with('%');
      if (percent) {
        part.pop_back();
      }
      return std::clamp(number_or(part, 0.0) / (percent ? 100.0 : full_scale), 0.0, 1.0);
    };
    if ((function == "rgb" || function == "rgba") && parts.size() >= 3) {
      std::array<double, 4> out{channel(parts[0], 255.0), channel(parts[1], 255.0), channel(parts[2], 255.0), 1.0};
      if (parts.size() > 3) {
        out[3] = channel(parts[3], 1.0);
      }
      return out;
    }
    if ((function == "hsl" || function == "hsla") && parts.size() >= 3) {
      double hue = number_or(parts[0], 0.0);
      hue = std::fmod(std::fmod(hue, 360.0) + 360.0, 360.0) / 360.0;
      const double saturation = channel(parts[1], 100.0);
      const double lightness = channel(parts[2], 100.0);
      const auto component = [](double p, double q, double t) {
        if (t < 0.0) {
          t += 1.0;
        }
        if (t > 1.0) {
          t -= 1.0;
        }
        if (t < 1.0 / 6.0) {
          return p + (q - p) * 6.0 * t;
        }
        if (t < 0.5) {
          return q;
        }
        if (t < 2.0 / 3.0) {
          return p + (q - p) * (2.0 / 3.0 - t) * 6.0;
        }
        return p;
      };
      std::array<double, 4> out{lightness, lightness, lightness, 1.0};
      if (saturation > 0.0) {
        const double q = lightness < 0.5 ? lightness * (1.0 + saturation) : lightness + saturation - lightness * saturation;
        const double p = 2.0 * lightness - q;
        out[0] = component(p, q, hue + 1.0 / 3.0);
        out[1] = component(p, q, hue);
        out[2] = component(p, q, hue - 1.0 / 3.0);
      }
      if (parts.size() > 3) {
        out[3] = channel(parts[3], 1.0);
      }
      return out;
    }
    return std::nullopt;
  }
  for (const auto& entry : kNamedColors) {
    if (value == entry.name) {
      return std::array<double, 4>{static_cast<double>((entry.rgb >> 16) & 255U) / 255.0,
                                   static_cast<double>((entry.rgb >> 8) & 255U) / 255.0,
                                   static_cast<double>(entry.rgb & 255U) / 255.0, 1.0};
    }
  }
  return std::nullopt;
}

RgbColor to_rgb(const std::array<double, 4>& color) {
  const auto byte = [](double v) {
    return static_cast<std::uint8_t>(std::clamp<long>(std::lround(v * 255.0), 0, 255));
  };
  return {byte(color[0]), byte(color[1]), byte(color[2])};
}

// --- transforms -------------------------------------------------------------

// transform="..." lists. Lenient: an unparseable tail stops the walk instead
// of failing the import.
Affine parse_transform(std::string_view text) {
  Affine result;
  std::size_t position = 0;
  while (position < text.size()) {
    while (position < text.size() && (is_ascii_space(text[position]) || text[position] == ',')) {
      ++position;
    }
    const auto open = text.find('(', position);
    if (open == std::string_view::npos) {
      break;
    }
    const auto close = text.find(')', open + 1);
    if (close == std::string_view::npos) {
      break;
    }
    const auto name = lower_ascii(trimmed(text.substr(position, open - position)));
    const auto values = number_list(text.substr(open + 1, close - open - 1));
    Affine part;
    if (name == "matrix" && values.size() == 6) {
      part = {values[0], values[1], values[2], values[3], values[4], values[5]};
    } else if (name == "translate" && !values.empty()) {
      part.e = values[0];
      part.f = values.size() > 1 ? values[1] : 0.0;
    } else if (name == "scale" && !values.empty()) {
      part.a = values[0];
      part.d = values.size() > 1 ? values[1] : values[0];
    } else if (name == "rotate" && !values.empty()) {
      const double radians = values[0] * std::numbers::pi / 180.0;
      const double c = std::cos(radians);
      const double s = std::sin(radians);
      const Affine rotation{c, s, -s, c, 0.0, 0.0};
      if (values.size() >= 3) {
        part = detail::multiply(Affine{1, 0, 0, 1, values[1], values[2]},
                                detail::multiply(rotation, Affine{1, 0, 0, 1, -values[1], -values[2]}));
      } else {
        part = rotation;
      }
    } else if (name == "skewx" && !values.empty()) {
      part.c = std::tan(values[0] * std::numbers::pi / 180.0);
    } else if (name == "skewy" && !values.empty()) {
      part.b = std::tan(values[0] * std::numbers::pi / 180.0);
    }
    result = detail::multiply(result, part);
    position = close + 1;
  }
  return result;
}

// A viewBox onto a width x height viewport at the origin, with the full
// preserveAspectRatio grammar (default xMidYMid meet). `view` is the four parsed
// viewBox numbers with a positive size.
Affine view_box_transform(const std::vector<double>& view, double width, double height,
                          const std::string* aspect_ratio) {
  const double scale_x = width / view[2];
  const double scale_y = height / view[3];
  const auto par = lower_ascii(aspect_ratio != nullptr ? trimmed(*aspect_ratio) : "xmidymid meet");
  if (par.find("none") != std::string::npos) {
    return {scale_x, 0, 0, scale_y, -view[0] * scale_x, -view[1] * scale_y};
  }
  const bool slice = par.find("slice") != std::string::npos;
  const double scale = slice ? std::max(scale_x, scale_y) : std::min(scale_x, scale_y);
  double align_x = 0.5;
  double align_y = 0.5;
  if (par.find("xmin") != std::string::npos) {
    align_x = 0.0;
  } else if (par.find("xmax") != std::string::npos) {
    align_x = 1.0;
  }
  if (par.find("ymin") != std::string::npos) {
    align_y = 0.0;
  } else if (par.find("ymax") != std::string::npos) {
    align_y = 1.0;
  }
  return {scale, 0, 0, scale, -view[0] * scale + (width - view[2] * scale) * align_x,
          -view[1] * scale + (height - view[3] * scale) * align_y};
}

// --- path data --------------------------------------------------------------

using Vec2 = std::array<double, 2>;

// One command of an element's outline as the file wrote it: markers sit on these
// vertices, not on the anchors the arc conversion and the fill-rule decomposition
// make. The tangents leave the segment's start and arrive at its end; both are zero
// for a zero-length segment.
struct PathSegment {
  enum class Kind { Move, Draw, Close } kind{Kind::Move};
  Vec2 end{};
  Vec2 start_tangent{};
  Vec2 end_tangent{};
};

bool is_zero(const Vec2& vector) noexcept {
  return std::hypot(vector[0], vector[1]) < kEpsilon;
}

Vec2 between(const Vec2& from, const Vec2& to) noexcept {
  return {to[0] - from[0], to[1] - from[1]};
}

PathSegment line_segment(PathSegment::Kind kind, const Vec2& from, const Vec2& to) noexcept {
  return {kind, to, between(from, to), between(from, to)};
}

// A cubic whose control point sits on its end takes the direction from the next point.
PathSegment cubic_segment(const Vec2& from, const Vec2& control1, const Vec2& control2, const Vec2& to) noexcept {
  PathSegment segment{PathSegment::Kind::Draw, to, between(from, control1), between(control2, to)};
  if (is_zero(segment.start_tangent)) {
    segment.start_tangent = is_zero(between(from, control2)) ? between(from, to) : between(from, control2);
  }
  if (is_zero(segment.end_tangent)) {
    segment.end_tangent = is_zero(between(control1, to)) ? between(from, to) : between(control1, to);
  }
  return segment;
}

// A vertex a marker can sit on, with the unit direction orient="auto" turns it to.
struct MarkerVertex {
  Vec2 point{};
  Vec2 direction{1.0, 0.0};
};

// Half way between two unit directions. A path that turns straight back has no such
// direction; browsers put the marker a quarter turn counterclockwise from the way in.
Vec2 bisect_directions(const Vec2& in, const Vec2& out) noexcept {
  const Vec2 sum{in[0] + out[0], in[1] + out[1]};
  const double length = std::hypot(sum[0], sum[1]);
  if (length < kEpsilon) {
    return {in[1], -in[0]};
  }
  return {sum[0] / length, sum[1] / length};
}

// The vertices of an outline and their directions (SVG 2 "Path directionality" and
// "Rendering markers"): the path direction at the ends of an open subpath, half way
// between the two segments everywhere else, the joined ends of a closed subpath
// included. A zero-length segment starts in the direction the one before it ended in
// and ends in the direction the next one starts in, within its own subpath, and the
// x axis stands in when the whole subpath has no length.
std::vector<MarkerVertex> marker_vertices(const std::vector<PathSegment>& segments) {
  std::vector<MarkerVertex> vertices;
  vertices.reserve(segments.size());
  std::size_t position = 0;
  while (position < segments.size()) {
    // A subpath that follows a closepath without its own moveto has no vertex there.
    const bool has_start = segments[position].kind == PathSegment::Kind::Move;
    if (has_start) {
      vertices.push_back({segments[position].end, {1.0, 0.0}});
      ++position;
    }
    const auto first = position;
    while (position < segments.size() && segments[position].kind != PathSegment::Kind::Move) {
      ++position;
      if (segments[position - 1].kind == PathSegment::Kind::Close) {
        break;
      }
    }
    const auto count = position - first;
    if (count == 0) {
      continue;
    }
    const auto unit = [](const Vec2& vector) -> std::optional<Vec2> {
      if (is_zero(vector)) {
        return std::nullopt;
      }
      const double length = std::hypot(vector[0], vector[1]);
      return Vec2{vector[0] / length, vector[1] / length};
    };
    std::vector<std::optional<Vec2>> starts(count);
    std::vector<std::optional<Vec2>> ends(count);
    std::optional<Vec2> previous_end;
    for (std::size_t i = 0; i < count; ++i) {
      starts[i] = unit(segments[first + i].start_tangent);
      ends[i] = unit(segments[first + i].end_tangent);
      if (ends[i].has_value()) {
        previous_end = ends[i];
      } else {
        starts[i] = previous_end;
      }
    }
    std::optional<Vec2> next_start;
    for (std::size_t i = count; i-- > 0;) {
      if (!is_zero(segments[first + i].start_tangent)) {
        next_start = starts[i];
        continue;
      }
      ends[i] = next_start.has_value() ? next_start : starts[i];
      if (!starts[i].has_value()) {
        starts[i] = ends[i];
      }
    }
    const auto direction = [](const std::optional<Vec2>& value) { return value.value_or(Vec2{1.0, 0.0}); };
    const bool closed = segments[position - 1].kind == PathSegment::Kind::Close;
    const auto joined = bisect_directions(direction(ends[count - 1]), direction(starts[0]));
    if (has_start) {
      vertices.back().direction = closed ? joined : direction(starts[0]);
    }
    for (std::size_t i = 0; i < count; ++i) {
      const auto facing = i + 1 < count ? bisect_directions(direction(ends[i]), direction(starts[i + 1]))
                          : closed      ? joined
                                        : direction(ends[i]);
      vertices.push_back({segments[first + i].end, facing});
    }
  }
  return vertices;
}

PathAnchor corner_anchor(double x, double y) {
  return PathAnchor{x, y, x, y, x, y, false};
}

void append_line(PathSubpath& subpath, double x, double y) {
  if (subpath.anchors.empty()) {
    return;
  }
  subpath.anchors.push_back(corner_anchor(x, y));
}

void append_cubic(PathSubpath& subpath, double x1, double y1, double x2, double y2, double x, double y) {
  if (subpath.anchors.empty()) {
    return;
  }
  subpath.anchors.back().out_x = x1;
  subpath.anchors.back().out_y = y1;
  auto next = corner_anchor(x, y);
  next.in_x = x2;
  next.in_y = y2;
  subpath.anchors.push_back(next);
}

// Endpoint-parametrized elliptical arc -> center form -> <= 90-degree cubic
// segments (the standard construction; the kappa-style alpha factor comes
// from the tangent quarter-angle formula).
void append_arc(PathSubpath& subpath, double rx, double ry, double rotation_degrees, bool large_arc, bool sweep,
                double x2, double y2) {
  if (subpath.anchors.empty()) {
    return;
  }
  const double x1 = subpath.anchors.back().anchor_x;
  const double y1 = subpath.anchors.back().anchor_y;
  rx = std::abs(rx);
  ry = std::abs(ry);
  if (rx < kEpsilon || ry < kEpsilon || (std::abs(x2 - x1) < kEpsilon && std::abs(y2 - y1) < kEpsilon)) {
    append_line(subpath, x2, y2);
    return;
  }
  const double phi = rotation_degrees * std::numbers::pi / 180.0;
  const double cos_phi = std::cos(phi);
  const double sin_phi = std::sin(phi);
  const double dx = (x1 - x2) / 2.0;
  const double dy = (y1 - y2) / 2.0;
  const double xp = cos_phi * dx + sin_phi * dy;
  const double yp = -sin_phi * dx + cos_phi * dy;
  const double lambda = xp * xp / (rx * rx) + yp * yp / (ry * ry);
  if (lambda > 1.0) {
    const double grow = std::sqrt(lambda);
    rx *= grow;
    ry *= grow;
  }
  const double numerator = std::max(0.0, rx * rx * ry * ry - rx * rx * yp * yp - ry * ry * xp * xp);
  const double denominator = rx * rx * yp * yp + ry * ry * xp * xp;
  const double coefficient =
      (large_arc == sweep ? -1.0 : 1.0) * std::sqrt(denominator > 0.0 ? numerator / denominator : 0.0);
  const double cxp = coefficient * (rx * yp / ry);
  const double cyp = coefficient * (-ry * xp / rx);
  const double cx = cos_phi * cxp - sin_phi * cyp + (x1 + x2) / 2.0;
  const double cy = sin_phi * cxp + cos_phi * cyp + (y1 + y2) / 2.0;
  const auto angle_between = [](double ux, double uy, double vx, double vy) {
    return std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
  };
  const double theta1 = angle_between(1.0, 0.0, (xp - cxp) / rx, (yp - cyp) / ry);
  double delta = angle_between((xp - cxp) / rx, (yp - cyp) / ry, (-xp - cxp) / rx, (-yp - cyp) / ry);
  if (!sweep && delta > 0.0) {
    delta -= 2.0 * std::numbers::pi;
  }
  if (sweep && delta < 0.0) {
    delta += 2.0 * std::numbers::pi;
  }
  const int segments = std::max(1, static_cast<int>(std::ceil(std::abs(delta) / (std::numbers::pi / 2.0))));
  const double step = delta / segments;
  const auto mapped = [&](double u, double v) {
    return std::array<double, 2>{cx + cos_phi * rx * u - sin_phi * ry * v, cy + sin_phi * rx * u + cos_phi * ry * v};
  };
  for (int i = 0; i < segments; ++i) {
    const double t1 = theta1 + i * step;
    const double t2 = t1 + step;
    const double alpha = 4.0 / 3.0 * std::tan((t2 - t1) / 4.0);
    const double c1 = std::cos(t1);
    const double s1 = std::sin(t1);
    const double c2 = std::cos(t2);
    const double s2 = std::sin(t2);
    const auto control1 = mapped(c1 - alpha * s1, s1 + alpha * c1);
    const auto control2 = mapped(c2 + alpha * s2, s2 - alpha * c2);
    const auto endpoint = mapped(c2, s2);
    append_cubic(subpath, control1[0], control1[1], control2[0], control2[1], endpoint[0], endpoint[1]);
  }
}

struct PathScanner {
  std::string_view text;
  std::size_t position{0};

  void skip_separators() noexcept {
    while (position < text.size() && (is_ascii_space(text[position]) || text[position] == ',')) {
      ++position;
    }
  }
  [[nodiscard]] bool has_number() noexcept {
    skip_separators();
    if (position >= text.size()) {
      return false;
    }
    const char c = text[position];
    return c == '+' || c == '-' || c == '.' || (c >= '0' && c <= '9');
  }
  bool number(double& value) {
    skip_separators();
    if (position >= text.size()) {
      return false;
    }
    std::size_t consumed = 0;
    if (!detail::parse_double_prefix(text.substr(position), consumed, value)) {
      return false;
    }
    position += consumed;
    return true;
  }
  // Arc flags may run together without separators ("a1 1 0 011 0" is legal).
  bool flag(bool& value) noexcept {
    skip_separators();
    if (position >= text.size()) {
      return false;
    }
    const char c = text[position];
    if (c != '0' && c != '1') {
      return false;
    }
    value = c == '1';
    ++position;
    return true;
  }
};

// Full d= grammar: M/L/H/V/C/S/Q/T/A/Z with relative forms and implicit
// command repeats. Quadratics elevate to cubics; arcs convert above. Each
// subpath gets its own shape_group in document order (the caller regroups per
// the fill rule). `segments` receives the commands as written, for the markers.
VectorPath parse_path_data(std::string_view data, std::vector<PathSegment>* segments = nullptr) {
  PathScanner scan{data};
  VectorPath result;
  PathSubpath current;
  double x = 0.0;
  double y = 0.0;
  double start_x = 0.0;
  double start_y = 0.0;
  double last_cx = 0.0;
  double last_cy = 0.0;
  double last_qx = 0.0;
  double last_qy = 0.0;
  char command = 0;
  char previous = 0;
  std::int32_t group = 0;
  const auto record_line = [&](PathSegment::Kind kind, double to_x, double to_y) {
    if (segments != nullptr) {
      segments->push_back(line_segment(kind, {x, y}, {to_x, to_y}));
    }
  };
  const auto record_cubic = [&](double x1, double y1, double x2, double y2, double to_x, double to_y) {
    if (segments != nullptr) {
      segments->push_back(cubic_segment({x, y}, {x1, y1}, {x2, y2}, {to_x, to_y}));
    }
  };
  const auto finish_subpath = [&] {
    if (!current.anchors.empty()) {
      current.shape_group = group++;
      result.subpaths.push_back(std::move(current));
      current = PathSubpath{};
      current.closed = false;
    }
  };
  while (true) {
    scan.skip_separators();
    if (scan.position >= data.size()) {
      break;
    }
    const char c = data[scan.position];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
      command = c;
      ++scan.position;
    } else if (command == 0) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "SVG path data must begin with a command letter"));
    }
    const bool relative = command >= 'a' && command <= 'z';
    const char upper = relative ? static_cast<char>(command - 'a' + 'A') : command;
    if (upper == 'Z') {
      if (!current.anchors.empty()) {
        current.closed = true;
        finish_subpath();
      }
      record_line(PathSegment::Kind::Close, start_x, start_y);
      x = start_x;
      y = start_y;
      previous = 'Z';
      command = 0;
      continue;
    }
    if (!scan.has_number()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "SVG path command is missing its coordinates"));
    }
    bool first_iteration = true;
    while (scan.has_number()) {
      double a = 0.0;
      double b = 0.0;
      double c2 = 0.0;
      double d = 0.0;
      double e = 0.0;
      double f = 0.0;
      switch (upper) {
        case 'M':
          if (!scan.number(a) || !scan.number(b)) {
            throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid SVG move command"));
          }
          if (relative) {
            a += x;
            b += y;
          }
          if (first_iteration) {
            finish_subpath();
            current.closed = false;
            current.anchors.push_back(corner_anchor(a, b));
            start_x = a;
            start_y = b;
            record_line(PathSegment::Kind::Move, a, b);
          } else {
            record_line(PathSegment::Kind::Draw, a, b);
            append_line(current, a, b);  // implicit repeats of M are line-tos
          }
          x = a;
          y = b;
          break;
        case 'L':
          if (!scan.number(a) || !scan.number(b)) {
            throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid SVG line command"));
          }
          if (relative) {
            a += x;
            b += y;
          }
          record_line(PathSegment::Kind::Draw, a, b);
          append_line(current, a, b);
          x = a;
          y = b;
          break;
        case 'H':
          if (!scan.number(a)) {
            throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid SVG horizontal-line command"));
          }
          if (relative) {
            a += x;
          }
          record_line(PathSegment::Kind::Draw, a, y);
          append_line(current, a, y);
          x = a;
          break;
        case 'V':
          if (!scan.number(a)) {
            throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid SVG vertical-line command"));
          }
          if (relative) {
            a += y;
          }
          record_line(PathSegment::Kind::Draw, x, a);
          append_line(current, x, a);
          y = a;
          break;
        case 'C':
          if (!scan.number(a) || !scan.number(b) || !scan.number(c2) || !scan.number(d) || !scan.number(e) ||
              !scan.number(f)) {
            throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid SVG cubic-curve command"));
          }
          if (relative) {
            a += x;
            b += y;
            c2 += x;
            d += y;
            e += x;
            f += y;
          }
          record_cubic(a, b, c2, d, e, f);
          append_cubic(current, a, b, c2, d, e, f);
          last_cx = c2;
          last_cy = d;
          x = e;
          y = f;
          break;
        case 'S':
          if (!scan.number(c2) || !scan.number(d) || !scan.number(e) || !scan.number(f)) {
            throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid SVG smooth-cubic command"));
          }
          if (relative) {
            c2 += x;
            d += y;
            e += x;
            f += y;
          }
          if (previous != 'C' && previous != 'S') {
            last_cx = x;
            last_cy = y;
          }
          a = 2.0 * x - last_cx;
          b = 2.0 * y - last_cy;
          record_cubic(a, b, c2, d, e, f);
          append_cubic(current, a, b, c2, d, e, f);
          last_cx = c2;
          last_cy = d;
          x = e;
          y = f;
          break;
        case 'Q':
          if (!scan.number(a) || !scan.number(b) || !scan.number(c2) || !scan.number(d)) {
            throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid SVG quadratic-curve command"));
          }
          if (relative) {
            a += x;
            b += y;
            c2 += x;
            d += y;
          }
          record_cubic(a, b, a, b, c2, d);  // a quadratic's one control point gives both tangents
          append_cubic(current, x + 2.0 * (a - x) / 3.0, y + 2.0 * (b - y) / 3.0, c2 + 2.0 * (a - c2) / 3.0,
                       d + 2.0 * (b - d) / 3.0, c2, d);
          last_qx = a;
          last_qy = b;
          x = c2;
          y = d;
          break;
        case 'T':
          if (!scan.number(c2) || !scan.number(d)) {
            throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid SVG smooth-quadratic command"));
          }
          if (relative) {
            c2 += x;
            d += y;
          }
          if (previous != 'Q' && previous != 'T') {
            last_qx = x;
            last_qy = y;
          }
          a = 2.0 * x - last_qx;
          b = 2.0 * y - last_qy;
          record_cubic(a, b, a, b, c2, d);  // a quadratic's one control point gives both tangents
          append_cubic(current, x + 2.0 * (a - x) / 3.0, y + 2.0 * (b - y) / 3.0, c2 + 2.0 * (a - c2) / 3.0,
                       d + 2.0 * (b - d) / 3.0, c2, d);
          last_qx = a;
          last_qy = b;
          x = c2;
          y = d;
          break;
        case 'A': {
          double rotation = 0.0;
          bool large = false;
          bool sweep = false;
          if (!scan.number(a) || !scan.number(b) || !scan.number(rotation) || !scan.flag(large) ||
              !scan.flag(sweep) || !scan.number(c2) || !scan.number(d)) {
            throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Invalid SVG arc command"));
          }
          if (relative) {
            c2 += x;
            d += y;
          }
          if (segments != nullptr) {
            // One vertex for the whole arc, with the tangents of its first and last cubic.
            PathSubpath arc;
            arc.anchors.push_back(corner_anchor(x, y));
            append_arc(arc, a, b, rotation, large, sweep, c2, d);
            const auto& leaving = arc.anchors.front();
            const auto& arriving = arc.anchors.back();
            auto segment = cubic_segment({x, y}, {leaving.out_x, leaving.out_y}, {arriving.in_x, arriving.in_y},
                                         {c2, d});
            segments->push_back(segment);
          }
          append_arc(current, a, b, rotation, large, sweep, c2, d);
          x = c2;
          y = d;
          break;
        }
        default:
          throw std::runtime_error(std::string("Unsupported SVG path command '") + upper + "'");
      }
      previous = upper;
      first_iteration = false;
      scan.skip_separators();
      if (scan.position < data.size()) {
        const char next = data[scan.position];
        if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z')) {
          break;
        }
      }
    }
  }
  finish_subpath();
  return result;
}

VectorPath polygon_path(std::string_view points, bool closed) {
  const auto values = number_list(points);
  VectorPath path;
  if (values.size() < 4) {
    return path;
  }
  PathSubpath subpath;
  subpath.closed = closed;
  for (std::size_t i = 0; i + 1 < values.size(); i += 2) {
    subpath.anchors.push_back(corner_anchor(values[i], values[i + 1]));
  }
  path.subpaths.push_back(std::move(subpath));
  return path;
}

// --- nonzero winding decomposition ------------------------------------------
//
// The algorithm moved to formats/vector_fill_rule.hpp when the PDF reader needed
// the same decomposition for its `f` and `B` operators; the rules and the one
// approximated case are documented there.
using patchy::formats::decompose_nonzero;
using patchy::formats::polyline_contains;
using patchy::formats::polyline_signed_area;
using patchy::formats::subpath_polyline;

void transform_path(VectorPath& path, const Affine& matrix) {
  transform_vector_path(path, {matrix.a, matrix.b, matrix.c, matrix.d, matrix.e, matrix.f});
}

// An embedded base64 PNG or JPEG (the data: URI of an <image>) decoded to RGBA8
// through the vendored stb_image. Only pattern tiles decode here, because their
// pixels are needed while the shape layers are built; a placed <image> still waits
// for the UI pass.
std::optional<PixelBuffer> decode_data_uri_image(std::string_view href) {
  const auto comma = href.find(',');
  if (comma == std::string_view::npos) {
    return std::nullopt;
  }
  const auto header = lower_ascii(href.substr(0, comma));
  if (!header.starts_with("data:image/") || header.find(";base64") == std::string::npos) {
    return std::nullopt;
  }
  std::vector<std::uint8_t> bytes;
  bytes.reserve((href.size() - comma) / 4U * 3U);
  std::uint32_t accumulator = 0;
  int bits = 0;
  for (const char c : href.substr(comma + 1)) {
    std::uint32_t value = 0;
    if (c >= 'A' && c <= 'Z') {
      value = static_cast<std::uint32_t>(c - 'A');
    } else if (c >= 'a' && c <= 'z') {
      value = static_cast<std::uint32_t>(c - 'a') + 26U;
    } else if (c >= '0' && c <= '9') {
      value = static_cast<std::uint32_t>(c - '0') + 52U;
    } else if (c == '+' || c == '-') {
      value = 62U;
    } else if (c == '/' || c == '_') {
      value = 63U;
    } else if (c == '=') {
      break;
    } else if (is_ascii_space(c)) {
      continue;
    } else {
      return std::nullopt;
    }
    accumulator = (accumulator << 6) | value;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      bytes.push_back(static_cast<std::uint8_t>((accumulator >> bits) & 0xFFU));
    }
  }
  if (bytes.empty() || bytes.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return std::nullopt;
  }
  int width = 0;
  int height = 0;
  int components = 0;
  if (stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &components) == 0 ||
      width <= 0 || height <= 0 || width > kMaximumPatternTileSize || height > kMaximumPatternTileSize) {
    return std::nullopt;
  }
  stbi_uc* decoded =
      stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &components, 4);
  if (decoded == nullptr) {
    return std::nullopt;
  }
  PixelBuffer pixels(width, height, PixelFormat::rgba8());
  const auto row_bytes = static_cast<std::size_t>(width) * 4U;
  for (std::int32_t y = 0; y < height; ++y) {
    std::memcpy(pixels.row(y).data(), decoded + static_cast<std::size_t>(y) * row_bytes, row_bytes);
  }
  stbi_image_free(decoded);
  return pixels;
}

// --- the importer -----------------------------------------------------------

// A resolved paint: the fill plus the paint's own alpha (solid-color alpha
// folds into the element's opacity; gradients and patterns carry alpha in
// their stops/tiles).
struct PaintResolution {
  VectorFill fill;
  double alpha{1.0};
};

// What a paint server needs from the element it paints: the whole user space ->
// document transform (viewBox mapping, ancestor groups, the element's own), and the
// element's bounding box in its own user space, which objectBoundingBox units
// resolve against.
struct PaintSpace {
  Affine transform{};
  std::optional<VectorPathBounds> local_bounds{};
  // The paint belongs to another element than the one it fills (context-fill,
  // context-stroke): its gradient is placed on the canvas, not on the filled layer.
  bool from_context{false};
};

// The element whose fill and stroke context-fill and context-stroke stand for: the one
// that references the marker being drawn, or a <use> inside that marker's content. Its
// own context paints resolve one level further out.
struct PaintContext {
  const Style& style;
  PaintSpace space{};
  const PaintContext* outer{};
  bool has_own_box{true};  // false for <use>, whose bounding box is not known
};

struct Importer {
  const XmlNode& root;
  std::vector<std::string>* notices{};
  std::vector<CssRule> css{};
  std::unordered_map<std::string, const XmlNode*> ids{};
  Document document{1, 1, PixelFormat::rgba8()};
  // import_shape leaves the stroke half of a split shape here; import_children
  // places it right above the fill half.
  std::optional<Layer> split_stroke_layer_{};
  Rect canvas{};
  // The outermost viewport in user units (the viewBox size, else the canvas): what a
  // percentage resolves against in userSpaceOnUse paint-server coordinates.
  double user_viewport_width{300.0};
  double user_viewport_height{150.0};
  std::size_t drawables{0};
  std::map<std::string, int, std::less<>> name_counters{};
  std::set<std::string> use_stack{};
  // Total <use> instantiations so far: the depth cap and the ancestor-cycle check leave
  // sibling references free to double at every level (a billion-laughs tree of nothing
  // but <g> and <use> never reaches the drawable cap), so the count is bounded too.
  std::size_t use_expansions{0};
  // Pattern tiles rasterized so far, keyed by what decides their pixels (the content
  // node, the tile size, the content transform, the mirror): elements that paint with
  // one pattern at one size share a PatternStore tile instead of adopting a copy each.
  using PatternTileKey = std::tuple<std::uintptr_t, std::int32_t, std::int32_t, std::array<double, 6>, bool>;
  std::map<PatternTileKey, std::string> pattern_tiles{};
  // Set while a pattern's content is being painted into its tile: a pattern reached
  // from there is nested (or the pattern painting itself, which would never end).
  bool painting_pattern_tile{false};
  const PaintContext* paint_context{};

  // Markers: how many are being drawn around the current element, which ones, what
  // they have used of their budget, and whether that budget is spent.
  int marker_depth{0};
  std::set<const XmlNode*> marker_stack{};
  std::size_t marker_layers{0};
  std::size_t marker_cost{0};
  bool markers_exhausted{false};
  // Marker content inherits from the <marker>'s own ancestors, so each one's parent
  // chain is kept (only those nodes are in the map) with the styles resolved along it.
  std::unordered_map<const XmlNode*, const XmlNode*> definition_parents{};
  std::unordered_map<const XmlNode*, Style> definition_styles{};
  std::vector<const XmlNode*> index_path{};

  void notice(std::string text) {
    if (notices != nullptr && std::find(notices->begin(), notices->end(), text) == notices->end()) {
      notices->push_back(std::move(text));
    }
  }

  void index_ids(const XmlNode& node) {
    if (const auto* id = node.attribute("id"); id != nullptr && !id->empty()) {
      ids.emplace(*id, &node);  // first declaration wins, like browsers
    }
    if (node.name == "marker") {
      const XmlNode* linked = &node;
      for (auto parent = index_path.rbegin(); parent != index_path.rend(); ++parent) {
        if (!definition_parents.emplace(linked, *parent).second) {
          break;  // the rest of the chain is already there
        }
        linked = *parent;
      }
    }
    index_path.push_back(&node);
    for (const auto& child : node.children) {
      if (!child.is_text()) {
        index_ids(child);
      }
    }
    index_path.pop_back();
  }

  const XmlNode* find_reference(std::string_view value) const {
    // "url(#id)" and plain "#id" forms.
    auto hash = value.find('#');
    if (hash == std::string_view::npos) {
      return nullptr;
    }
    auto id = value.substr(hash + 1);
    if (const auto close = id.find(')'); close != std::string_view::npos) {
      id = id.substr(0, close);
    }
    const auto found = ids.find(std::string(trimmed(id)));
    return found == ids.end() ? nullptr : found->second;
  }

  // Photoshop-style naming: the element id (then <title>) when present, else
  // per-kind counters ("Rectangle 1", "Ellipse 1", ...).
  std::string name_for(const XmlNode& node, const std::string& type) {
    if (const auto* id = node.attribute("id"); id != nullptr && !trimmed(*id).empty()) {
      return std::string(trimmed(*id));
    }
    for (const auto& child : node.children) {
      if (child.name == "title") {
        if (const auto title = trimmed(child.all_text()); !title.empty()) {
          return std::string(title);
        }
      }
    }
    return type + " " + std::to_string(++name_counters[type]);
  }

  // Every imported layer takes its id here, which is what counts marker content.
  LayerId next_layer_id() {
    if (marker_depth > 0 && ++marker_layers > kMaximumMarkerLayers) {
      markers_exhausted = true;
    }
    return document.allocate_layer_id();
  }

  // Charges marker content to the marker budget before it is read or copied: one
  // element, or the whole subtree. False once the budget is spent.
  bool charge_marker_content(const XmlNode& node, bool subtree) {
    std::size_t bytes = node.text.size();
    for (const auto& [name, value] : node.attributes) {
      bytes += name.size() + value.size();
    }
    marker_cost += 1 + bytes / kMarkerCostBytes;
    if (marker_cost > kMaximumMarkerCost) {
      markers_exhausted = true;
    }
    if (subtree) {
      for (const auto& child : node.children) {
        if (markers_exhausted) {
          break;
        }
        charge_marker_content(child, true);
      }
    }
    return !markers_exhausted;
  }

  void count_drawable() {
    if (marker_depth > 0) {
      return;  // marker content has its own limits
    }
    if (++drawables > kMaximumDrawables) {
      throw std::runtime_error("SVG has more than " + std::to_string(kMaximumDrawables) +
                               " drawable elements; imported as flattened raster instead");
    }
  }

  // --- gradients ---

  VectorFill gradient_fill(const XmlNode& original, const VectorPath& path, const PaintSpace& space) {
    // href template inheritance: attributes and stops come from the nearest
    // node in the chain that defines them (the Illustrator/Inkscape pattern).
    std::vector<const XmlNode*> chain;
    std::set<std::string> seen;
    const XmlNode* node = &original;
    while (node != nullptr) {
      chain.push_back(node);
      const auto* href = node->attribute("href");
      if (href == nullptr || href->empty() || href->front() != '#' || !seen.insert(*href).second) {
        break;
      }
      const auto found = ids.find(href->substr(1));
      node = found == ids.end() ? nullptr : found->second;
    }
    const auto attribute = [&](std::string_view name, std::string fallback) {
      for (const auto* item : chain) {
        if (const auto* value = item->attribute(name)) {
          return *value;
        }
      }
      return fallback;
    };
    std::vector<const XmlNode*> stops;
    for (const auto* item : chain) {
      for (const auto& child : item->children) {
        if (child.name == "stop") {
          stops.push_back(&child);
        }
      }
      if (!stops.empty()) {
        break;
      }
    }

    VectorFill fill;
    fill.kind = VectorFillKind::Gradient;
    auto& gradient = fill.gradient;
    gradient.name = attribute("id", "SVG Gradient");
    gradient.form = GradientDefinitionForm::Solid;
    // Straight interpolation between stops in sRGB, SVG's default (color-interpolation:
    // sRGB): Classic with smoothness 0, the catmull-rom ease off. Not the Linear method,
    // which blends in linear light and is too bright between two saturated stops.
    gradient.smoothness = 0;
    gradient.interpolation = GradientInterpolationMethod::Classic;
    gradient.type = original.name == "radialGradient" ? LayerStyleGradientType::Radial : LayerStyleGradientType::Linear;

    for (const auto* stop : stops) {
      auto inline_values = std::map<std::string, std::string, std::less<>>{};
      if (const auto* style_attribute = stop->attribute("style")) {
        inline_values = parse_declarations(*style_attribute);
      }
      std::string color_text = "black";
      if (const auto* value = stop->attribute("stop-color")) {
        color_text = *value;
      }
      if (const auto found = inline_values.find("stop-color"); found != inline_values.end()) {
        color_text = found->second;
      }
      double stop_opacity = 1.0;
      if (const auto* value = stop->attribute("stop-opacity")) {
        stop_opacity = number_or(*value, 1.0);
      }
      if (const auto found = inline_values.find("stop-opacity"); found != inline_values.end()) {
        stop_opacity = number_or(found->second, stop_opacity);
      }
      std::string offset_text = "0";
      if (const auto* value = stop->attribute("offset")) {
        offset_text = *value;
      }
      const bool percent = offset_text.ends_with('%');
      if (percent) {
        offset_text.pop_back();
      }
      const double offset = std::clamp(number_or(offset_text, 0.0) / (percent ? 100.0 : 1.0), 0.0, 1.0);
      const auto color = parse_color(color_text).value_or(std::array<double, 4>{0.0, 0.0, 0.0, 1.0});
      gradient.color_stops.push_back({static_cast<float>(offset), to_rgb(color), 0.5F});
      gradient.alpha_stops.push_back(
          {static_cast<float>(offset), static_cast<float>(std::clamp(stop_opacity * color[3], 0.0, 1.0)), 0.5F});
    }
    if (gradient.color_stops.empty()) {
      gradient.color_stops = {GradientColorStop{0.0F, {0, 0, 0}, 0.5F}, GradientColorStop{1.0F, {255, 255, 255}, 0.5F}};
      gradient.alpha_stops = {GradientAlphaStop{0.0F, 1.0F, 0.5F}, GradientAlphaStop{1.0F, 1.0F, 0.5F}};
    }
    const auto by_location = [](const auto& a, const auto& b) { return a.location < b.location; };
    std::stable_sort(gradient.color_stops.begin(), gradient.color_stops.end(), by_location);
    std::stable_sort(gradient.alpha_stops.begin(), gradient.alpha_stops.end(), by_location);

    // Geometry: map the SVG gradient vector onto Patchy's calibrated model
    // (span = center chord of the aligned bounds; docs/vector-psd-encodings.md
    // "GdFl gradient fill geometry"). The attributes are read in GRADIENT space and
    // carried to the document by one matrix, the way the spec composes it:
    //   userSpaceOnUse:     element transform x gradientTransform
    //   objectBoundingBox:  element transform x (unit square -> the element's
    //                       own bounding box) x gradientTransform
    // The element transform is the whole chain (viewBox mapping, ancestor
    // groups, the element's own transform): the shape's path went through it,
    // so the gradient has to as well. Skipping it left userSpaceOnUse ramps in
    // raw user units, which misplaced them under any viewBox scale or group
    // translate (September 2026).
    const auto bounds = path.bounds();
    const bool user_space = lower_ascii(attribute("gradientUnits", "objectBoundingBox")) == "userspaceonuse";
    gradient.align_with_layer = !user_space && !space.from_context;
    const double bounds_left = bounds.has_value() ? bounds->left : canvas.x;
    const double bounds_top = bounds.has_value() ? bounds->top : canvas.y;
    const double bounds_width = bounds.has_value() ? std::max(1.0, bounds->right - bounds->left) : canvas.width;
    const double bounds_height = bounds.has_value() ? std::max(1.0, bounds->bottom - bounds->top) : canvas.height;
    const bool on_canvas = !gradient.align_with_layer;
    const double ref_x = on_canvas ? canvas.x : bounds_left;
    const double ref_y = on_canvas ? canvas.y : bounds_top;
    const double ref_w = std::max(1.0, on_canvas ? static_cast<double>(canvas.width) : bounds_width);
    const double ref_h = std::max(1.0, on_canvas ? static_cast<double>(canvas.height) : bounds_height);
    Affine to_document = space.transform;
    if (!user_space) {
      if (space.local_bounds.has_value()) {
        const double local_width = space.local_bounds->right - space.local_bounds->left;
        const double local_height = space.local_bounds->bottom - space.local_bounds->top;
        to_document = detail::multiply(space.transform,
                                       Affine{local_width > 0.0 ? local_width : 1.0, 0.0, 0.0,
                                              local_height > 0.0 ? local_height : 1.0, space.local_bounds->left,
                                              space.local_bounds->top});
      } else {
        // No element box to resolve against: the document-space bounds stand in.
        to_document = Affine{bounds_width, 0.0, 0.0, bounds_height, bounds_left, bounds_top};
      }
    }
    to_document = detail::multiply(to_document, parse_transform(attribute("gradientTransform", "")));
    // A number is a user unit or a fraction of the bounding box; a percentage
    // is a share of the viewport (user space) or of the box (where 100% = 1).
    const auto coordinate = [&](std::string_view name, double viewport_size, double fallback_percent) {
      std::string text = attribute(name, "");
      double value = fallback_percent;
      bool percent = true;
      if (!text.empty()) {
        percent = text.ends_with('%');
        if (percent) {
          text.pop_back();
        }
        value = number_or(text, percent ? fallback_percent : 0.0);
      }
      if (!percent) {
        return value;
      }
      return value / 100.0 * (user_space ? viewport_size : 1.0);
    };
    if (gradient.type == LayerStyleGradientType::Linear) {
      const double x1 = coordinate("x1", user_viewport_width, 0.0);
      const double y1 = coordinate("y1", user_viewport_height, 0.0);
      const double x2 = coordinate("x2", user_viewport_width, 100.0);
      const double y2 = coordinate("y2", user_viewport_height, 0.0);
      const auto p1 = detail::map_point(to_document, x1, y1);
      auto p2 = detail::map_point(to_document, x2, y2);
      // Color is constant along the lines perpendicular to the vector IN
      // GRADIENT SPACE. A non-uniform matrix (a diagonal ramp on a non-square
      // bounding box, a skewed gradientTransform) tilts those lines, and the
      // model's ramp always runs perpendicular to its own stripes: keep the
      // mapped stripes and measure the ramp across them.
      const double stripe_x = to_document.a * -(y2 - y1) + to_document.c * (x2 - x1);
      const double stripe_y = to_document.b * -(y2 - y1) + to_document.d * (x2 - x1);
      if (const double stripe_length = std::hypot(stripe_x, stripe_y); stripe_length > 1e-12) {
        const double normal_x = stripe_y / stripe_length;
        const double normal_y = -stripe_x / stripe_length;
        const double across = (p2[0] - p1[0]) * normal_x + (p2[1] - p1[1]) * normal_y;
        p2 = {p1[0] + normal_x * across, p1[1] + normal_y * across};
      }
      // The geometry math moved to formats/gradient_placement.hpp when the PDF
      // reader needed the identical mapping for axial shadings.
      formats::place_linear_gradient(gradient, {ref_x, ref_y, ref_w, ref_h}, p1[0], p1[1], p2[0], p2[1]);
    } else {
      const double cx = coordinate("cx", user_viewport_width, 50.0);
      const double cy = coordinate("cy", user_viewport_height, 50.0);
      // A percentage radius in user space is a share of the normalized diagonal.
      const double r = coordinate(
          "r", std::hypot(user_viewport_width, user_viewport_height) / std::numbers::sqrt2, 50.0);
      const auto center = detail::map_point(to_document, cx, cy);
      // The model's radial is a circle: a matrix that scales the axes
      // differently (a non-square bounding box) keeps the larger radius.
      const double radius = std::max(std::hypot(to_document.a * r, to_document.b * r),
                                     std::hypot(to_document.c * r, to_document.d * r));
      formats::place_radial_gradient(gradient, {ref_x, ref_y, ref_w, ref_h}, center[0], center[1], radius);
      if (attribute("fx", "") != "" || attribute("fy", "") != "") {
        notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG radial-gradient focal points are not supported; the center was used"));
      }
    }
    const auto spread = lower_ascii(attribute("spreadMethod", "pad"));
    if (spread == "reflect" && gradient.type == LayerStyleGradientType::Linear) {
      // Patchy's Reflected style mirrors across the center at twice the ramp,
      // so the SVG vector maps to half of the Reflected span.
      gradient.type = LayerStyleGradientType::Reflected;
      gradient.scale = std::min(10.0F, gradient.scale * 2.0F);
    } else if (spread != "pad" && !spread.empty()) {
      notice("SVG gradient spreadMethod '" + spread + "' was approximated");
    }
    return fill;
  }

  // --- patterns ---

  // The tile of a shape-only pattern: the children painted with their own solid or
  // gradient fills through the shared shape rasterizer. `content_transform` maps the
  // pattern's content units to tile pixels.
  std::optional<PixelBuffer> rasterize_pattern_tile(const XmlNode& content, std::int32_t tile_w, std::int32_t tile_h,
                                                    const Affine& content_transform) {
    PixelBuffer tile(tile_w, tile_h, PixelFormat::rgba8());
    tile.clear(0);
    const Rect tile_rect{0, 0, tile_w, tile_h};
    for (const auto& child : content.children) {
      if (child.is_text() || child.name == "title" || child.name == "desc") {
        continue;
      }
      auto parsed = element_geometry(child);
      if (!parsed.has_value()) {
        notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG pattern content beyond plain shapes was skipped"));
        return std::nullopt;
      }
      auto style = resolve_style(child, Style{}, css);
      notice_skipped_markers(child, style);
      auto child_transform = content_transform;
      if (const auto* transform_text = child.attribute("transform")) {
        child_transform = detail::multiply(content_transform, parse_transform(*transform_text));
      }
      const PaintSpace paint_space{child_transform, parsed->path.bounds()};
      transform_path(parsed->path, child_transform);
      painting_pattern_tile = true;
      const auto* outside_context = std::exchange(paint_context, nullptr);  // a tile is shared between contexts
      const auto paint = resolve_paint(style.fill, style, parsed->path, paint_space);
      paint_context = outside_context;
      painting_pattern_tile = false;
      VectorShapeContent content_shape;
      content_shape.path = std::move(parsed->path);
      for (auto& subpath : content_shape.path.subpaths) {
        subpath.shape_group = 0;
        subpath.op = PathCombineOp::Add;
      }
      content_shape.fill = paint.fill;
      const auto rendered = rasterize_vector_shape(content_shape, tile_rect, nullptr, nullptr);
      if (rendered.pixels.empty()) {
        continue;
      }
      const double coverage_scale = std::clamp(style.fill_opacity * paint.alpha, 0.0, 1.0);
      for (std::int32_t y = 0; y < rendered.bounds.height; ++y) {
        for (std::int32_t x = 0; x < rendered.bounds.width; ++x) {
          const auto* source = rendered.pixels.pixel(x, y);
          const double source_alpha = source[3] / 255.0 * coverage_scale;
          if (source_alpha <= 0.0) {
            continue;
          }
          auto* destination = tile.pixel(rendered.bounds.x + x, rendered.bounds.y + y);
          const double destination_alpha = destination[3] / 255.0;
          const double out_alpha = source_alpha + destination_alpha * (1.0 - source_alpha);
          for (int channel = 0; channel < 3; ++channel) {
            const double blended =
                (source[channel] * source_alpha + destination[channel] * destination_alpha * (1.0 - source_alpha)) /
                std::max(out_alpha, 1e-6);
            destination[channel] = static_cast<std::uint8_t>(std::clamp<long>(std::lround(blended), 0, 255));
          }
          destination[3] = static_cast<std::uint8_t>(std::clamp<long>(std::lround(out_alpha * 255.0), 0, 255));
        }
      }
    }
    return tile;
  }

  // The one <image> a pattern holds, when that is all it holds.
  static const XmlNode* sole_image_child(const XmlNode& content) {
    const XmlNode* image = nullptr;
    for (const auto& child : content.children) {
      if (child.is_text() || child.name == "title" || child.name == "desc") {
        continue;
      }
      if (child.name != "image" || image != nullptr) {
        return nullptr;
      }
      image = &child;
    }
    return image;
  }

  // Whether that image covers the pattern's tile exactly, unrotated: its own pixels
  // can then be the tile. `content_to_pattern` maps content units to pattern units
  // measured from the tile's corner.
  static bool image_fills_tile(const XmlNode& image, const Affine& content_to_pattern, double tile_width,
                               double tile_height) {
    auto placement = content_to_pattern;
    if (const auto* transform_text = image.attribute("transform")) {
      placement = detail::multiply(content_to_pattern, parse_transform(*transform_text));
    }
    if (!detail::positive_axis_scale_translate(placement)) {
      return false;
    }
    const auto number = [&](std::string_view name) {
      const auto* value = image.attribute(name);
      return value != nullptr ? number_or(*value, 0.0) : 0.0;
    };
    const auto corner = detail::map_point(placement, number("x"), number("y"));
    constexpr double tolerance = 1e-4;
    return std::abs(corner[0]) <= tolerance * tile_width && std::abs(corner[1]) <= tolerance * tile_height &&
           std::abs(number("width") * placement.a - tile_width) <= tolerance * tile_width &&
           std::abs(number("height") * placement.d - tile_height) <= tolerance * tile_height;
  }

  // <pattern> support. Pattern space is the painted element's user space (with
  // patternTransform on top), so the tile grid reaches the document through the
  // element's whole transform chain, the way its path did. Reading the tile in raw
  // user units instead drew it at half size under a 2x viewBox and left it behind
  // under a group translate (September 2026).
  //
  // The tile is rasterized at DOCUMENT resolution: the matrix's scale along each
  // pattern axis, and a mirror, are baked into the tile's pixels, so a scaled
  // viewBox keeps the pattern sharp and pattern_scale stays 1. The placement model
  // carries only what a tile cannot: the rotation (pattern_angle), a tile whose
  // document size is not a whole number of pixels or passes the tile cap
  // (pattern_scale keeps the period exact), and the anchor (pattern_phase with
  // pattern_linked off: the grid hangs off the document, not the layer). Skew is
  // the one approximation.
  //
  // Content is shapes (rasterized here) or a single embedded image that fills the
  // tile, which is what Patchy's own export writes. Anything richer degrades to
  // gray + notice.
  std::optional<VectorFill> pattern_fill(const XmlNode& original, const PaintSpace& space) {
    if (painting_pattern_tile) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "Nested SVG patterns are not supported"));
      return std::nullopt;
    }
    std::vector<const XmlNode*> chain;
    std::set<std::string> seen;
    const XmlNode* node = &original;
    while (node != nullptr) {
      chain.push_back(node);
      const auto* href = node->attribute("href");
      if (href == nullptr || href->empty() || href->front() != '#' || !seen.insert(*href).second) {
        break;
      }
      const auto found = ids.find(href->substr(1));
      node = found == ids.end() ? nullptr : found->second;
    }
    const auto attribute = [&](std::string_view name, std::string fallback) {
      for (const auto* item : chain) {
        if (const auto* value = item->attribute(name)) {
          return *value;
        }
      }
      return fallback;
    };
    const XmlNode* content = nullptr;
    for (const auto* item : chain) {
      const bool has_elements = std::any_of(item->children.begin(), item->children.end(),
                                            [](const XmlNode& child) { return !child.is_text(); });
      if (has_elements) {
        content = item;
        break;
      }
    }
    if (content == nullptr) {
      return std::nullopt;
    }

    // The tile rectangle in pattern space: user units (a percentage is a share of
    // the viewport) for userSpaceOnUse, fractions of the element's own bounding
    // box, measured from its corner, for objectBoundingBox.
    const bool object_units =
        lower_ascii(trimmed(attribute("patternUnits", "objectBoundingBox"))) != "userspaceonuse";
    const auto view = number_list(attribute("viewBox", ""));
    const bool has_view_box = view.size() == 4 && view[2] > 0.0 && view[3] > 0.0;
    // A viewBox overrides patternContentUnits.
    const bool content_object_units =
        !has_view_box &&
        lower_ascii(trimmed(attribute("patternContentUnits", "userSpaceOnUse"))) == "objectboundingbox";
    const double box_left = space.local_bounds.has_value() ? space.local_bounds->left : 0.0;
    const double box_top = space.local_bounds.has_value() ? space.local_bounds->top : 0.0;
    const double box_width =
        space.local_bounds.has_value() ? space.local_bounds->right - space.local_bounds->left : 0.0;
    const double box_height =
        space.local_bounds.has_value() ? space.local_bounds->bottom - space.local_bounds->top : 0.0;
    if ((object_units || content_object_units) && !(box_width > 0.0 && box_height > 0.0)) {
      return std::nullopt;  // no box to resolve the fractions against
    }
    const auto dimension = [&](std::string_view name, double viewport_size, double box_size) {
      const std::string raw = attribute(name, "0");
      auto text = trimmed(raw);
      const bool percent = text.ends_with('%');
      if (percent) {
        text.remove_suffix(1);
      }
      const double value = number_or(text, 0.0) / (percent ? 100.0 : 1.0);
      if (object_units) {
        return value * box_size;
      }
      return percent ? value * viewport_size : value;
    };
    const double tile_x = (object_units ? box_left : 0.0) + dimension("x", user_viewport_width, box_width);
    const double tile_y = (object_units ? box_top : 0.0) + dimension("y", user_viewport_height, box_height);
    const double tile_width = dimension("width", user_viewport_width, box_width);
    const double tile_height = dimension("height", user_viewport_height, box_height);
    if (!(tile_width > 0.0) || !(tile_height > 0.0)) {
      return std::nullopt;
    }

    // Pattern space -> document, split into what the tile's pixels carry (the
    // scale along each pattern axis and a mirror) and the rotation between them.
    // The second axis is measured across the first, so a skew keeps the tile's area.
    const Affine to_document =
        detail::multiply(space.transform, parse_transform(attribute("patternTransform", "")));
    const double scale_x = std::hypot(to_document.a, to_document.b);
    const double area_scale = detail::determinant(to_document);
    if (!(scale_x > 0.0) || area_scale == 0.0) {
      return std::nullopt;
    }
    const double scale_y = std::abs(area_scale) / scale_x;
    const bool mirrored = area_scale < 0.0;
    const double document_width = tile_width * scale_x;
    const double document_height = tile_height * scale_y;
    if (!std::isfinite(document_width) || !std::isfinite(document_height) || !(document_width > 0.0) ||
        !(document_height > 0.0)) {
      return std::nullopt;
    }
    if (std::abs(to_document.a * to_document.c + to_document.b * to_document.d) > 0.01 * std::abs(area_scale)) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG patternTransform skew was approximated"));
    }

    // Content units -> pattern units measured from the tile's corner.
    Affine content_to_pattern;
    if (has_view_box) {
      content_to_pattern = {tile_width / view[2], 0.0, 0.0, tile_height / view[3], -view[0] * tile_width / view[2],
                            -view[1] * tile_height / view[3]};
    } else if (content_object_units) {
      content_to_pattern = {box_width, 0.0, 0.0, box_height, 0.0, 0.0};
    }

    // The tile's pixel size: an image tile keeps its own resolution, a shape tile
    // takes the size it has in the document.
    const XmlNode* image = sole_image_child(*content);
    std::int32_t tile_w = 0;
    std::int32_t tile_h = 0;
    Affine content_transform;
    if (image != nullptr) {
      if (!image_fills_tile(*image, content_to_pattern, tile_width, tile_height)) {
        notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG pattern content beyond plain shapes was skipped"));
        return std::nullopt;
      }
    } else {
      const double fit = std::min(1.0, kMaximumPatternTileSize / std::max(document_width, document_height));
      const auto pixels = [&](double size) {
        return static_cast<std::int32_t>(std::clamp<long>(std::lround(size * fit), 1L, kMaximumPatternTileSize));
      };
      tile_w = pixels(document_width);
      tile_h = pixels(document_height);
      content_transform =
          detail::multiply(Affine{tile_w / tile_width, 0.0, 0.0, tile_h / tile_height, 0.0, 0.0}, content_to_pattern);
    }

    auto& patterns = document.metadata().patterns;
    const PatternTileKey key{reinterpret_cast<std::uintptr_t>(image != nullptr ? image : content), tile_w, tile_h,
                             {content_transform.a, content_transform.b, content_transform.c, content_transform.d,
                              content_transform.e, content_transform.f},
                             mirrored};
    const PatternResource* resource = nullptr;
    if (const auto found = pattern_tiles.find(key); found != pattern_tiles.end()) {
      resource = patterns.find(found->second);
    }
    std::optional<PixelBuffer> tile;
    if (resource == nullptr) {
      if (image != nullptr) {
        const auto* href = image->attribute("href");
        tile = href != nullptr ? decode_data_uri_image(*href) : std::nullopt;
        if (!tile.has_value()) {
          notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG pattern content beyond plain shapes was skipped"));
        }
      } else {
        tile = rasterize_pattern_tile(*content, tile_w, tile_h, content_transform);
      }
      if (!tile.has_value()) {
        return std::nullopt;
      }
    }
    const double pixel_width = resource != nullptr ? resource->tile.width() : tile->width();
    const double pixel_height = resource != nullptr ? resource->tile.height() : tile->height();
    // Document pixels per tile pixel. Whole-pixel tiles land at exactly 1; the rest
    // is one uniform factor, which is all the placement model has.
    const double residual_x = document_width / pixel_width;
    const double residual_y = document_height / pixel_height;
    if (image != nullptr) {
      // The image has to reach the document undistorted: stretched by the pattern
      // (preserveAspectRatio="none" on a cell of another shape) or by the element's
      // transform, its pixels would need resampling.
      const auto* aspect = image->attribute("preserveAspectRatio");
      const bool stretches = aspect != nullptr && lower_ascii(*aspect).find("none") != std::string::npos;
      const bool cell_matches = std::abs((tile_width / tile_height) / (pixel_width / pixel_height) - 1.0) <= 0.01;
      if ((!stretches && !cell_matches) || std::abs(residual_x / residual_y - 1.0) > 0.01) {
        notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG pattern content beyond plain shapes was skipped"));
        return std::nullopt;
      }
    }
    if (resource == nullptr) {
      if (mirrored) {
        // The mirror flips the pattern's second axis; the tile repeats, so its
        // rows reversed are the same picture seen through the flip.
        for (std::int32_t y = 0; y < tile->height() / 2; ++y) {
          auto upper = tile->row(y);
          auto lower = tile->row(tile->height() - 1 - y);
          std::swap_ranges(upper.begin(), upper.end(), lower.begin());
        }
      }
      PatternResource created;
      created.id = generate_pattern_uuid();
      created.name = attribute("id", "SVG Pattern");
      created.tile = std::move(*tile);
      created.provenance = PatternProvenance::Authored;
      patterns.adopt(created);
      pattern_tiles[key] = created.id;
      resource = patterns.find(created.id);
      if (resource == nullptr) {
        return std::nullopt;
      }
    }

    VectorFill fill;
    fill.kind = VectorFillKind::Pattern;
    fill.pattern_id = resource->id;
    fill.pattern_name = resource->name;
    const bool whole_pixels = std::abs(residual_x - 1.0) < 1e-6 && std::abs(residual_y - 1.0) < 1e-6;
    fill.pattern_scale = whole_pixels ? 1.0 : std::clamp(std::sqrt(residual_x * residual_y), 0.01, 100.0);
    // PatternTileSampler turns the pattern counterclockwise for a positive angle
    // (the Photoshop dial); an SVG rotation is clockwise on the y-down canvas.
    const double rotation = std::atan2(to_document.b, to_document.a);
    fill.pattern_angle_degrees = std::abs(rotation) < 1e-9 ? 0.0 : -rotation * 180.0 / std::numbers::pi;
    fill.pattern_linked = false;  // the grid is anchored in the document, not to the layer
    const auto anchor = detail::map_point(to_document, tile_x, tile_y);
    fill.pattern_phase_x = anchor[0];
    fill.pattern_phase_y = anchor[1];
    return fill;
  }

  // --- paint dispatch ---

  PaintResolution resolve_paint(const std::string& raw_paint, const Style& style, const VectorPath& path,
                                const PaintSpace& space) {
    const auto keyword = lower_ascii(trimmed(raw_paint));
    if (keyword.empty() || keyword == "none") {
      return {VectorFill{.kind = VectorFillKind::None}, 1.0};
    }
    if (paint_context != nullptr && (keyword == "context-fill" || keyword == "context-stroke")) {
      const auto& context = *paint_context;
      const auto& context_paint = keyword == "context-fill" ? context.style.fill : context.style.stroke;
      if (!context.has_own_box && lower_ascii(trimmed(context_paint)).starts_with("url(")) {
        notice(PATCHY_TRANSLATE_NOOP("QObject", "A gradient or pattern that SVG marker content takes from a <use> was approximated"));
      }
      paint_context = context.outer;
      auto resolved = resolve_paint(context_paint, context.style, VectorPath{}, context.space);
      paint_context = &context;
      return resolved;
    }
    std::string paint = std::string(trimmed(raw_paint));
    if (keyword == "currentcolor") {
      paint = style.color;
    }
    if (paint.starts_with("url(")) {
      const auto* referenced = find_reference(paint);
      if (referenced == nullptr) {
        // The paint grammar allows a fallback after the reference.
        const auto close = paint.find(')');
        if (close != std::string::npos) {
          const auto fallback = trimmed(std::string_view(paint).substr(close + 1));
          if (!fallback.empty()) {
            return resolve_paint(std::string(fallback), style, path, space);
          }
        }
        notice(PATCHY_TRANSLATE_NOOP("QObject", "An SVG paint reference could not be resolved and was replaced with gray"));
        return {VectorFill{.kind = VectorFillKind::Solid, .color = {128, 128, 128}}, 1.0};
      }
      if (referenced->name == "linearGradient" || referenced->name == "radialGradient") {
        return {gradient_fill(*referenced, path, space), 1.0};
      }
      if (referenced->name == "pattern") {
        if (auto pattern = pattern_fill(*referenced, space); pattern.has_value()) {
          return {std::move(*pattern), 1.0};
        }
        notice(PATCHY_TRANSLATE_NOOP("QObject", "An SVG pattern paint was approximated with gray"));
        return {VectorFill{.kind = VectorFillKind::Solid, .color = {128, 128, 128}}, 1.0};
      }
      notice(PATCHY_TRANSLATE_NOOP("QObject", "An unsupported SVG paint definition was replaced with gray"));
      return {VectorFill{.kind = VectorFillKind::Solid, .color = {128, 128, 128}}, 1.0};
    }
    const auto parsed = parse_color(paint);
    if (!parsed.has_value()) {
      notice("Unrecognized SVG color '" + paint + "' was replaced with black");
      return {VectorFill{.kind = VectorFillKind::Solid, .color = {0, 0, 0}}, 1.0};
    }
    return {VectorFill{.kind = VectorFillKind::Solid, .color = to_rgb(*parsed)}, (*parsed)[3]};
  }

  // --- clip paths and masks ---

  std::optional<LayerVectorMask> vector_mask_from_clip(const XmlNode& node, const Affine& transform) {
    const auto* clip = node.attribute("clip-path");
    if (clip == nullptr || lower_ascii(trimmed(*clip)) == "none") {
      return std::nullopt;
    }
    if (node.attribute("data-patchy-stroke-align") != nullptr) {
      // Patchy's own inside-stroke export trick: the clip IS the shape's
      // outline, not a real mask. The alignment hint restores the geometry.
      return std::nullopt;
    }
    const auto* referenced = find_reference(*clip);
    if (referenced == nullptr || referenced->name != "clipPath") {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "An unsupported SVG clip-path was skipped"));
      return std::nullopt;
    }
    if (lower_ascii(referenced->attribute("clipPathUnits") != nullptr ? *referenced->attribute("clipPathUnits") : "") ==
        "objectboundingbox") {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG clip paths in objectBoundingBox units are not supported and were skipped"));
      return std::nullopt;
    }
    LayerVectorMask mask;
    std::int32_t group = 0;
    for (const auto& child : referenced->children) {
      if (child.is_text() || child.name == "title" || child.name == "desc") {
        continue;
      }
      auto parsed = element_geometry(child);
      if (!parsed.has_value()) {
        notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG clip-path content beyond plain shapes was skipped"));
        return std::nullopt;
      }
      auto child_transform = Affine{};
      if (const auto* transform_text = child.attribute("transform")) {
        child_transform = parse_transform(*transform_text);
      }
      transform_path(parsed->path, child_transform);
      for (auto& subpath : parsed->path.subpaths) {
        subpath.shape_group = group;
        subpath.op = PathCombineOp::Add;
        mask.path.subpaths.push_back(std::move(subpath));
      }
      ++group;
    }
    if (mask.path.subpaths.empty()) {
      return std::nullopt;
    }
    transform_path(mask.path, transform);
    return mask;
  }

  std::optional<LayerMask> raster_mask_from_mask(const XmlNode& node, const Affine& transform) {
    const auto* mask_reference = node.attribute("mask");
    if (mask_reference == nullptr || lower_ascii(trimmed(*mask_reference)) == "none") {
      return std::nullopt;
    }
    const auto* referenced = find_reference(*mask_reference);
    if (referenced == nullptr || referenced->name != "mask") {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "An unsupported SVG mask was skipped"));
      return std::nullopt;
    }
    // Luminance mask from shape-only content: rasterize each child's
    // coverage weighted by its fill luminance and alpha, painted over.
    PixelBuffer gray(canvas.width, canvas.height, PixelFormat::gray8());
    gray.clear(0);
    bool any = false;
    Rect covered{};
    for (const auto& child : referenced->children) {
      if (child.is_text() || child.name == "title" || child.name == "desc") {
        continue;
      }
      auto parsed = element_geometry(child);
      if (!parsed.has_value()) {
        notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG mask content beyond plain shapes was skipped"));
        return std::nullopt;
      }
      auto style = resolve_style(child, Style{}, css);
      notice_skipped_markers(child, style);
      const auto color = parse_color(style.fill).value_or(std::array<double, 4>{1.0, 1.0, 1.0, 1.0});
      const double luminance =
          std::clamp((0.2126 * color[0] + 0.7152 * color[1] + 0.0722 * color[2]) * color[3] * style.fill_opacity, 0.0,
                     1.0);
      auto child_transform = transform;
      if (const auto* transform_text = child.attribute("transform")) {
        child_transform = detail::multiply(transform, parse_transform(*transform_text));
      }
      transform_path(parsed->path, child_transform);
      for (auto& subpath : parsed->path.subpaths) {
        subpath.shape_group = 0;
        subpath.op = PathCombineOp::Add;
      }
      const auto coverage = rasterize_vector_path(parsed->path, VectorRasterOptions{canvas});
      if (coverage.pixels.empty()) {
        continue;
      }
      any = true;
      covered = unite_rect(covered, coverage.bounds);
      for (std::int32_t y = 0; y < coverage.bounds.height; ++y) {
        for (std::int32_t x = 0; x < coverage.bounds.width; ++x) {
          const double alpha = coverage.pixels.pixel(x, y)[0] / 255.0;
          if (alpha <= 0.0) {
            continue;
          }
          auto* destination = gray.pixel(coverage.bounds.x - canvas.x + x, coverage.bounds.y - canvas.y + y);
          const double blended = luminance * 255.0 * alpha + destination[0] * (1.0 - alpha);
          destination[0] = static_cast<std::uint8_t>(std::clamp<long>(std::lround(blended), 0, 255));
        }
      }
    }
    if (!any) {
      return std::nullopt;
    }
    LayerMask mask;
    mask.bounds = canvas;
    mask.pixels = std::move(gray);
    mask.default_color = 0;  // outside the mask nothing shows, the SVG rule
    if (marker_depth > 0) {
      // Every placed marker brings its own copy: keep only what the mask covers.
      PixelBuffer cropped(covered.width, covered.height, PixelFormat::gray8());
      for (std::int32_t y = 0; y < covered.height; ++y) {
        std::memcpy(cropped.pixel(0, y), mask.pixels.pixel(covered.x - canvas.x, covered.y - canvas.y + y),
                    static_cast<std::size_t>(covered.width));
      }
      mask.bounds = covered;
      mask.pixels = std::move(cropped);
    }
    return mask;
  }

  // --- element geometry ---

  struct ElementGeometry {
    VectorPath path;
    std::optional<LiveShapeParams> live;
  };

  std::optional<ElementGeometry> element_geometry(const XmlNode& node) {
    const auto attr = [&](std::string_view name, double fallback = 0.0) {
      const auto* value = node.attribute(name);
      return value != nullptr ? number_or(*value, fallback) : fallback;
    };
    ElementGeometry geometry;
    if (node.name == "path") {
      const auto* d = node.attribute("d");
      if (d == nullptr || trimmed(*d).empty()) {
        return std::nullopt;
      }
      geometry.path = parse_path_data(*d);
    } else if (node.name == "polygon" || node.name == "polyline") {
      const auto* points = node.attribute("points");
      if (points == nullptr) {
        return std::nullopt;
      }
      geometry.path = polygon_path(*points, node.name == "polygon");
    } else if (node.name == "rect") {
      const double x = attr("x");
      const double y = attr("y");
      const double width = attr("width");
      const double height = attr("height");
      if (width <= 0.0 || height <= 0.0) {
        return std::nullopt;
      }
      double rx = std::max(0.0, attr("rx", node.attribute("ry") != nullptr ? attr("ry") : 0.0));
      double ry = std::max(0.0, attr("ry", rx));
      rx = std::min(rx, width / 2.0);
      ry = std::min(ry, height / 2.0);
      LiveShapeParams params;
      params.left = x;
      params.top = y;
      params.right = x + width;
      params.bottom = y + height;
      params.index = 0;
      if (rx > kEpsilon || ry > kEpsilon) {
        params.kind = LiveShapeKind::RoundedRectangle;
        const double radius = std::min(std::max(rx, ry), std::min(width, height) / 2.0);
        params.corner_radii = {radius, radius, radius, radius};
        if (std::abs(rx - ry) > kEpsilon) {
          notice(PATCHY_TRANSLATE_NOOP("QObject", "An SVG rectangle with different rx/ry corner radii was approximated"));
        }
      } else {
        params.kind = LiveShapeKind::Rectangle;
      }
      populate_live_shape_box_corners(params);
      geometry.path.subpaths = generate_live_shape_subpaths(params);
      geometry.live = params;
    } else if (node.name == "circle" || node.name == "ellipse") {
      const double cx = attr("cx");
      const double cy = attr("cy");
      const double rx = node.name == "circle" ? attr("r") : attr("rx");
      const double ry = node.name == "circle" ? attr("r") : attr("ry");
      if (rx <= 0.0 || ry <= 0.0) {
        return std::nullopt;
      }
      LiveShapeParams params;
      params.kind = LiveShapeKind::Ellipse;
      params.left = cx - rx;
      params.top = cy - ry;
      params.right = cx + rx;
      params.bottom = cy + ry;
      params.index = 0;
      populate_live_shape_box_corners(params);
      geometry.path.subpaths = generate_live_shape_subpaths(params);
      geometry.live = params;
    } else if (node.name == "line") {
      PathSubpath subpath;
      subpath.closed = false;
      subpath.anchors = {corner_anchor(attr("x1"), attr("y1")), corner_anchor(attr("x2"), attr("y2"))};
      geometry.path.subpaths.push_back(std::move(subpath));
    } else {
      return std::nullopt;
    }
    return geometry;
  }

  // --- layer construction ---

  // How import_shape differs for an element that is drawn inside its marker folder.
  struct ShapeOptions {
    std::optional<std::string> name{};
    bool masks{true};         // false: the element's clip-path and mask sit on the folder
    bool split_paint{false};  // fill and stroke as two layers, for a paint-order that needs them apart
  };

  std::optional<Layer> import_shape(const XmlNode& node, const Style& style, const Affine& parent_transform) {
    return import_shape(node, style, parent_transform, ShapeOptions{});
  }

  std::optional<Layer> import_shape(const XmlNode& node, const Style& style, const Affine& parent_transform,
                                    const ShapeOptions& options) {
    auto geometry = element_geometry(node);
    if (!geometry.has_value() || geometry->path.subpaths.empty()) {
      // Degenerate geometry (zero-size rect, two-value polygon) draws
      // nothing; importing an empty path would mean a full-canvas fill layer.
      return std::nullopt;
    }
    count_drawable();
    Affine local;
    if (const auto* transform_text = node.attribute("transform")) {
      local = parse_transform(*transform_text);
    }
    const auto transform = detail::multiply(parent_transform, local);
    const double stroke_scale = std::sqrt(std::abs(detail::determinant(transform)));
    if (style.stroke_width > 0.0 && lower_ascii(style.stroke) != "none" &&
        std::abs(std::hypot(transform.a, transform.b) - std::hypot(transform.c, transform.d)) >
            0.05 * std::max(1.0, stroke_scale)) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "An anisotropic SVG transform approximated a stroke width by its area scale"));
    }

    // Group the subpaths per the element's fill rule before transforming.
    if (style.even_odd) {
      for (auto& subpath : geometry->path.subpaths) {
        subpath.shape_group = 0;
        subpath.op = PathCombineOp::Add;
      }
    } else {
      decompose_nonzero(geometry->path);
    }

    // Live parameters survive only translate + positive axis-aligned scale
    // (the vogk keyShapeInvalidated rule); rounded rects additionally need a
    // uniform scale to keep scalar corner radii truthful.
    auto live = geometry->live;
    if (live.has_value()) {
      const bool axis_aligned = detail::positive_axis_scale_translate(transform);
      const bool uniform = std::abs(transform.a - transform.d) < 1e-6;
      if (!axis_aligned || (live->kind == LiveShapeKind::RoundedRectangle && !uniform)) {
        live.reset();
      } else {
        live->left = live->left * transform.a + transform.e;
        live->right = live->right * transform.a + transform.e;
        live->top = live->top * transform.d + transform.f;
        live->bottom = live->bottom * transform.d + transform.f;
        for (auto& radius : live->corner_radii) {
          radius *= std::sqrt(transform.a * transform.d);
        }
        populate_live_shape_box_corners(*live);
      }
    }
    const PaintSpace paint_space{transform, geometry->path.bounds()};
    transform_path(geometry->path, transform);

    VectorShapeContent content;
    content.path = std::move(geometry->path);
    const auto fill_paint = resolve_paint(style.fill, style, content.path, paint_space);
    const auto stroke_paint = resolve_paint(style.stroke, style, content.path, paint_space);
    content.fill = fill_paint.fill;

    auto& stroke = content.stroke;
    stroke.enabled = stroke_paint.fill.kind != VectorFillKind::None && style.stroke_width * stroke_scale > kEpsilon;
    stroke.width = std::max(0.01, style.stroke_width * stroke_scale);
    stroke.cap = style.cap;
    stroke.join = style.join;
    stroke.miter_limit = style.stroke_miterlimit;
    stroke.alignment = VectorStrokeAlignment::Center;  // SVG strokes are always centered...
    // ...except for Patchy's own exports: inside/outside strokes leave at
    // double width with a data-patchy hint carrying the true geometry, so a
    // round trip restores the exact alignment and width.
    if (const auto* align_hint = node.attribute("data-patchy-stroke-align")) {
      if (*align_hint == "inside") {
        stroke.alignment = VectorStrokeAlignment::Inside;
      } else if (*align_hint == "outside") {
        stroke.alignment = VectorStrokeAlignment::Outside;
      }
      if (stroke.alignment != VectorStrokeAlignment::Center) {
        const auto* width_hint = node.attribute("data-patchy-stroke-width");
        const double true_width =
            width_hint != nullptr ? number_or(*width_hint, stroke.width / 2.0) * stroke_scale : stroke.width / 2.0;
        stroke.width = std::max(0.01, true_width);
      }
    }
    stroke.content = stroke_paint.fill;
    stroke.dashes = style.stroke_dashes;
    for (auto& dash : stroke.dashes) {
      dash = std::max(0.0, dash * stroke_scale) / stroke.width;  // user units -> width multiples
    }
    stroke.dash_offset = style.stroke_dashoffset * stroke_scale / stroke.width;

    // Opacity model: the layer carries opacity x fill-opacity (x solid-fill
    // alpha); the stroke's own opacity divides that back out. A stroke more
    // opaque than the fill cannot ride the same layer, so it becomes a second,
    // fill-less shape layer over the fill (GitHub issue 111: an opaque white
    // outline on an rgba(…, 0.2) fill used to clamp to 20% and vanish).
    const bool has_fill = content.fill.kind != VectorFillKind::None;
    const double fill_factor = has_fill ? style.fill_opacity * fill_paint.alpha : 1.0;
    const double layer_opacity = std::clamp(style.opacity * fill_factor, 0.0, 1.0);
    const double stroke_target = style.stroke_opacity * stroke_paint.alpha;
    stroke.opacity = std::clamp(fill_factor > 1e-6 ? stroke_target / fill_factor : stroke_target, 0.0, 1.0);
    std::optional<VectorShapeContent> outline;
    if (stroke.enabled && has_fill && (options.split_paint || stroke_target > fill_factor + 1e-6) &&
        node.name != "line") {
      outline.emplace();
      outline->path = content.path;
      outline->fill = VectorFill{.kind = VectorFillKind::None};
      outline->stroke = stroke;
      outline->stroke.opacity = 1.0;
      if (live.has_value()) {
        outline->origination = {*live};
      }
      stroke = VectorStroke{};
    }

    // A plain stroked <line> becomes Photoshop's live Line shape: the weight-w
    // filled quad, with the stroke paint as the fill.
    if (node.name == "line" && stroke.enabled && stroke.dashes.empty() && stroke.cap == VectorStrokeCap::Butt &&
        content.path.subpaths.size() == 1 && content.path.subpaths.front().anchors.size() == 2) {
      LiveShapeParams line_params;
      line_params.kind = LiveShapeKind::Line;
      const auto& anchors = content.path.subpaths.front().anchors;
      line_params.line_start_x = anchors[0].anchor_x;
      line_params.line_start_y = anchors[0].anchor_y;
      line_params.line_end_x = anchors[1].anchor_x;
      line_params.line_end_y = anchors[1].anchor_y;
      line_params.line_weight = stroke.width;
      line_params.left = std::min(line_params.line_start_x, line_params.line_end_x);
      line_params.top = std::min(line_params.line_start_y, line_params.line_end_y);
      line_params.right = std::max(line_params.line_start_x, line_params.line_end_x);
      line_params.bottom = std::max(line_params.line_start_y, line_params.line_end_y);
      line_params.index = 0;
      populate_live_shape_box_corners(line_params);
      content.path.subpaths = generate_live_shape_subpaths(line_params);
      content.fill = stroke.content;
      const double line_opacity = std::clamp(style.opacity * stroke_target, 0.0, 1.0);
      stroke = VectorStroke{};
      content.origination = {line_params};
      Layer layer = make_shape_layer(node, "Line", std::move(content), style, transform, options);
      layer.set_opacity(static_cast<float>(line_opacity));
      return layer;
    }
    if (live.has_value()) {
      content.origination = {*live};
    }
    const std::string type = node.name == "rect"                                  ? "Rectangle"
                             : (node.name == "circle" || node.name == "ellipse") ? "Ellipse"
                             : node.name == "line"                                ? "Line"
                                                                                  : "Shape";
    Layer layer = make_shape_layer(node, type, std::move(content), style, transform, options);
    layer.set_opacity(static_cast<float>(layer_opacity));
    if (outline.has_value()) {
      // Named after the fill half, so the pair reads as one element in the panel.
      auto outline_options = options;
      outline_options.name = layer.name() + " Stroke";
      Layer outline_layer = make_shape_layer(node, type, std::move(*outline), style, transform, outline_options);
      outline_layer.set_opacity(static_cast<float>(std::clamp(style.opacity * stroke_target, 0.0, 1.0)));
      split_stroke_layer_ = std::move(outline_layer);
    }
    return layer;
  }

  Layer make_shape_layer(const XmlNode& node, const std::string& type, VectorShapeContent content, const Style& style,
                         const Affine& transform, const ShapeOptions& options) {
    Layer layer(next_layer_id(), options.name.has_value() ? *options.name : name_for(node, type), LayerKind::Pixel);
    layer.metadata()[kLayerMetadataVectorShape] = "1";
    mark_layer_vector_block_dirty(layer);  // no preserved PSD blocks: always regenerate on save
    layer.set_blend_mode(detail::blend_mode_from_css(style.blend));
    layer.set_visible(!style.display_none && style.visible);
    layer.set_vector_shape(std::move(content));
    if (options.masks) {
      set_element_masks(layer, node, transform);
    }
    update_vector_shape_raster(layer, canvas, &document.metadata().patterns);
    return layer;
  }

  // The element's clip-path and mask, which are drawn in its own user space.
  void set_element_masks(Layer& layer, const XmlNode& node, const Affine& transform) {
    if (auto mask = vector_mask_from_clip(node, transform); mask.has_value()) {
      layer.set_vector_mask(std::move(*mask));
      update_vector_mask_raster(layer, canvas);
    }
    if (auto mask = raster_mask_from_mask(node, transform); mask.has_value()) {
      layer.set_mask(std::move(*mask));
    }
  }

  // A folder that carries everything an element applies to its content as a whole.
  Layer make_element_folder(const XmlNode& node, std::string name, const Style& style, const Affine& transform,
                            std::vector<Layer> children) {
    Layer group(next_layer_id(), std::move(name), LayerKind::Group);
    group.set_opacity(static_cast<float>(style.opacity));
    group.set_blend_mode(detail::blend_mode_from_css(style.blend));
    group.set_visible(!style.display_none && style.visible);
    for (auto& child : children) {
      group.add_child(std::move(child));
    }
    set_element_masks(group, node, transform);
    return group;
  }

  // --- markers ---
  //
  // A marker is a small drawing an outline places on its vertices (arrowheads). An
  // element with markers becomes a folder: the element's own shape plus one layer or
  // folder per placed marker, all ordinary editable shapes. The folder carries the
  // element's opacity, blend mode, clip-path, mask and visibility once. Markers inside
  // marker content work the same way; a marker that reaches itself is skipped.

  // The element's outline as the file wrote it, for the elements markers apply to.
  static std::vector<PathSegment> marker_outline(const XmlNode& node) {
    std::vector<PathSegment> segments;
    if (node.name == "path") {
      if (const auto* d = node.attribute("d"); d != nullptr && !trimmed(*d).empty()) {
        (void)parse_path_data(*d, &segments);
      }
    } else if (node.name == "line") {
      const auto number = [&](std::string_view name) {
        const auto* value = node.attribute(name);
        return value != nullptr ? number_or(*value, 0.0) : 0.0;
      };
      const Vec2 from{number("x1"), number("y1")};
      segments.push_back(line_segment(PathSegment::Kind::Move, from, from));
      segments.push_back(line_segment(PathSegment::Kind::Draw, from, {number("x2"), number("y2")}));
    } else if (node.name == "polyline" || node.name == "polygon") {
      const auto* points = node.attribute("points");
      const auto values = points != nullptr ? number_list(*points) : std::vector<double>{};
      Vec2 at{};
      for (std::size_t i = 0; i + 1 < values.size(); i += 2) {
        const Vec2 next{values[i], values[i + 1]};
        segments.push_back(line_segment(i == 0 ? PathSegment::Kind::Move : PathSegment::Kind::Draw, at, next));
        at = next;
      }
      if (node.name == "polygon" && !segments.empty()) {
        segments.push_back(line_segment(PathSegment::Kind::Close, at, segments.front().end));
      }
    }
    return segments;
  }

  static bool takes_markers(const XmlNode& node) {
    return node.name == "path" || node.name == "line" || node.name == "polyline" || node.name == "polygon";
  }

  // The <marker> a marker property names; nullptr when it names none (a reference that
  // does not resolve draws nothing, like in browsers).
  const XmlNode* find_marker(const std::string& value) {
    if (!lower_ascii(value).starts_with("url(")) {
      return nullptr;
    }
    auto target = trimmed(std::string_view(value).substr(4, value.size() - 5));
    if (target.size() >= 2 && (target.front() == '"' || target.front() == '\'') && target.back() == target.front()) {
      target = trimmed(target.substr(1, target.size() - 2));
    }
    if (target.empty() || target.front() != '#') {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "An SVG marker from another file was skipped"));
      return nullptr;
    }
    const auto found = ids.find(std::string(target.substr(1)));
    return found == ids.end() || found->second->name != "marker" ? nullptr : found->second;
  }

  // Pattern tiles and masks paint bare shapes, so markers on those are left out.
  void notice_skipped_markers(const XmlNode& node, const Style& style) {
    if (takes_markers(node) && std::any_of(style.markers.begin(), style.markers.end(),
                                           [&](const std::string& value) { return find_marker(value) != nullptr; })) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG markers inside a mask or a pattern were skipped"));
    }
  }

  // A definition's style through its own ancestors, not through whoever uses it.
  const Style& definition_style(const XmlNode& node) {
    if (const auto found = definition_styles.find(&node); found != definition_styles.end()) {
      return found->second;
    }
    const auto parent = definition_parents.find(&node);
    auto style = resolve_style(node, parent == definition_parents.end() ? Style{} : definition_style(*parent->second),
                               css);
    return definition_styles.emplace(&node, std::move(style)).first->second;
  }

  // One of the marker element's lengths, in its own units; a percentage is a share of
  // `percent_of`. A missing or malformed value is the attribute's default.
  double marker_length(const XmlNode& marker, std::string_view name, double fallback, double percent_of,
                       const Style& style) {
    const auto* raw = marker.attribute(name);
    const auto text = raw != nullptr ? trimmed(*raw) : std::string_view{};
    std::size_t consumed = 0;
    double value = 0.0;
    if (!detail::parse_double_prefix(text, consumed, value)) {
      return fallback;
    }
    const auto unit = lower_ascii(trimmed(text.substr(consumed)));
    constexpr double kCssPixelsPerInch = 96.0;
    const std::pair<std::string_view, double> units[] = {
        {"", 1.0},
        {"px", 1.0},
        {"%", percent_of / 100.0},
        {"em", style.font_size},
        {"ex", style.font_size / 2.0},
        {"rem", 16.0},
        {"in", kCssPixelsPerInch},
        {"cm", kCssPixelsPerInch / 2.54},
        {"mm", kCssPixelsPerInch / 25.4},
        {"q", kCssPixelsPerInch / 101.6},
        {"pt", kCssPixelsPerInch / 72.0},
        {"pc", kCssPixelsPerInch / 6.0}};
    for (const auto& [known, scale] : units) {
      if (unit == known) {
        return value * scale;
      }
    }
    notice(PATCHY_TRANSLATE_NOOP("QObject", "An SVG marker length in an unsupported unit was replaced with its default"));
    return fallback;
  }

  // refX and refY: a length in content units, or a keyword for a share of the viewBox
  // (the marker's own size when it has none).
  double marker_reference(const XmlNode& marker, std::string_view name, double origin, double extent,
                          const Style& style) {
    const auto* raw = marker.attribute(name);
    const auto keyword = raw != nullptr ? lower_ascii(trimmed(*raw)) : std::string{};
    if (keyword == (name == "refX" ? "left" : "top")) {
      return origin;
    }
    if (keyword == "center") {
      return origin + extent / 2.0;
    }
    if (keyword == (name == "refX" ? "right" : "bottom")) {
      return origin + extent;
    }
    return (keyword.ends_with('%') ? origin : 0.0) + marker_length(marker, name, 0.0, extent, style);
  }

  // The unit direction a marker's x axis takes at a vertex.
  static Vec2 marker_direction(const XmlNode& marker, const MarkerVertex& vertex, bool is_start) {
    const auto* raw = marker.attribute("orient");
    const auto orient = raw != nullptr ? lower_ascii(trimmed(*raw)) : std::string{};
    if (orient == "auto") {
      return vertex.direction;
    }
    if (orient == "auto-start-reverse") {
      return is_start ? Vec2{-vertex.direction[0], -vertex.direction[1]} : vertex.direction;
    }
    std::size_t consumed = 0;
    double angle = 0.0;
    if (!detail::parse_double_prefix(orient, consumed, angle)) {
      return {1.0, 0.0};
    }
    const auto unit = trimmed(std::string_view(orient).substr(consumed));
    double radians = 0.0;
    if (unit.empty() || unit == "deg") {
      radians = angle * std::numbers::pi / 180.0;
    } else if (unit == "rad") {
      radians = angle;
    } else if (unit == "grad") {
      radians = angle * std::numbers::pi / 200.0;
    } else if (unit == "turn") {
      radians = angle * 2.0 * std::numbers::pi;
    }
    return {std::cos(radians), std::sin(radians)};
  }

  // Whether a placed marker's layer shows anything at all.
  static bool draws_something(const Layer& layer) {
    if (!layer.visible() || layer.opacity() <= 0.0F) {
      return false;
    }
    if (layer.kind() == LayerKind::Group) {
      return std::any_of(layer.children().begin(), layer.children().end(), draws_something);
    }
    const auto* shape = layer.vector_shape();
    return shape == nullptr || shape->fill.kind != VectorFillKind::None || shape->stroke.enabled;
  }

  // Whether everything a layer draws stays inside a convex quad, so that the marker's
  // clip would cut nothing and its shapes can do without a vector mask. Errs toward
  // "no": curves count by their control points, and text has no size yet.
  static bool stays_inside(const Layer& layer, const std::array<Vec2, 4>& quad) {
    if (layer.kind() == LayerKind::Group) {
      return std::all_of(layer.children().begin(), layer.children().end(),
                         [&](const Layer& child) { return stays_inside(child, quad); });
    }
    const auto contains = [&quad](double x, double y, double reach) {
      constexpr double kTolerance = 0.01;  // pixels
      const double winding = (quad[1][0] - quad[0][0]) * (quad[2][1] - quad[0][1]) -
                                     (quad[1][1] - quad[0][1]) * (quad[2][0] - quad[0][0]) <
                                 0.0
                                 ? -1.0
                                 : 1.0;
      for (std::size_t i = 0; i < quad.size(); ++i) {
        const auto edge = between(quad[i], quad[(i + 1) % quad.size()]);
        const double length = std::hypot(edge[0], edge[1]);
        if (length <= 0.0 ||
            winding * (edge[0] * (y - quad[i][1]) - edge[1] * (x - quad[i][0])) / length < reach - kTolerance) {
          return false;
        }
      }
      return true;
    };
    const auto* shape = layer.vector_shape();
    if (shape == nullptr) {
      const auto bounds = layer.bounds();
      return !layer_is_text(layer) && contains(bounds.x, bounds.y, 0.0) &&
             contains(bounds.x + bounds.width, bounds.y, 0.0) && contains(bounds.x, bounds.y + bounds.height, 0.0) &&
             contains(bounds.x + bounds.width, bounds.y + bounds.height, 0.0);
    }
    const auto& stroke = shape->stroke;
    const double half_width = stroke.enabled ? stroke.width / 2.0 : 0.0;
    const double reach = stroke.cap == VectorStrokeCap::Square ? half_width * std::numbers::sqrt2 : half_width;
    for (const auto& subpath : shape->path.subpaths) {
      const auto count = subpath.anchors.size();
      for (std::size_t i = 0; i < count; ++i) {
        const auto& anchor = subpath.anchors[i];
        if (!contains(anchor.anchor_x, anchor.anchor_y, reach) || !contains(anchor.in_x, anchor.in_y, reach) ||
            !contains(anchor.out_x, anchor.out_y, reach)) {
          return false;
        }
        if (half_width <= 0.0 || stroke.join != VectorStrokeJoin::Miter || count < 2 ||
            (!subpath.closed && (i == 0 || i + 1 == count))) {
          continue;
        }
        // A mitered corner reaches past half the stroke width.
        const auto segment = [&](std::size_t from, std::size_t to) {
          const auto& a = subpath.anchors[from];
          const auto& b = subpath.anchors[to];
          return cubic_segment({a.anchor_x, a.anchor_y}, {a.out_x, a.out_y}, {b.in_x, b.in_y},
                               {b.anchor_x, b.anchor_y});
        };
        auto in = segment((i + count - 1) % count, i).end_tangent;
        auto out = segment(i, (i + 1) % count).start_tangent;
        if (is_zero(in) || is_zero(out)) {
          continue;
        }
        const double in_length = std::hypot(in[0], in[1]);
        const double out_length = std::hypot(out[0], out[1]);
        in = {in[0] / in_length, in[1] / in_length};
        out = {out[0] / out_length, out[1] / out_length};
        const double half_turn_cosine = std::sqrt(std::max(0.0, (1.0 + in[0] * out[0] + in[1] * out[1]) / 2.0));
        const Vec2 outward = between(out, in);
        const double outward_length = std::hypot(outward[0], outward[1]);
        if (half_turn_cosine < kEpsilon || outward_length < kEpsilon ||
            1.0 / half_turn_cosine > stroke.miter_limit) {
          continue;
        }
        const double tip = half_width / half_turn_cosine / outward_length;
        if (!contains(anchor.anchor_x + outward[0] * tip, anchor.anchor_y + outward[1] * tip, 0.0)) {
          return false;
        }
      }
    }
    return true;
  }

  // Draws one marker at one vertex. nullopt when it draws nothing there.
  std::optional<Layer> import_marker(const XmlNode& marker, const MarkerVertex& vertex, bool is_start,
                                     const PaintContext& context, std::string name, int use_depth) {
    if (std::none_of(marker.children.begin(), marker.children.end(),
                     [](const XmlNode& child) { return !child.is_text(); })) {
      return std::nullopt;
    }
    const Style& style = definition_style(marker);
    const double width = marker_length(marker, "markerWidth", 3.0, user_viewport_width, style);
    const double height = marker_length(marker, "markerHeight", 3.0, user_viewport_height, style);
    const auto* view_text = marker.attribute("viewBox");
    const auto view = number_list(view_text != nullptr ? *view_text : "");
    const bool has_view_box = view.size() == 4 && view[2] >= 0.0 && view[3] >= 0.0;
    if (!(width > 0.0) || !(height > 0.0) || (has_view_box && (view[2] == 0.0 || view[3] == 0.0))) {
      return std::nullopt;
    }
    const auto* units = marker.attribute("markerUnits");
    const double scale =
        units != nullptr && lower_ascii(trimmed(*units)) == "userspaceonuse" ? 1.0 : context.style.stroke_width;
    const auto facing = marker_direction(marker, vertex, is_start);
    const Affine view_transform =
        has_view_box ? view_box_transform(view, width, height, marker.attribute("preserveAspectRatio")) : Affine{};
    const auto reference = detail::map_point(
        view_transform, marker_reference(marker, "refX", has_view_box ? view[0] : 0.0, has_view_box ? view[2] : width,
                                         style),
        marker_reference(marker, "refY", has_view_box ? view[1] : 0.0, has_view_box ? view[3] : height, style));
    const Affine placement{facing[0] * scale, facing[1] * scale, -facing[1] * scale, facing[0] * scale,
                           vertex.point[0],   vertex.point[1]};
    const Affine viewport = detail::multiply(
        context.space.transform, detail::multiply(placement, Affine{1, 0, 0, 1, -reference[0], -reference[1]}));
    const Affine content_transform = detail::multiply(viewport, view_transform);
    const double area = detail::determinant(content_transform);
    if (!std::isfinite(area) || area == 0.0 || !std::isfinite(content_transform.e) ||
        !std::isfinite(content_transform.f)) {
      return std::nullopt;  // a zero stroke width or a flattened element leaves no room to draw in
    }
    if (use_depth >= kMaximumUseDepth) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG marker nesting is too deep; the deepest markers were skipped"));
      return std::nullopt;
    }
    if (!marker_stack.insert(&marker).second) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A cyclic SVG marker reference was skipped"));
      return std::nullopt;
    }
    ++marker_depth;
    const auto layers_before = marker_layers;
    // Names inside a marker count from 1, so they never shift the document's own.
    auto outer_counters = std::exchange(name_counters, {});
    const auto* outer_context = std::exchange(paint_context, &context);
    std::optional<Layer> placed;
    if (charge_marker_content(marker, false)) {
      placed = place_marker_content(
          marker, style, content_transform,
          {detail::map_point(viewport, 0.0, 0.0), detail::map_point(viewport, width, 0.0),
           detail::map_point(viewport, width, height), detail::map_point(viewport, 0.0, height)},
          std::move(name), use_depth + 1);
    }
    paint_context = outer_context;
    name_counters = std::move(outer_counters);
    --marker_depth;
    marker_stack.erase(&marker);
    if (markers_exhausted) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "The SVG draws too many markers; the rest were skipped"));
      return std::nullopt;
    }
    if (placed.has_value() && !draws_something(*placed)) {
      placed.reset();
    }
    if (!placed.has_value()) {
      marker_layers = layers_before;
    }
    return placed;
  }

  // The marker's content as one layer: its only shape, or a folder when there are
  // several or when the clip or the marker's own opacity, blend mode, clip-path or
  // mask needs one.
  std::optional<Layer> place_marker_content(const XmlNode& marker, const Style& style,
                                            const Affine& content_transform, const std::array<Vec2, 4>& viewport,
                                            std::string name, int use_depth) {
    auto content = import_children(marker, style, content_transform, use_depth);
    if (content.empty() || markers_exhausted) {
      return std::nullopt;
    }
    const auto folder = [this](std::string folder_name, std::vector<Layer> layers) {
      Layer group(next_layer_id(), std::move(folder_name), LayerKind::Group);
      group.set_blend_mode(BlendMode::Normal);
      for (auto& layer : layers) {
        group.add_child(std::move(layer));
      }
      return group;
    };
    const auto has_reference = [&marker](std::string_view attribute) {
      const auto* value = marker.attribute(attribute);
      return value != nullptr && lower_ascii(trimmed(*value)) != "none";
    };
    std::optional<Layer> placed;
    if (style.opacity < 1.0 || style.blend != "normal" || has_reference("clip-path") || has_reference("mask")) {
      auto effects = style;
      effects.display_none = false;  // display does not apply to <marker>, and its
      effects.visible = true;        // content already took the visibility it inherits
      placed = make_element_folder(marker, name, effects, content_transform, std::move(content));
    } else if (content.size() > 1) {
      placed = folder(name, std::move(content));
    } else {
      placed = std::move(content.front());
    }
    const bool clips = style.overflow != "visible" && style.overflow != "auto";
    if (clips && !stays_inside(*placed, viewport)) {
      LayerVectorMask clip;
      PathSubpath outline;
      for (const auto& corner : viewport) {
        outline.anchors.push_back(corner_anchor(corner[0], corner[1]));
      }
      clip.path.subpaths.push_back(std::move(outline));
      if (placed->vector_mask() != nullptr) {
        std::vector<Layer> inner;
        inner.push_back(std::move(*placed));
        placed = folder(name, std::move(inner));
      }
      placed->set_vector_mask(std::move(clip));
      update_vector_mask_raster(*placed, canvas);
    }
    placed->set_name(std::move(name));
    return placed;
  }

  // paint-order as the three paints from bottom to top: the ones it names, then the
  // rest in their normal order.
  static std::array<char, 3> paint_sequence(std::string_view paint_order) {
    std::string sequence;
    std::size_t position = 0;
    while (position < paint_order.size()) {
      const auto end = std::min(paint_order.find_first_of(" \t\r\n\f", position), paint_order.size());
      const auto word = trimmed(paint_order.substr(position, end - position));
      const char paint = word == "fill" ? 'f' : word == "stroke" ? 's' : word == "markers" ? 'm' : '\0';
      if (paint != '\0' && sequence.find(paint) == std::string::npos) {
        sequence.push_back(paint);
      }
      position = end + 1;
    }
    for (const char paint : {'f', 's', 'm'}) {
      if (sequence.find(paint) == std::string::npos) {
        sequence.push_back(paint);
      }
    }
    return {sequence[0], sequence[1], sequence[2]};
  }

  // An element whose markers draw something, as a folder. nullopt leaves it to
  // import_shape, so an element without drawn markers keeps its plain layer.
  std::optional<Layer> import_marked_shape(const XmlNode& node, const Style& style, const Affine& parent_transform,
                                           int use_depth) {
    if (!takes_markers(node) || markers_exhausted) {
      return std::nullopt;
    }
    std::array<const XmlNode*, 3> markers{};
    for (std::size_t i = 0; i < markers.size(); ++i) {
      markers[i] = find_marker(style.markers[i]);
    }
    if (markers[0] == nullptr && markers[1] == nullptr && markers[2] == nullptr) {
      return std::nullopt;
    }
    const auto vertices = marker_vertices(marker_outline(node));
    if (vertices.empty()) {
      return std::nullopt;
    }
    Affine local;
    if (const auto* transform_text = node.attribute("transform")) {
      local = parse_transform(*transform_text);
    }
    const auto transform = detail::multiply(parent_transform, local);
    PaintContext context{style, PaintSpace{transform, std::nullopt, true}, paint_context, true};
    if (style.fill.find("url(") != std::string::npos || style.stroke.find("url(") != std::string::npos) {
      // Only a gradient or pattern needs the box, and only if a marker uses it.
      if (const auto geometry = element_geometry(node); geometry.has_value()) {
        context.space.local_bounds = geometry->path.bounds();
      }
    }
    std::vector<Layer> placed;
    const auto place = [&](const XmlNode* marker, std::size_t vertex, bool is_start, std::string name) {
      if (marker == nullptr || markers_exhausted) {
        return;
      }
      if (auto layer = import_marker(*marker, vertices[vertex], is_start, context, std::move(name), use_depth);
          layer.has_value()) {
        placed.push_back(std::move(*layer));
      }
    };
    place(markers[0], 0, true, "Start Marker");
    for (std::size_t i = 1; markers[1] != nullptr && !markers_exhausted && i + 1 < vertices.size(); ++i) {
      place(markers[1], i, false, "Mid Marker " + std::to_string(i));
    }
    place(markers[2], vertices.size() - 1, false, "End Marker");
    if (placed.empty()) {
      return std::nullopt;
    }

    auto name = name_for(node, node.name == "line" ? "Line" : "Shape");
    auto own_style = style;  // without what the folder carries
    own_style.opacity = 1.0;
    own_style.blend = "normal";
    own_style.display_none = false;
    own_style.visible = true;
    const auto sequence = paint_sequence(style.paint_order);
    const auto at = [&sequence](char paint) { return std::find(sequence.begin(), sequence.end(), paint); };
    const bool fill_then_stroke = at('s') - at('f') == 1;
    auto shape = import_shape(node, own_style, parent_transform, {name + " Path", false, !fill_then_stroke});
    auto stroke_half = std::exchange(split_stroke_layer_, std::nullopt);
    // A shape that is not split stands where its stroke goes when the stroke is all it draws.
    const bool stroke_only = shape.has_value() && !stroke_half.has_value() &&
                             (node.name == "line" || shape->vector_shape()->fill.kind == VectorFillKind::None);
    std::vector<Layer> children;
    for (const char paint : sequence) {
      if (paint == 'm') {
        std::move(placed.begin(), placed.end(), std::back_inserter(children));
      } else if (paint == 's' && stroke_half.has_value()) {
        children.push_back(std::move(*stroke_half));
      } else if (shape.has_value() && paint == (stroke_only ? 's' : 'f')) {
        children.push_back(std::move(*shape));
      }
    }
    return make_element_folder(node, std::move(name), style, transform, std::move(children));
  }

  std::optional<Layer> import_text(const XmlNode& node, const Style& style, const Affine& parent_transform) {
    // Whitespace collapses per the default xml:space handling.
    std::string collapsed;
    for (const char c : node.all_text()) {
      if (is_ascii_space(c)) {
        if (!collapsed.empty() && collapsed.back() != ' ') {
          collapsed.push_back(' ');
        }
      } else {
        collapsed.push_back(c);
      }
    }
    while (!collapsed.empty() && collapsed.back() == ' ') {
      collapsed.pop_back();
    }
    if (collapsed.empty()) {
      return std::nullopt;
    }
    count_drawable();
    const auto x_values = number_list(node.attribute("x") != nullptr ? *node.attribute("x") : "0");
    const auto y_values = number_list(node.attribute("y") != nullptr ? *node.attribute("y") : "0");
    if (x_values.size() > 1 || y_values.size() > 1 || node.attribute("textLength") != nullptr) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "Complex SVG text positioning was reduced to a plain text layer"));
    }
    for (const auto& child : node.children) {
      if (child.name == "textPath") {
        notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG textPath was imported as ordinary text"));
      }
    }
    Affine local;
    if (const auto* transform_text = node.attribute("transform")) {
      local = parse_transform(*transform_text);
    }
    const auto transform = detail::multiply(parent_transform, local);
    if (marker_depth > 0 && !detail::positive_axis_scale_translate(transform)) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "Text inside an SVG marker was placed without turning it"));
    }
    const auto baseline = detail::map_point(transform, x_values.empty() ? 0.0 : x_values.front(),
                                            y_values.empty() ? 0.0 : y_values.front());
    const double scale = std::sqrt(std::abs(detail::determinant(transform)));
    const double font_size = std::max(1.0, style.font_size * (scale > kEpsilon ? scale : 1.0));
    const auto fill = parse_color(style.fill).value_or(std::array<double, 4>{0.0, 0.0, 0.0, 1.0});

    // Text layers follow the shape/smart-object pattern: LayerKind::Pixel
    // with patchy.text.* metadata (layer_is_text is the real predicate;
    // set_pixels() demotes any other kind to Pixel anyway).
    Layer layer(next_layer_id(), name_for(node, "Text"), LayerKind::Pixel);
    layer.metadata()[kLayerMetadataText] = collapsed;
    layer.metadata()[kLayerMetadataTextFont] = style.font_family;
    layer.metadata()[kLayerMetadataTextSize] = std::to_string(std::max(1, static_cast<int>(std::lround(font_size))));
    // #rrggbb, the QColor-parseable form text_render_inputs_from_layer expects.
    constexpr char kHex[] = "0123456789abcdef";
    const auto color = to_rgb(fill);
    std::string hex = "#......";
    hex[1] = kHex[color.red >> 4];
    hex[2] = kHex[color.red & 15];
    hex[3] = kHex[color.green >> 4];
    hex[4] = kHex[color.green & 15];
    hex[5] = kHex[color.blue >> 4];
    hex[6] = kHex[color.blue & 15];
    layer.metadata()[kLayerMetadataTextColor] = hex;
    layer.metadata()[kLayerMetadataTextBold] = style.bold ? "true" : "false";
    layer.metadata()[kLayerMetadataTextItalic] = style.italic ? "true" : "false";
    layer.metadata()[kPendingTextKey] = "1";
    layer.metadata()[kTextAnchorKey] = style.text_anchor;
    layer.metadata()[kTextBaselineXKey] = detail::format_number(baseline[0]);
    layer.metadata()[kTextBaselineYKey] = detail::format_number(baseline[1]);
    // Rough placement until the UI post-open pass renders the text and
    // repositions using real glyph metrics.
    layer.set_bounds(Rect{static_cast<std::int32_t>(std::lround(baseline[0])),
                          static_cast<std::int32_t>(std::lround(baseline[1] - font_size)), 1, 1});
    layer.set_opacity(static_cast<float>(std::clamp(style.opacity * style.fill_opacity * fill[3], 0.0, 1.0)));
    layer.set_blend_mode(detail::blend_mode_from_css(style.blend));
    layer.set_visible(!style.display_none && style.visible);
    return layer;
  }

  std::optional<Layer> import_image(const XmlNode& node, const Style& style, const Affine& parent_transform) {
    const auto* href = node.attribute("href");
    if (href == nullptr) {
      return std::nullopt;
    }
    const auto lower = lower_ascii(std::string_view(*href).substr(0, 64));
    if (!lower.starts_with("data:image/")) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "An external SVG image reference was skipped (only embedded data URIs import)"));
      return std::nullopt;
    }
    count_drawable();
    Affine local;
    if (const auto* transform_text = node.attribute("transform")) {
      local = parse_transform(*transform_text);
    }
    const auto transform = detail::multiply(parent_transform, local);
    const double x = number_or(node.attribute("x") != nullptr ? *node.attribute("x") : "0", 0.0);
    const double y = number_or(node.attribute("y") != nullptr ? *node.attribute("y") : "0", 0.0);
    const double width = number_or(node.attribute("width") != nullptr ? *node.attribute("width") : "0", 0.0);
    const double height = number_or(node.attribute("height") != nullptr ? *node.attribute("height") : "0", 0.0);
    if (width <= 0.0 || height <= 0.0) {
      return std::nullopt;
    }
    // Map both corners so the placement rect carries the transform's scale;
    // rotation/skew of images degrades to the axis-aligned box with a notice.
    const auto corner_a = detail::map_point(transform, x, y);
    const auto corner_b = detail::map_point(transform, x + width, y + height);
    if (std::abs(transform.b) > 1e-6 || std::abs(transform.c) > 1e-6) {
      notice(PATCHY_TRANSLATE_NOOP("QObject", "A rotated or skewed SVG image was imported axis-aligned"));
    }
    const auto left = static_cast<std::int32_t>(std::lround(std::min(corner_a[0], corner_b[0])));
    const auto top = static_cast<std::int32_t>(std::lround(std::min(corner_a[1], corner_b[1])));
    const auto right = static_cast<std::int32_t>(std::lround(std::max(corner_a[0], corner_b[0])));
    const auto bottom = static_cast<std::int32_t>(std::lround(std::max(corner_a[1], corner_b[1])));

    Layer layer(next_layer_id(), name_for(node, "Image"), LayerKind::Pixel);
    layer.metadata()[kPendingImageKey] = *href;
    layer.set_bounds(Rect{left, top, std::max(1, right - left), std::max(1, bottom - top)});
    layer.set_opacity(static_cast<float>(std::clamp(style.opacity, 0.0, 1.0)));
    layer.set_blend_mode(detail::blend_mode_from_css(style.blend));
    layer.set_visible(!style.display_none && style.visible);
    return layer;
  }

  // Should a <switch> child be taken? Conditional attributes must all pass;
  // absent attributes pass, requiredExtensions/-Features fail when present
  // (Patchy implements none), and systemLanguage passes on an English entry.
  static bool switch_child_selectable(const XmlNode& child) {
    if (child.attribute("requiredExtensions") != nullptr || child.attribute("requiredFeatures") != nullptr) {
      return false;
    }
    if (const auto* language = child.attribute("systemLanguage")) {
      return language->starts_with("en") || language->find(",en") != std::string::npos;
    }
    return true;
  }

  // Walks one container's children in document order and returns the layers
  // bottom-to-top (identical to both SVG paint order and Patchy's layers()
  // order, so no reversal happens anywhere).
  std::vector<Layer> import_children(const XmlNode& node, const Style& inherited, const Affine& parent_transform,
                                     int use_depth) {
    std::vector<Layer> layers;
    for (const auto& child : node.children) {
      if (child.is_text() || child.name == "defs" || child.name == "style" || child.name == "title" ||
          child.name == "desc" || child.name == "metadata" || child.name == "clipPath" || child.name == "mask" ||
          child.name == "linearGradient" || child.name == "radialGradient" || child.name == "pattern" ||
          child.name == "symbol" || child.name == "marker" || child.name == "filter" ||
          child.name == "foreignObject" || child.name.find(':') != std::string::npos) {
        continue;  // non-rendered/definition content and foreign-namespace elements
      }
      if (marker_depth > 0 && !charge_marker_content(child, child.name == "switch")) {
        break;  // the marker is discarded, and no more are drawn
      }
      const auto style = resolve_style(child, inherited, css);
      if (child.name == "switch") {
        for (const auto& candidate : child.children) {
          if (candidate.is_text() || !switch_child_selectable(candidate)) {
            continue;
          }
          XmlNode wrapper;
          wrapper.name = "g";
          wrapper.children.push_back(candidate);
          auto picked = import_children(wrapper, style, parent_transform, use_depth);
          std::move(picked.begin(), picked.end(), std::back_inserter(layers));
          break;
        }
        continue;
      }
      if (child.name == "use") {
        if (use_depth >= kMaximumUseDepth) {
          notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG <use> nesting is too deep; the deepest references were skipped"));
          continue;
        }
        const auto* href = child.attribute("href");
        if (href == nullptr || href->empty() || href->front() != '#') {
          notice(PATCHY_TRANSLATE_NOOP("QObject", "An SVG <use> without a local reference was skipped"));
          continue;
        }
        if (!use_stack.insert(*href).second) {
          notice(PATCHY_TRANSLATE_NOOP("QObject", "A cyclic SVG <use> reference was skipped"));
          continue;
        }
        constexpr std::size_t kMaximumUseExpansions = 20000;
        if (marker_depth == 0 && ++use_expansions > kMaximumUseExpansions) {
          if (use_expansions == kMaximumUseExpansions + 1) {
            notice(PATCHY_TRANSLATE_NOOP("QObject", "The SVG instantiates too many <use> references; the rest were skipped"));
          }
          use_stack.erase(*href);
          continue;
        }
        const auto found = ids.find(href->substr(1));
        if (found == ids.end()) {
          notice(PATCHY_TRANSLATE_NOOP("QObject", "An SVG <use> references a missing element"));
        } else if (marker_depth == 0 || charge_marker_content(*found->second, true)) {
          Affine placement{1, 0, 0, 1,
                           number_or(child.attribute("x") != nullptr ? *child.attribute("x") : "0", 0.0),
                           number_or(child.attribute("y") != nullptr ? *child.attribute("y") : "0", 0.0)};
          if (const auto* transform_text = child.attribute("transform")) {
            placement = detail::multiply(parse_transform(*transform_text), placement);
          }
          XmlNode wrapper;
          wrapper.name = "g";
          if (found->second->name == "symbol" || found->second->name == "svg") {
            // An instantiated symbol renders like a <g> (it never renders
            // directly); its viewBox scaling is not modeled.
            XmlNode instance = *found->second;
            instance.name = "g";
            if (instance.attribute("viewBox") != nullptr) {
              notice(PATCHY_TRANSLATE_NOOP("QObject", "An SVG symbol viewBox was ignored (contents placed unscaled)"));
            }
            wrapper.children.push_back(std::move(instance));
          } else {
            wrapper.children.push_back(*found->second);
          }
          const auto use_transform = detail::multiply(parent_transform, placement);
          // Inside a marker the <use> is the context of what it instantiates.
          const PaintContext context{style, PaintSpace{use_transform, std::nullopt, true}, paint_context, false};
          const auto* outer_context = paint_context;
          if (marker_depth > 0) {
            paint_context = &context;
          }
          auto cloned = import_children(wrapper, style, use_transform, use_depth + 1);
          paint_context = outer_context;
          std::move(cloned.begin(), cloned.end(), std::back_inserter(layers));
        }
        use_stack.erase(*href);
        continue;
      }
      if (child.name == "a") {
        // Links are transparent containers: children inline, no folder.
        auto nested = import_children(child, style, parent_transform, use_depth);
        std::move(nested.begin(), nested.end(), std::back_inserter(layers));
        continue;
      }
      if (child.name == "g" || child.name == "svg") {
        Affine local;
        if (const auto* transform_text = child.attribute("transform")) {
          local = parse_transform(*transform_text);
        }
        if (child.name == "svg") {
          // Nested <svg> viewports: honor x/y placement, skip inner viewBox.
          local = detail::multiply(local,
                                   Affine{1, 0, 0, 1,
                                          number_or(child.attribute("x") != nullptr ? *child.attribute("x") : "0", 0.0),
                                          number_or(child.attribute("y") != nullptr ? *child.attribute("y") : "0", 0.0)});
          if (child.attribute("viewBox") != nullptr) {
            notice(PATCHY_TRANSLATE_NOOP("QObject", "A nested SVG viewBox was ignored"));
          }
        }
        const auto child_transform = detail::multiply(parent_transform, local);
        auto nested = import_children(child, style, child_transform, use_depth);
        auto name = name_for(child, "Group");
        layers.push_back(make_element_folder(child, std::move(name), style, child_transform, std::move(nested)));
        continue;
      }
      std::optional<Layer> layer;
      if (child.name == "text") {
        layer = import_text(child, style, parent_transform);
      } else if (child.name == "image") {
        layer = import_image(child, style, parent_transform);
      } else {
        layer = import_marked_shape(child, style, parent_transform, use_depth);
        if (!layer.has_value()) {
          layer = import_shape(child, style, parent_transform);
        }
      }
      if (layer.has_value()) {
        layers.push_back(std::move(*layer));
        if (split_stroke_layer_.has_value()) {
          // The stroke half of a shape whose stroke outweighs its fill, above its fill.
          layers.push_back(std::move(*split_stroke_layer_));
          split_stroke_layer_.reset();
        }
      } else {
        static const std::set<std::string, std::less<>> kKnownDrawables = {
            "text", "image", "path", "rect", "circle", "ellipse", "line", "polygon", "polyline"};
        if (!kKnownDrawables.contains(child.name)) {
          notice("Unsupported SVG element <" + child.name + "> was skipped");
        }
      }
    }
    return layers;
  }

  Document run() {
    if (root.name != "svg") {
      throw std::runtime_error("Not an SVG document (root element is <" + root.name + ">)");
    }
    index_ids(root);
    int order = 0;
    collect_css_rules(root, css, order);

    // Canvas size: CSS pixels at 96/in for physical units (the print size
    // survives via 96 PPI); unitless/percent sizes fall back to the viewBox
    // at the untagged-import 72 PPI.
    bool physical = false;
    const auto parse_length = [&physical](const std::string* value) -> std::optional<double> {
      if (value == nullptr) {
        return std::nullopt;
      }
      const auto text = trimmed(*value);
      if (text.empty() || text.ends_with('%')) {
        return std::nullopt;
      }
      std::size_t split = 0;
      while (split < text.size() &&
             (text[split] == '+' || text[split] == '-' || text[split] == '.' || text[split] == 'e' ||
              text[split] == 'E' || (text[split] >= '0' && text[split] <= '9'))) {
        ++split;
      }
      double number = 0.0;
      if (!parse_double(text.substr(0, split), number)) {
        return std::nullopt;
      }
      const auto unit = lower_ascii(text.substr(split));
      constexpr double kCssPixelsPerInch = 96.0;
      if (unit.empty() || unit == "px") {
        return number;
      }
      if (unit == "in") {
        physical = true;
        return number * kCssPixelsPerInch;
      }
      if (unit == "cm") {
        physical = true;
        return number * kCssPixelsPerInch / 2.54;
      }
      if (unit == "mm") {
        physical = true;
        return number * kCssPixelsPerInch / 25.4;
      }
      if (unit == "pt") {
        physical = true;
        return number * kCssPixelsPerInch / 72.0;
      }
      if (unit == "pc") {
        physical = true;
        return number * kCssPixelsPerInch / 6.0;
      }
      return std::nullopt;  // em/ex and friends: fall through to the viewBox
    };
    const auto view = number_list(root.attribute("viewBox") != nullptr ? *root.attribute("viewBox") : "");
    auto width = parse_length(root.attribute("width"));
    auto height = parse_length(root.attribute("height"));
    if (!width.has_value() && view.size() == 4 && view[2] > 0.0) {
      width = view[2];
    }
    if (!height.has_value() && view.size() == 4 && view[3] > 0.0) {
      height = view[3];
    }
    if (!width.has_value() || !height.has_value() || *width <= 0.0 || *height <= 0.0) {
      // The CSS default replaced-element size.
      width = 300.0;
      height = 150.0;
      notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG has no usable width/height or viewBox; opened at 300 x 150"));
    }
    double scale_clamp = 1.0;
    if (*width > kMaximumCanvasSize || *height > kMaximumCanvasSize) {
      scale_clamp = std::min(kMaximumCanvasSize / *width, kMaximumCanvasSize / *height);
      *width *= scale_clamp;
      *height *= scale_clamp;
      notice(PATCHY_TRANSLATE_NOOP("QObject", "SVG canvas was scaled down to Patchy's 30000 px document limit"));
    }
    document = Document(std::max(1, static_cast<int>(std::lround(*width))),
                        std::max(1, static_cast<int>(std::lround(*height))), PixelFormat::rgba8());
    document.print_settings().horizontal_ppi = physical ? 96.0 : 72.0;
    document.print_settings().vertical_ppi = physical ? 96.0 : 72.0;
    canvas = Rect::from_size(document.width(), document.height());
    const bool has_view_box = view.size() == 4 && view[2] > 0.0 && view[3] > 0.0;
    user_viewport_width = has_view_box ? view[2] : *width / scale_clamp;
    user_viewport_height = has_view_box ? view[3] : *height / scale_clamp;

    // viewBox -> viewport mapping with the full preserveAspectRatio grammar
    // (default xMidYMid meet).
    Affine viewport{scale_clamp, 0, 0, scale_clamp, 0, 0};
    if (view.size() == 4 && view[2] > 0.0 && view[3] > 0.0) {
      viewport = view_box_transform(view, *width, *height, root.attribute("preserveAspectRatio"));
    }

    const Style root_style = resolve_style(root, Style{}, css);
    auto imported = import_children(root, root_style, viewport, 0);
    for (auto& layer : imported) {
      document.add_layer(std::move(layer));
    }
    if (!document.layers().empty()) {
      document.set_active_layer(document.layers().back().id());  // topmost, like a fresh Photoshop open
    }
    return std::move(document);
  }
};

// .svgz / gzip-compressed .svg (RFC 1952 member header + raw deflate body).
std::vector<std::uint8_t> maybe_inflate(std::span<const std::uint8_t> bytes) {
  if (bytes.size() < 2 || bytes[0] != 0x1F || bytes[1] != 0x8B) {
    return {bytes.begin(), bytes.end()};
  }
  if (bytes.size() < 18 || bytes[2] != 8) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "SVGZ gzip header is invalid"));
  }
  const auto flags = bytes[3];
  std::size_t position = 10;
  if ((flags & 0x04U) != 0) {  // FEXTRA
    if (position + 2 > bytes.size()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "SVGZ gzip header is truncated"));
    }
    const std::size_t extra = bytes[position] | (static_cast<std::size_t>(bytes[position + 1]) << 8);
    position += 2 + extra;
  }
  const auto skip_zero_terminated = [&] {
    while (position < bytes.size() && bytes[position] != 0) {
      ++position;
    }
    if (position >= bytes.size()) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "SVGZ gzip header is truncated"));
    }
    ++position;
  };
  if ((flags & 0x08U) != 0) {  // FNAME
    skip_zero_terminated();
  }
  if ((flags & 0x10U) != 0) {  // FCOMMENT
    skip_zero_terminated();
  }
  if ((flags & 0x02U) != 0) {  // FHCRC
    position += 2;
  }
  if (position + 8 > bytes.size()) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "SVGZ gzip data is truncated"));
  }
  std::size_t output_size = 0;
  void* output = tinfl_decompress_mem_to_heap(bytes.data() + position, bytes.size() - position - 8, &output_size, 0);
  if (output == nullptr) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "SVGZ data could not be decompressed"));
  }
  if (output_size > kMaximumInflatedBytes) {
    mz_free(output);
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "SVGZ data decompresses to an unreasonable size"));
  }
  std::vector<std::uint8_t> result(static_cast<std::uint8_t*>(output),
                                   static_cast<std::uint8_t*>(output) + output_size);
  mz_free(output);
  return result;
}

}  // namespace

Document DocumentIo::read(std::span<const std::uint8_t> bytes, std::vector<std::string>* notices) {
  const auto xml = maybe_inflate(bytes);
  const auto root = parse_xml(xml);
  Importer importer{root, notices};
  return importer.run();
}

VectorPath parse_svg_path_data(std::string_view data) {
  return parse_path_data(data);
}

const std::vector<std::string>& svg_extensions() {
  static const std::vector<std::string> extensions{".svg", ".svgz"};
  return extensions;
}

bool sniff(std::span<const std::uint8_t> bytes) noexcept {
  if (bytes.size() >= 2 && bytes[0] == 0x1F && bytes[1] == 0x8B) {
    return true;  // gzip: assume svgz (nothing else gzipped claims these extensions)
  }
  const auto limit = std::min<std::size_t>(bytes.size(), 512);
  const std::string_view prefix(reinterpret_cast<const char*>(bytes.data()), limit);
  return prefix.find("<svg") != std::string_view::npos || prefix.find("<?xml") != std::string_view::npos;
}

}  // namespace patchy::svg
