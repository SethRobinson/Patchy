// Text WRITE side of the PSD text codec: the Patchy text-runs metadata
// parse/serialize helpers, imported-text preview regeneration (Win32 GDI with
// the placeholder fallback), and the generated engine-data + TySh type-tool
// payload writers. Split out of psd_document_io.cpp as a pure move.

#include "psd/psd_document_io.hpp"
#include "psd/psd_io_internal.hpp"

#include "color/color_management.hpp"
#include "core/adjustment_layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/pattern_resource.hpp"
#include "core/smart_object.hpp"
#include "core/style_contour.hpp"
#include "core/text_warp.hpp"
#include "core/text_area.hpp"
#include "core/text_path.hpp"
#include "formats/acv_curves_io.hpp"
#include "psd/psd_binary.hpp"
#include "psd/psd_descriptor.hpp"
#include "psd/psd_filter_effects.hpp"
#include "psd/psd_layer_effects.hpp"
#include "psd/psd_patterns.hpp"
#include "psd/psd_smart_objects.hpp"
#include "psd/psd_text_kerning.hpp"
#include "render/compositor.hpp"
#include "support/string_utils.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iomanip>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwrite.h>
#include <wrl/client.h>
#endif

namespace patchy::psd {

namespace {
std::atomic<FontFaceNameResolver> font_face_name_resolver{nullptr};
}

void set_font_face_name_resolver(FontFaceNameResolver resolver) {
  font_face_name_resolver.store(resolver, std::memory_order_relaxed);
}

namespace {
// The PostScript name the GUI's font database has for the face (set_font_face_name_resolver), the
// way DirectWrite names a system font on Windows; nothing without a GUI or for a missing font.
std::optional<std::string> application_font_face_name(std::string_view family, std::string_view style,
                                                      bool bold, bool italic) {
  if (const auto resolver = font_face_name_resolver.load(std::memory_order_relaxed)) {
    if (auto name = resolver(family, style, bold, italic); name && !name->empty()) return name;
  }
  return std::nullopt;
}
}  // namespace

std::string family_name_for_photoshop_fallback(std::string_view family) {
  auto trimmed = family;
  while (!trimmed.empty() && trimmed.back() == ' ') trimmed.remove_suffix(1);
  if (!trimmed.empty() && trimmed.back() == ']') {
    if (const auto open = trimmed.rfind(" ["); open != std::string_view::npos && open > 0U) {
      trimmed = trimmed.substr(0, open);
      while (!trimmed.empty() && trimmed.back() == ' ') trimmed.remove_suffix(1);
    }
  }
  return trimmed.empty() ? std::string("Arial") : std::string(trimmed);
}

namespace {

int photoshop_justification_from_patchy_alignment(std::string_view alignment) {
  const auto lower = ascii_lower_copy(std::string(alignment));
  if (lower == "right") {
    return 1;
  }
  if (lower == "center") {
    return 2;
  }
  if (lower == "justify") {
    return 3;
  }
  if (lower == "justifyright") {
    return 4;
  }
  if (lower == "justifycenter") {
    return 5;
  }
  if (lower == "justifyall") {
    return 6;
  }
  return 0;
}

std::optional<std::string_view> layer_metadata_value(const Layer& layer, const char* key) {
  const auto found = layer.metadata().find(key);
  if (found == layer.metadata().end()) {
    return std::nullopt;
  }
  return std::string_view(found->second);
}

int parse_int_or(std::string_view text, int fallback) {
  const std::string copy(text);
  char* end = nullptr;
  const auto parsed = std::strtol(copy.c_str(), &end, 10);
  return end == copy.c_str() ? fallback : static_cast<int>(parsed);
}

std::optional<double> parse_double(std::string_view text) {
  const std::string copy(text);
  char* end = nullptr;
  const auto parsed = std::strtod(copy.c_str(), &end);
  if (end == copy.c_str() || !std::isfinite(parsed)) {
    return std::nullopt;
  }
  return parsed;
}

std::vector<std::string_view> split_tab_fields(std::string_view line) {
  std::vector<std::string_view> fields;
  std::size_t start = 0;
  while (start <= line.size()) {
    const auto tab = line.find('\t', start);
    if (tab == std::string_view::npos) {
      fields.push_back(line.substr(start));
      break;
    }
    fields.push_back(line.substr(start, tab - start));
    start = tab + 1U;
  }
  return fields;
}

}  // namespace

// Whether serialized runs carry layout data only a Photoshop import can produce (fixed leading
// or tracking; Patchy's own text UI cannot author either). Reopening a converted layer must
// restore the Photoshop layout marker even though its regenerated TySh is Patchy-signed, while
// reopened native text (auto-leading only) keeps native layout.
bool serialized_runs_have_photoshop_leading_signals(std::string_view runs_text) {
  std::size_t line_start = 0;
  while (line_start < runs_text.size()) {
    const auto line_end = runs_text.find('\n', line_start);
    const auto line = line_end == std::string_view::npos
                          ? runs_text.substr(line_start)
                          : runs_text.substr(line_start, line_end - line_start);
    line_start = line_end == std::string_view::npos ? runs_text.size() : line_end + 1U;
    const auto fields = split_tab_fields(line);
    if (fields.size() >= 8U && fields[7] != "auto") {
      if (const auto leading = parse_double(fields[7]);
          leading.has_value() && std::isfinite(*leading) && *leading > 0.0) {
        return true;
      }
    }
    if (fields.size() >= 9U) {
      if (const auto tracking = parse_double(fields[8]);
          tracking.has_value() && std::isfinite(*tracking) && std::abs(*tracking) > 0.0001) {
        return true;
      }
    }
    for (std::size_t scale_field = 9; scale_field <= 10 && scale_field < fields.size(); ++scale_field) {
      if (const auto scale = parse_double(fields[scale_field]);
          scale.has_value() && std::isfinite(*scale) && std::abs(*scale - 1.0) > 0.0001) {
        return true;
      }
    }
  }
  return false;
}

namespace {

std::vector<std::string_view> split_space_fields(std::string_view line) {
  std::vector<std::string_view> fields;
  std::size_t start = 0;
  while (start < line.size()) {
    while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start])) != 0) {
      ++start;
    }
    const auto end = line.find_first_of(" \t\r\n", start);
    if (end == std::string_view::npos) {
      if (start < line.size()) {
        fields.push_back(line.substr(start));
      }
      break;
    }
    if (end > start) {
      fields.push_back(line.substr(start, end - start));
    }
    start = end + 1U;
  }
  return fields;
}

}  // namespace

std::string serialize_text_bounds(const PsdTextBoundsD& bounds) {
  return serialize_double_array(std::array<double, 4>{bounds.left, bounds.top, bounds.right, bounds.bottom});
}

std::string serialize_int_array(const std::array<int, 4>& values) {
  std::string result;
  for (std::size_t index = 0; index < values.size(); ++index) {
    if (index > 0U) {
      result.push_back(' ');
    }
    result += std::to_string(values[index]);
  }
  return result;
}

namespace {

std::optional<std::array<double, 6>> parse_double_array6(std::string_view text) {
  const auto fields = split_space_fields(text);
  if (fields.size() < 6U) {
    return std::nullopt;
  }
  std::array<double, 6> values{};
  for (std::size_t index = 0; index < values.size(); ++index) {
    const auto parsed = parse_double(fields[index]);
    if (!parsed.has_value()) {
      return std::nullopt;
    }
    values[index] = *parsed;
  }
  return values;
}

std::optional<PsdTextBoundsD> parse_text_bounds_metadata(std::string_view text) {
  const auto fields = split_space_fields(text);
  if (fields.size() < 4U) {
    return std::nullopt;
  }
  std::array<double, 4> values{};
  for (std::size_t index = 0; index < values.size(); ++index) {
    const auto parsed = parse_double(fields[index]);
    if (!parsed.has_value()) {
      return std::nullopt;
    }
    values[index] = *parsed;
  }
  return PsdTextBoundsD{values[0], values[1], values[2], values[3]};
}

std::optional<std::array<int, 4>> parse_int_array4(std::string_view text) {
  const auto fields = split_space_fields(text);
  if (fields.size() < 4U) {
    return std::nullopt;
  }
  std::array<int, 4> values{};
  for (std::size_t index = 0; index < values.size(); ++index) {
    values[index] = parse_int_or(fields[index], 0);
  }
  return values;
}

PsdTextStyleRun fallback_text_run_from_metadata(const Layer& layer) {
  PsdTextStyleRun fallback;
  if (const auto family = layer_metadata_value(layer, kLayerMetadataTextFont);
      family.has_value() && !family->empty() && ascii_lower_copy(std::string(*family)) != "psd text") {
    fallback.family = std::string(*family);
  }
  if (const auto size = layer_metadata_value(layer, kLayerMetadataTextSize); size.has_value()) {
    fallback.size = std::clamp(static_cast<double>(parse_int_or(*size, static_cast<int>(std::lround(fallback.size)))),
                               1.0, static_cast<double>(kMaxTextSizePixels));
  }
  if (const auto color = layer_metadata_value(layer, kLayerMetadataTextColor); color.has_value()) {
    fallback.color = rgb_color_from_hex(*color).value_or(fallback.color);
  }
  fallback.bold = layer_metadata_value(layer, kLayerMetadataTextBold).value_or(std::string_view{}) == "true";
  fallback.italic = layer_metadata_value(layer, kLayerMetadataTextItalic).value_or(std::string_view{}) == "true";
  return fallback;
}

// The version header of a runs list ("v1" .. "v9"; any later "vN" too, so an older build skips a
// newer header instead of reading it as a run).
bool is_text_runs_version_line(std::string_view line) {
  if (line.size() < 2U || line.front() != 'v') {
    return false;
  }
  return std::all_of(line.begin() + 1, line.end(), [](char ch) { return ch >= '0' && ch <= '9'; });
}

std::vector<PsdTextStyleRun> parse_patchy_text_runs_metadata(std::string_view runs_text,
                                                             std::string_view plain_text,
                                                             const PsdTextStyleRun& fallback) {
  std::vector<PsdTextStyleRun> runs;
  const auto text_length = static_cast<int>(utf8_to_utf16(plain_text).size());
  std::size_t line_start = 0;
  while (line_start < runs_text.size()) {
    const auto line_end = runs_text.find('\n', line_start);
    auto line = line_end == std::string_view::npos ? runs_text.substr(line_start)
                                                   : runs_text.substr(line_start, line_end - line_start);
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }
    line_start = line_end == std::string_view::npos ? runs_text.size() : line_end + 1U;
    if (line.empty() || is_text_runs_version_line(line)) {
      continue;
    }

    const auto fields = split_tab_fields(line);
    if (fields.size() < 7U) {
      continue;
    }
    PsdTextStyleRun run = fallback;
    run.start = std::clamp(parse_int_or(fields[0], 0), 0, std::max(0, text_length));
    run.length = std::max(0, parse_int_or(fields[1], 0));
    run.size = std::clamp(parse_double(fields[2]).value_or(fallback.size), 1.0,
                          static_cast<double>(kMaxTextSizePixels));
    run.bold = parse_int_or(fields[3], fallback.bold ? 1 : 0) != 0;
    run.italic = parse_int_or(fields[4], fallback.italic ? 1 : 0) != 0;
    if (auto color = rgb_color_from_hex(fields[5]); color.has_value()) {
      run.color = *color;
    }
    run.family = percent_decode(fields[6]);
    if (run.family.empty() || ascii_lower_copy(run.family) == "psd text") {
      run.family = fallback.family;
    }
    if (fields.size() >= 8U) {
      if (fields[7] == "auto") {
        run.auto_leading = true;
        run.leading.reset();
      } else if (const auto leading = parse_double(fields[7]); leading.has_value() && std::isfinite(*leading) &&
                                                               *leading > 0.0) {
        run.leading = *leading;
      }
    }
    if (fields.size() >= 9U) {
      if (const auto tracking = parse_double(fields[8]);
          tracking.has_value() && std::isfinite(*tracking) && std::abs(*tracking) < 10000.0) {
        run.tracking = *tracking;
      }
    }
    if (fields.size() >= 10U) {
      if (const auto scale = parse_double(fields[9]);
          scale.has_value() && std::isfinite(*scale) && *scale > 0.01 && *scale < 100.0) {
        run.horizontal_scale = *scale;
      }
    }
    if (fields.size() >= 11U) {
      if (const auto scale = parse_double(fields[10]);
          scale.has_value() && std::isfinite(*scale) && *scale > 0.01 && *scale < 100.0) {
        run.vertical_scale = *scale;
      }
    }
    if (fields.size() >= 12U) {
      run.faux_bold = parse_int_or(fields[11], fallback.faux_bold ? 1 : 0) != 0;
    }
    if (fields.size() >= 13U) {
      run.style = percent_decode(fields[12]);
    }
    if (fields.size() >= 14U) {
      run.faux_italic = parse_int_or(fields[13], fallback.faux_italic ? 1 : 0) != 0;
    }
    if (fields.size() >= 15U) {
      run.baseline_direction = parse_int_or(fields[14], 0) == 2 ? 2 : 0;
    }
    if (fields.size() >= 16U) {
      if (const auto shift = parse_double(fields[15]);
          shift.has_value() && std::isfinite(*shift) && std::abs(*shift) < 100000.0) {
        run.baseline_shift = *shift;
      }
    }
    if (fields.size() >= 17U) {
      parse_text_run_character_styles(fields[16], run);
    }
    if (run.length <= 0 || run.start >= text_length) {
      continue;
    }
    run.length = std::min(run.length, text_length - run.start);
    runs.push_back(std::move(run));
  }

  std::sort(runs.begin(), runs.end(), [](const PsdTextStyleRun& lhs, const PsdTextStyleRun& rhs) {
    return lhs.start < rhs.start;
  });
  if (runs.empty() && text_length > 0) {
    auto run = fallback;
    run.start = 0;
    run.length = text_length;
    runs.push_back(std::move(run));
  } else if (!runs.empty()) {
    const auto covered = runs.back().start + runs.back().length;
    if (covered < text_length) {
      auto run = fallback;
      run.start = covered;
      run.length = text_length - covered;
      runs.push_back(std::move(run));
    }
  }
  return runs;
}

std::vector<PsdTextParagraphRun> paragraph_runs_from_text_line_breaks(std::string_view text, int justification) {
  std::vector<PsdTextParagraphRun> runs;
  const auto text_length = static_cast<int>(utf8_to_utf16(text).size());
  if (text_length <= 0) {
    runs.push_back(PsdTextParagraphRun{.start = 0, .length = 1,
                                       .justification = justification, .direction = {}, .list = {}});
    return runs;
  }

  int start_units = 0;
  std::size_t segment_start = 0;
  for (std::size_t index = 0; index < text.size(); ++index) {
    if (text[index] != '\n') {
      continue;
    }
    const auto segment = text.substr(segment_start, index + 1U - segment_start);
    const auto length = static_cast<int>(utf8_to_utf16(segment).size());
    if (length > 0) {
      runs.push_back(PsdTextParagraphRun{.start = start_units, .length = length,
                                         .justification = justification, .direction = {}, .list = {}});
      start_units += length;
    }
    segment_start = index + 1U;
  }

  if (segment_start < text.size()) {
    const auto length = static_cast<int>(utf8_to_utf16(text.substr(segment_start)).size());
    if (length > 0) {
      runs.push_back(PsdTextParagraphRun{.start = start_units, .length = length,
                                         .justification = justification, .direction = {}, .list = {}});
    }
  }
  if (runs.empty()) {
    runs.push_back(PsdTextParagraphRun{.start = 0, .length = text_length,
                                       .justification = justification, .direction = {}, .list = {}});
  }
  return runs;
}

std::vector<PsdTextStyleRun> split_single_style_run_on_line_breaks(std::vector<PsdTextStyleRun> runs,
                                                                   std::string_view text) {
  if (text.find('\n') == std::string_view::npos || runs.size() != 1U) {
    return runs;
  }
  const auto text_length = static_cast<int>(utf8_to_utf16(text).size());
  if (text_length <= 0 || runs.front().start != 0 || runs.front().length < text_length) {
    return runs;
  }

  const auto line_runs = paragraph_runs_from_text_line_breaks(text, 0);
  if (line_runs.size() <= 1U) {
    return runs;
  }

  std::vector<PsdTextStyleRun> split_runs;
  split_runs.reserve(line_runs.size());
  for (const auto& line : line_runs) {
    auto run = runs.front();
    run.start = line.start;
    run.length = line.length;
    split_runs.push_back(std::move(run));
  }
  return split_runs;
}

std::vector<PsdTextStyleRun> text_runs_for_layer(const Layer& layer, std::string_view text) {
  const auto fallback = fallback_text_run_from_metadata(layer);
  if (const auto runs = layer_metadata_value(layer, kLayerMetadataTextRuns); runs.has_value()) {
    return split_single_style_run_on_line_breaks(parse_patchy_text_runs_metadata(*runs, text, fallback), text);
  }
  return split_single_style_run_on_line_breaks(parse_patchy_text_runs_metadata({}, text, fallback), text);
}

std::vector<PsdTextParagraphRun> parse_patchy_paragraph_runs_metadata(std::string_view runs_text,
                                                                      std::string_view plain_text) {
  std::vector<PsdTextParagraphRun> runs;
  const auto text_length = static_cast<int>(utf8_to_utf16(plain_text).size());
  std::size_t line_start = 0;
  while (line_start < runs_text.size()) {
    const auto line_end = runs_text.find('\n', line_start);
    auto line = line_end == std::string_view::npos ? runs_text.substr(line_start)
                                                   : runs_text.substr(line_start, line_end - line_start);
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }
    line_start = line_end == std::string_view::npos ? runs_text.size() : line_end + 1U;
    if (line.empty() || is_text_runs_version_line(line)) {
      continue;
    }
    const auto fields = split_tab_fields(line);
    if (fields.size() < 3U) {
      continue;
    }
    PsdTextParagraphRun run;
    run.start = std::clamp(parse_int_or(fields[0], 0), 0, std::max(0, text_length));
    run.length = std::max(0, parse_int_or(fields[1], 0));
    run.justification = photoshop_justification_from_patchy_alignment(fields[2]);
    if (fields.size() >= 8U) {
      run.first_line_indent = parse_double(fields[3]).value_or(0.0);
      run.start_indent = parse_double(fields[4]).value_or(0.0);
      run.end_indent = parse_double(fields[5]).value_or(0.0);
      run.space_before = parse_double(fields[6]).value_or(0.0);
      run.space_after = parse_double(fields[7]).value_or(0.0);
    }
    if (fields.size() >= 9U) {
      if (const auto fraction = parse_double(fields[8]);
          fraction.has_value() && std::isfinite(*fraction) && *fraction > 0.01 && *fraction < 10.0) {
        run.auto_leading_fraction = *fraction;
      }
    }
    if (fields.size() >= 10U && (fields[9] == "ltr" || fields[9] == "rtl")) {
      run.direction = std::string(fields[9]);
    }
    if (fields.size() >= 11U) {
      run.composer = std::clamp(parse_int_or(fields[10], 1), 0, 2);
    }
    if (fields.size() >= 12U) {
      parse_paragraph_run_settings(fields[11], run);
    }
    // A last list item without a letter: Photoshop draws its marker too.
    const bool empty_last_item =
        run.start == text_length && !run.list.none() && !plain_text.empty() && plain_text.back() == '\n';
    if ((run.length <= 0 || run.start >= text_length) && !empty_last_item) {
      continue;
    }
    run.length = std::min(run.length, text_length - run.start);
    runs.push_back(run);
  }
  std::sort(runs.begin(), runs.end(), [](const PsdTextParagraphRun& lhs, const PsdTextParagraphRun& rhs) {
    return lhs.start < rhs.start;
  });
  if (runs.empty()) {
    runs.push_back(PsdTextParagraphRun{.start = 0, .length = std::max(1, text_length),
                                       .justification = 0, .direction = {}, .list = {}});
  }
  return runs;
}

std::vector<PsdTextParagraphRun> paragraph_runs_for_layer(const Layer& layer, std::string_view text) {
  std::vector<PsdTextParagraphRun> parsed;
  if (const auto runs = layer_metadata_value(layer, kLayerMetadataTextParagraphRuns); runs.has_value()) {
    parsed = parse_patchy_paragraph_runs_metadata(*runs, text);
  } else {
    parsed = parse_patchy_paragraph_runs_metadata({}, text);
  }
  if (text.find('\n') != std::string_view::npos && parsed.size() == 1U) {
    const auto text_length = static_cast<int>(utf8_to_utf16(text).size());
    const auto& run = parsed.front();
    if (text_length > 0 && run.start == 0 && run.length >= text_length) {
      auto split = paragraph_runs_from_text_line_breaks(text, run.justification);
      for (auto& paragraph : split) {
        paragraph.composer = run.composer;
        copy_paragraph_run_settings(run, paragraph);
      }
      return split;
    }
  }
  return parsed;
}

PsdTextStyleRun imported_text_fallback_run(const LayerRecord& record) {
  PsdTextStyleRun fallback;
  if (record.text_font.has_value() && !record.text_font->empty() &&
      ascii_lower_copy(*record.text_font) != "psd text") {
    fallback.family = *record.text_font;
  }
  fallback.size = std::clamp(static_cast<double>(record.text_size.value_or(static_cast<int>(std::lround(fallback.size)))),
                             1.0, static_cast<double>(kMaxTextSizePixels));
  fallback.color = record.text_color.value_or(fallback.color);
  fallback.bold = record.text_bold.value_or(false);
  fallback.italic = record.text_italic.value_or(false);
  return fallback;
}

PsdTextStyleRun imported_text_primary_run(const LayerRecord& record) {
  auto fallback = imported_text_fallback_run(record);
  if (!record.text.has_value()) {
    return fallback;
  }
  if (record.text_runs.has_value()) {
    auto runs = parse_patchy_text_runs_metadata(*record.text_runs, *record.text, fallback);
    if (!runs.empty()) {
      return runs.front();
    }
  }
  return fallback;
}

#ifdef _WIN32

int imported_text_primary_justification(const LayerRecord& record) {
  if (!record.text.has_value() || !record.text_paragraph_runs.has_value()) {
    return 0;
  }
  const auto runs = parse_patchy_paragraph_runs_metadata(*record.text_paragraph_runs, *record.text);
  return runs.empty() ? 0 : runs.front().justification;
}

#endif

bool layer_style_has_regeneratable_outer_text_effect(const LayerStyle& style) noexcept {
  if (!style.effects_visible || style.empty()) {
    return false;
  }
  for (const auto& shadow : style.drop_shadows) {
    // A continuous (long) shadow is Patchy-only, so Photoshop's own preview
    // never matches it either.
    if (shadow.enabled && shadow.opacity > 0.0F &&
        (shadow.continuous || shadow.size >= 64.0F || (shadow.size >= 32.0F && shadow.distance >= 16.0F))) {
      return true;
    }
  }
  for (const auto& glow : style.outer_glows) {
    if (glow.enabled && glow.opacity > 0.0F && glow.size >= 64.0F) {
      return true;
    }
  }
  return false;
}

bool psd_text_preview_lacks_declared_fill_color(const PixelBuffer& pixels, const std::vector<RgbColor>& fills) {
  if (fills.empty() || pixels.empty() || pixels.format().bit_depth != BitDepth::UInt8 ||
      pixels.format().channels < 4) {
    return false;
  }

  std::uint64_t visible = 0;
  std::uint64_t fill_like = 0;
  const auto channels = static_cast<std::size_t>(pixels.format().channels);
  for (std::size_t offset = 0; offset + 3U < pixels.data().size(); offset += channels) {
    if (pixels.data()[offset + 3U] <= 16U) {
      continue;
    }
    ++visible;
    for (const auto& fill : fills) {
      const auto red_delta = std::abs(static_cast<int>(pixels.data()[offset]) - static_cast<int>(fill.red));
      const auto green_delta = std::abs(static_cast<int>(pixels.data()[offset + 1U]) - static_cast<int>(fill.green));
      const auto blue_delta = std::abs(static_cast<int>(pixels.data()[offset + 2U]) - static_cast<int>(fill.blue));
      if (std::max({red_delta, green_delta, blue_delta}) <= 18 && red_delta + green_delta + blue_delta <= 44) {
        ++fill_like;
        break;
      }
    }
  }

  return visible >= 256U && fill_like * 8U < visible;
}

// Every fill color the type layer's style runs declare (primary run first). The
// pollution check must accept ANY of them: multi-colored text is still a clean
// text-only raster.
std::vector<RgbColor> imported_text_declared_fill_colors(const LayerRecord& record) {
  std::vector<RgbColor> colors;
  const auto append_unique = [&colors](RgbColor color) {
    const auto exists = std::any_of(colors.begin(), colors.end(), [color](RgbColor existing) {
      return existing.red == color.red && existing.green == color.green && existing.blue == color.blue;
    });
    if (!exists) {
      colors.push_back(color);
    }
  };
  append_unique(imported_text_primary_run(record).color);
  if (record.text.has_value() && record.text_runs.has_value()) {
    const auto fallback = imported_text_fallback_run(record);
    for (const auto& run : parse_patchy_text_runs_metadata(*record.text_runs, *record.text, fallback)) {
      append_unique(run.color);
    }
  }
  return colors;
}

}  // namespace

bool should_regenerate_imported_text_preview(const LayerRecord& record, const PixelBuffer& pixels) {
  if (!record.text.has_value() || !record.text_source_block.has_value() || !has_visible_alpha(pixels)) {
    return false;
  }
  // Warped imports keep Photoshop's raster: the GDI regeneration path renders
  // unwarped glyphs and would flatten the warp out of the preview.
  if (record.text_geometry.has_value() && record.text_geometry->warp.has_value()) {
    return false;
  }
  if (!layer_style_has_regeneratable_outer_text_effect(record.layer_style)) {
    return false;
  }
  // Patchy-authored type blocks re-render losslessly (Patchy's own engine rendered
  // them in the first place), so a big outer effect always gets a clean glyph matte.
  if (record.text_geometry.has_value() && record.text_patchy_generated_type_block) {
    return true;
  }
  // Photoshop-authored type layers keep Photoshop's raster until the text is edited,
  // matching Photoshop's own missing-font behavior: regenerating here substitutes
  // fonts (and reflows the wrap) before the user touches the layer. Regenerate only
  // when the stored preview is visibly NOT the declared text fill -- baked-in effect
  // pixels that would corrupt the live outer-effect contour.
  return psd_text_preview_lacks_declared_fill_color(pixels, imported_text_declared_fill_colors(record));
}

namespace {

#ifdef _WIN32

struct RectD {
  double left{0.0};
  double top{0.0};
  double right{0.0};
  double bottom{0.0};
};

std::optional<RectD> transformed_text_bounds(const PsdTextGeometry& geometry, const PsdTextBoundsD& bounds) {
  const auto map_point = [&geometry](double x, double y) {
    return std::array<double, 2>{geometry.transform[0] * x + geometry.transform[2] * y + geometry.transform[4],
                                 geometry.transform[1] * x + geometry.transform[3] * y + geometry.transform[5]};
  };
  const std::array<std::array<double, 2>, 4> points = {
      map_point(bounds.left, bounds.top),
      map_point(bounds.right, bounds.top),
      map_point(bounds.right, bounds.bottom),
      map_point(bounds.left, bounds.bottom),
  };
  auto min_x = points.front()[0];
  auto max_x = points.front()[0];
  auto min_y = points.front()[1];
  auto max_y = points.front()[1];
  for (const auto& point : points) {
    min_x = std::min(min_x, point[0]);
    max_x = std::max(max_x, point[0]);
    min_y = std::min(min_y, point[1]);
    max_y = std::max(max_y, point[1]);
  }
  if (!std::isfinite(min_x) || !std::isfinite(max_x) || !std::isfinite(min_y) || !std::isfinite(max_y) ||
      max_x <= min_x || max_y <= min_y) {
    return std::nullopt;
  }
  return RectD{min_x, min_y, max_x, max_y};
}

// Vertical scale of the TySh transform: Photoshop's engine font size maps to rendered pixels
// through the transform's y column, so this (not an x/y average) scales font sizes and leading.
double imported_text_transform_scale(const LayerRecord& record) noexcept {
  if (!record.text_geometry.has_value()) {
    return 1.0;
  }
  const auto& transform = record.text_geometry->transform;
  const auto scale = std::hypot(transform[2], transform[3]);
  return std::isfinite(scale) && scale > 0.01 ? scale : 1.0;
}

Rect imported_text_draw_rect(const LayerRecord& record, int width, int height) {
  if (record.text_geometry.has_value()) {
    const auto& geometry = *record.text_geometry;
    const auto source_bounds = record.text_box.has_value() ? geometry.box_bounds : geometry.bounding_box;
    if (const auto transformed = transformed_text_bounds(geometry, source_bounds); transformed.has_value()) {
      Rect rect{static_cast<std::int32_t>(std::floor(transformed->left - record.bounds.x)),
                static_cast<std::int32_t>(std::floor(transformed->top - record.bounds.y)),
                static_cast<std::int32_t>(std::ceil(transformed->right - transformed->left)),
                static_cast<std::int32_t>(std::ceil(transformed->bottom - transformed->top))};
      if (rect.width > 0 && rect.height > 0 && rect.x < width && rect.y < height &&
          rect.x + rect.width > 0 && rect.y + rect.height > 0) {
        return rect;
      }
    }
  }

  if (record.text_box.has_value()) {
    const auto box_width = std::clamp(record.text_box->width, 1, std::max(1, width));
    const auto box_height = std::clamp(record.text_box->height, 1, std::max(1, height));
    return Rect{(width - box_width) / 2, (height - box_height) / 2, box_width, box_height};
  }
  return Rect{0, 0, std::max(1, width), std::max(1, height)};
}

std::wstring windows_text_line_breaks(std::wstring text) {
  std::wstring normalized;
  normalized.reserve(text.size() + 8U);
  for (std::size_t index = 0; index < text.size(); ++index) {
    if (text[index] == L'\x2028') {  // kTextListLineBreak
      normalized += L"\r\n";
      continue;
    }
    if (text[index] == L'\n' && (index == 0U || text[index - 1U] != L'\r')) {
      normalized.push_back(L'\r');
    }
    normalized.push_back(text[index]);
  }
  return normalized;
}

#endif

}  // namespace

std::optional<PixelBuffer> render_regenerated_imported_text_pixels(const LayerRecord& record,
                                                                   std::int32_t width,
                                                                   std::int32_t height) {
  if (!record.text.has_value() || record.text->empty() || width <= 0 || height <= 0) {
    return std::nullopt;
  }

  const auto run = imported_text_primary_run(record);

#ifdef _WIN32
  const auto font_size =
      std::clamp(static_cast<int>(std::lround(static_cast<double>(run.size) * imported_text_transform_scale(record))),
                 1, kMaxTextSizePixels);
  const auto draw_rect = imported_text_draw_rect(record, width, height);
  const auto boxed = record.text_box.has_value();
  const auto justification = imported_text_primary_justification(record);

  const auto wide_text = windows_text_line_breaks(wide_from_utf8(*record.text));
  if (wide_text.empty()) {
    return std::nullopt;
  }

  HDC memory_dc = CreateCompatibleDC(nullptr);
  if (memory_dc == nullptr) {
    return std::nullopt;
  }

  BITMAPINFO bitmap_info{};
  bitmap_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bitmap_info.bmiHeader.biWidth = width;
  bitmap_info.bmiHeader.biHeight = -height;
  bitmap_info.bmiHeader.biPlanes = 1;
  bitmap_info.bmiHeader.biBitCount = 32;
  bitmap_info.bmiHeader.biCompression = BI_RGB;

  void* bitmap_bits = nullptr;
  HBITMAP bitmap = CreateDIBSection(memory_dc, &bitmap_info, DIB_RGB_COLORS, &bitmap_bits, nullptr, 0);
  if (bitmap == nullptr || bitmap_bits == nullptr) {
    if (bitmap != nullptr) {
      DeleteObject(bitmap);
    }
    DeleteDC(memory_dc);
    return std::nullopt;
  }

  const auto wide_family =
      wide_from_utf8(run.family.empty() ? std::string_view("Arial") : std::string_view(run.family));
  LOGFONTW log_font{};
  log_font.lfHeight = -std::max(1, font_size);
  log_font.lfWeight = run.bold ? FW_BOLD : FW_NORMAL;
  log_font.lfItalic = run.italic ? TRUE : FALSE;
  log_font.lfCharSet = DEFAULT_CHARSET;
  log_font.lfQuality = record.text_anti_alias.value_or(4) <= 0 ? NONANTIALIASED_QUALITY : ANTIALIASED_QUALITY;
  const auto family_length = std::min<std::size_t>(wide_family.size(), LF_FACESIZE - 1U);
  for (std::size_t index = 0; index < family_length; ++index) {
    log_font.lfFaceName[index] = wide_family[index];
  }
  if (family_length == 0U) {
    const std::wstring fallback_family = L"Arial";
    for (std::size_t index = 0; index < fallback_family.size() && index < LF_FACESIZE - 1U; ++index) {
      log_font.lfFaceName[index] = fallback_family[index];
    }
  }

  HFONT font = CreateFontIndirectW(&log_font);
  if (font == nullptr) {
    DeleteObject(bitmap);
    DeleteDC(memory_dc);
    return std::nullopt;
  }

  const auto old_bitmap = SelectObject(memory_dc, bitmap);
  const auto old_font = SelectObject(memory_dc, font);
  const RECT full_rect{0, 0, width, height};
  HBRUSH black = CreateSolidBrush(RGB(0, 0, 0));
  FillRect(memory_dc, &full_rect, black);
  DeleteObject(black);
  SetBkMode(memory_dc, TRANSPARENT);
  SetTextColor(memory_dc, RGB(255, 255, 255));

  RECT text_rect{draw_rect.x, draw_rect.y, draw_rect.x + draw_rect.width, draw_rect.y + draw_rect.height};
  UINT flags = DT_NOPREFIX;
  if (boxed) {
    flags |= DT_WORDBREAK | DT_EDITCONTROL;
  } else {
    flags |= DT_NOCLIP;
  }
  if (justification == 1) {
    flags |= DT_RIGHT;
  } else if (justification == 2) {
    flags |= DT_CENTER;
  } else {
    flags |= DT_LEFT;
  }
  DrawTextW(memory_dc, wide_text.data(), static_cast<int>(std::min<std::size_t>(wide_text.size(), INT_MAX)),
            &text_rect, flags);

  PixelBuffer pixels(width, height, PixelFormat::rgba8());
  pixels.clear(0);
  const auto* source = static_cast<const std::uint8_t*>(bitmap_bits);
  bool has_alpha = false;
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      const auto source_offset =
          (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4U;
      auto alpha = std::max({source[source_offset], source[source_offset + 1U], source[source_offset + 2U]});
      if (record.text_anti_alias.value_or(4) <= 0) {
        alpha = alpha >= 128U ? 255U : 0U;
      }
      if (alpha == 0U) {
        continue;
      }
      auto* target = pixels.pixel(x, y);
      target[0] = run.color.red;
      target[1] = run.color.green;
      target[2] = run.color.blue;
      target[3] = alpha;
      has_alpha = true;
    }
  }

  SelectObject(memory_dc, old_font);
  SelectObject(memory_dc, old_bitmap);
  DeleteObject(font);
  DeleteObject(bitmap);
  DeleteDC(memory_dc);
  return has_alpha ? std::optional<PixelBuffer>(std::move(pixels)) : std::nullopt;
#else
  auto pixels = render_placeholder_text(*record.text, width, height);
  const auto fill = run.color;
  for (std::int32_t y = 0; y < pixels.height(); ++y) {
    for (std::int32_t x = 0; x < pixels.width(); ++x) {
      auto* pixel = pixels.pixel(x, y);
      if (pixel[3] == 0U) {
        continue;
      }
      pixel[0] = fill.red;
      pixel[1] = fill.green;
      pixel[2] = fill.blue;
    }
  }
  return pixels;
#endif
}

namespace {

// Leaves a text it has made alone.
std::string photoshop_engine_text(std::string_view text) {
  std::string converted(text);
  for (auto& ch : converted) {
    if (ch == '\n') {
      ch = '\r';
    }
  }
  for (auto found = converted.find(kTextListLineBreak); found != std::string::npos;
       found = converted.find(kTextListLineBreak, found + 1U)) {
    converted.replace(found, kTextListLineBreak.size(), 1U, '\x03');
  }
  if (converted.empty() || (converted.back() != '\r' && converted.back() != '\n')) {
    converted.push_back('\r');
  }
  return converted;
}

std::string engine_escaped_utf16_string(std::string_view text) {
  std::string escaped = "(";
  const auto append_byte = [&escaped](std::uint8_t byte) {
    if (byte == '(' || byte == ')' || byte == '\\') {
      escaped.push_back('\\');
      escaped.push_back(static_cast<char>(byte));
    } else {
      escaped.push_back(static_cast<char>(byte));
    }
  };

  append_byte(0xFEU);
  append_byte(0xFFU);
  for (const auto unit : utf8_to_utf16(text)) {
    append_byte(static_cast<std::uint8_t>((unit >> 8U) & 0xFFU));
    append_byte(static_cast<std::uint8_t>(unit & 0xFFU));
  }
  escaped.push_back(')');
  return escaped;
}

std::vector<std::uint8_t> utf16be_text_bytes(std::string_view text) {
  std::vector<std::uint8_t> bytes;
  for (const auto unit : utf8_to_utf16(text)) {
    bytes.push_back(static_cast<std::uint8_t>((unit >> 8U) & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>(unit & 0xFFU));
  }
  return bytes;
}

bool replace_all_bytes(std::vector<std::uint8_t>& bytes, std::span<const std::uint8_t> old_value,
                       std::span<const std::uint8_t> new_value) {
  if (old_value.empty() || old_value.size() != new_value.size()) {
    return false;
  }
  bool replaced = false;
  auto search_start = bytes.begin();
  while (search_start != bytes.end()) {
    const auto found = std::search(search_start, bytes.end(), old_value.begin(), old_value.end());
    if (found == bytes.end()) {
      break;
    }
    std::copy(new_value.begin(), new_value.end(), found);
    search_start = found + static_cast<std::ptrdiff_t>(new_value.size());
    replaced = true;
  }
  return replaced;
}

std::optional<std::vector<std::uint8_t>> photoshop_type_tool_payload_from_template(const Layer& layer,
                                                                                   std::string_view new_text) {
  if (layer.metadata().contains(kLayerMetadataPsdTextDynamic)) {
    // Its text holds Photoshop's own line breaks, which the file's record does not
    // (dynamic_type_tool_payload_for_layer writes that record back).
    return std::nullopt;
  }
  const auto source_block = layer_metadata_value(layer, kLayerMetadataTextSourceBlock);
  if (!source_block.has_value() || (*source_block != "TySh" && *source_block != "tySh")) {
    return std::nullopt;
  }
  for (const auto& block : layer.unknown_psd_blocks()) {
    if (block.key != "TySh" && block.key != "tySh") {
      continue;
    }
    const auto old_text = extract_engine_data_text(block.payload, text_layer_has_contour(layer));
    if (!old_text.has_value()) {
      continue;
    }
    if (*old_text == new_text && old_text->find("\xEF\xBF\xBD") != std::string::npos) {
      // U+FFFD stands for half a surrogate pair, whose own unit is in the record: nothing to replace.
      return block.payload;
    }
    const auto old_engine_text = photoshop_engine_text(*old_text);
    const auto new_engine_text = photoshop_engine_text(new_text);
    const auto old_units = utf8_to_utf16(old_engine_text);
    const auto new_units = utf8_to_utf16(new_engine_text);
    if (old_units.empty() || old_units.size() != new_units.size()) {
      continue;
    }
    auto payload = block.payload;
    const auto old_bytes = utf16be_text_bytes(old_engine_text);
    const auto new_bytes = utf16be_text_bytes(new_engine_text);
    if (replace_all_bytes(payload, old_bytes, new_bytes)) {
      return payload;
    }
  }
  return std::nullopt;
}

bool text_transform_overrides_psd_template(const Layer& layer) {
  const auto patchy_transform = layer_metadata_value(layer, kLayerMetadataTextTransform);
  if (!patchy_transform.has_value()) {
    return false;
  }
  const auto parsed_patchy = parse_double_array6(*patchy_transform);
  if (!parsed_patchy.has_value()) {
    return false;
  }
  const auto psd_transform = layer_metadata_value(layer, kLayerMetadataPsdTextTransform);
  if (!psd_transform.has_value()) {
    return true;
  }
  const auto parsed_psd = parse_double_array6(*psd_transform);
  if (!parsed_psd.has_value()) {
    return true;
  }
  for (std::size_t i = 0; i < parsed_patchy->size(); ++i) {
    if (std::abs((*parsed_patchy)[i] - (*parsed_psd)[i]) > 0.000001) {
      return true;
    }
  }
  return false;
}

bool layer_has_photoshop_text_source(const Layer& layer) {
  const auto source_block = layer_metadata_value(layer, kLayerMetadataTextSourceBlock);
  return source_block.has_value() && (*source_block == "TySh" || *source_block == "tySh");
}

bool should_preserve_imported_text_geometry(const Layer& layer) {
  const auto raster_status = layer_metadata_value(layer, kLayerMetadataTextRasterStatus).value_or(std::string_view{});
  if (raster_status == "patchy_raster" && layer_has_photoshop_text_source(layer)) {
    return false;
  }
  if (text_transform_overrides_psd_template(layer)) {
    return false;
  }
  if (layer_has_photoshop_text_source(layer)) {
    return true;
  }
  return raster_status != "patchy_raster" || !layer_metadata_value(layer, kLayerMetadataTextTransform).has_value();
}

double text_bounds_height(const PsdTextBoundsD& bounds) {
  return bounds.bottom - bounds.top;
}

bool finite_text_bounds(const PsdTextBoundsD& bounds) {
  return std::isfinite(bounds.left) && std::isfinite(bounds.top) && std::isfinite(bounds.right) &&
         std::isfinite(bounds.bottom);
}

void translate_text_bounds_local(PsdTextBoundsD& bounds, double dx, double dy) {
  bounds.left -= dx;
  bounds.right -= dx;
  bounds.top -= dy;
  bounds.bottom -= dy;
}

void translate_text_geometry_local(PsdTextGeometry& geometry, double dx, double dy) {
  geometry.transform[4] += geometry.transform[0] * dx + geometry.transform[2] * dy;
  geometry.transform[5] += geometry.transform[1] * dx + geometry.transform[3] * dy;
  translate_text_bounds_local(geometry.bounds, dx, dy);
  translate_text_bounds_local(geometry.bounding_box, dx, dy);
  translate_text_bounds_local(geometry.box_bounds, dx, dy);
}

std::optional<std::array<double, 2>> layer_metadata_point(const Layer& layer, const char* key) {
  const auto stored = layer_metadata_value(layer, key);
  if (!stored.has_value()) {
    return std::nullopt;
  }
  const auto fields = split_space_fields(*stored);
  if (fields.size() != 2U) {
    return std::nullopt;
  }
  const auto x = parse_double(fields[0]);
  const auto y = parse_double(fields[1]);
  if (!x.has_value() || !y.has_value() || !std::isfinite(*x) || !std::isfinite(*y) || std::abs(*x) > 10000000.0 ||
      std::abs(*y) > 10000000.0) {
    return std::nullopt;
  }
  return std::array<double, 2>{*x, *y};
}

bool layer_text_is_vertical(const Layer& layer) {
  return layer_metadata_value(layer, kLayerMetadataTextOrientation).value_or(std::string_view{}) ==
         kTextOrientationVertical;
}

double layer_text_base_size(const Layer& layer) {
  if (const auto size = layer_metadata_value(layer, kLayerMetadataTextSize); size.has_value()) {
    return std::max(1.0, static_cast<double>(parse_int_or(*size, 36)));
  }
  return 36.0;
}

// Reading-axis anchor fraction of vertical text: the first paragraph's justification decides
// whether the transform translation sits at the column run's top (0), middle (0.5) or bottom (1).
double vertical_text_anchor_fraction(const Layer& layer, std::string_view text) {
  const auto runs = paragraph_runs_for_layer(layer, text);
  if (runs.empty()) {
    return 0.0;
  }
  switch (runs.front().justification) {
    case 1:
      return 1.0;
    case 2:
      return 0.5;
    default:
      return 0.0;
  }
}

bool text_transform_only_moves(const std::array<double, 6>& transform) {
  return std::abs(transform[0] - 1.0) <= 1e-6 && std::abs(transform[1]) <= 1e-6 && std::abs(transform[2]) <= 1e-6 &&
         std::abs(transform[3] - 1.0) <= 1e-6;
}

std::optional<std::array<double, 6>> stored_text_transform(const Layer& layer) {
  for (const auto* key : {kLayerMetadataTextTransform, kLayerMetadataPsdTextTransform}) {
    if (const auto stored = layer_metadata_value(layer, key); stored.has_value()) {
      return parse_double_array6(*stored);
    }
  }
  return std::nullopt;
}

// Photoshop's anchor and the box of the letters' cells of vertical point text, in the space its
// transform maps.
struct VerticalTextPlace {
  std::array<double, 2> anchor{};
  PsdTextBoundsD cells;
};

// The renderer's own measure (kLayerMetadataTextVerticalPlace).
std::optional<VerticalTextPlace> drawn_vertical_text_place(const Layer& layer) {
  const auto stored = layer_metadata_value(layer, kLayerMetadataTextVerticalPlace);
  const auto values = stored.has_value() ? parse_double_array6(*stored) : std::nullopt;
  if (!values.has_value() || !std::all_of(values->begin(), values->end(), [](double value) {
        return std::isfinite(value) && std::abs(value) <= 10000000.0;
      })) {
    return std::nullopt;
  }
  const auto& [x, y, left, top, right, bottom] = *values;
  if (right <= left || bottom <= top) {
    return std::nullopt;
  }
  return VerticalTextPlace{{x, y}, {left, top, right, bottom}};
}

// The letters a turned layer shows, in the space `transform` maps: row by row, since the corners of
// their upright rectangle on the page reach far past them.
std::optional<PsdTextBoundsD> turned_text_ink_bounds(const Layer& layer, const std::array<double, 6>& transform) {
  const auto& pixels = layer.pixels();
  const auto ink = visible_pixel_local_bounds(pixels);
  if (!ink.has_value() || pixels.format().channels < 4) {
    return std::nullopt;
  }
  std::optional<PsdTextBoundsD> bounds;
  for (auto y = ink->y; y < ink->y + ink->height; ++y) {
    auto first = ink->x;
    auto last = ink->x + ink->width - 1;
    while (first <= last && pixels.pixel(first, y)[3] == 0U) {
      ++first;
    }
    while (last > first && pixels.pixel(last, y)[3] == 0U) {
      --last;
    }
    if (first > last) {
      continue;
    }
    const auto row = visible_text_local_bounds_from_layer_pixels(layer, Rect{first, y, last - first + 1, 1}, transform);
    if (!row.has_value()) {
      return std::nullopt;
    }
    bounds = bounds.has_value() ? PsdTextBoundsD{std::min(bounds->left, row->left), std::min(bounds->top, row->top),
                                                 std::max(bounds->right, row->right),
                                                 std::max(bounds->bottom, row->bottom)}
                                : *row;
  }
  return bounds;
}

// Vertical point text drawn through a scale, a turn, a slant or a flip. Its file keeps that transform,
// with the translation at Photoshop's anchor and every box in the upright text's own space, as
// Photoshop writes them. False when the transform cannot be undone.
bool place_turned_vertical_text(const Layer& layer, const Rect& raster, const std::array<double, 6>& transform,
                                double alignment, PsdTextGeometry& geometry) {
  const auto page = visible_text_local_bounds_from_layer_pixels(layer, Rect{0, 0, raster.width, raster.height}, transform);
  if (!page.has_value()) {
    return false;
  }
  const auto ink = turned_text_ink_bounds(layer, transform).value_or(*page);
  auto place = drawn_vertical_text_place(layer);
  if (!place.has_value()) {
    place = VerticalTextPlace{{0.0, 0.0}, ink};
    if (layer_metadata_value(layer, kLayerMetadataPsdTextTransform).has_value()) {
      // The file's own transform, turned further since or not: it is at the anchor already.
      const auto stored = layer_metadata_value(layer, kLayerMetadataPsdTextBounds);
      const auto cells = stored.has_value() ? parse_text_bounds_metadata(*stored) : std::nullopt;
      if (cells.has_value() && finite_text_bounds(*cells) && cells->right > cells->left && cells->bottom > cells->top) {
        place->cells = *cells;
      }
    } else {
      place->anchor = {ink.right - std::min(layer_text_base_size(layer), ink.right - ink.left) / 2.0,
                       ink.top + alignment * (ink.bottom - ink.top)};
    }
  }
  geometry.transform = transform;
  geometry.bounds = place->cells;
  geometry.bounding_box = ink;
  geometry.box_bounds = place->cells;
  translate_text_geometry_local(geometry, place->anchor[0], place->anchor[1]);
  return true;
}

// Where Photoshop's anchor sits in the raster of vertical point text whose size does not say so
// (`of_raster`), because a letter stands off its column or has another size or scale than the layer's, or
// because the raster is trimmed to its ink: the renderer's own measure, or for a layer reopened from a PSD
// Patchy wrote and not drawn again since, the file's anchor. `cells` are the letters in that raster.
std::optional<VerticalTextPlace> vertical_text_raster_place(const Layer& layer, const Rect& raster,
                                                            const std::array<double, 2>& of_raster,
                                                            const PsdTextBoundsD& cells) {
  const auto transform = stored_text_transform(layer);
  const bool only_moved = transform.has_value() && text_transform_only_moves(*transform);
  auto drawn = only_moved ? drawn_vertical_text_place(layer) : std::nullopt;
  if (drawn.has_value()) {
    const std::array<double, 2> to_raster{(*transform)[4] - raster.x, (*transform)[5] - raster.y};
    drawn->anchor = {drawn->anchor[0] + to_raster[0], drawn->anchor[1] + to_raster[1]};
    translate_text_bounds_local(drawn->cells, -to_raster[0], -to_raster[1]);
  }
  const bool cut = drawn.has_value() && (cells.right - cells.left + 1.0 < drawn->cells.right - drawn->cells.left ||
                                         cells.bottom - cells.top + 1.0 < drawn->cells.bottom - drawn->cells.top);
  if (const auto measured = layer_metadata_point(layer, kLayerMetadataTextVerticalAnchor); measured.has_value()) {
    return VerticalTextPlace{*measured, cut ? drawn->cells : cells};
  }
  if (cut) {
    return drawn;
  }
  if (!only_moved ||
      (!drawn.has_value() && !layer_metadata_value(layer, kLayerMetadataPsdTextTransform).has_value())) {
    return std::nullopt;
  }
  const auto of_file = drawn.has_value()
                           ? drawn->anchor
                           : std::array<double, 2>{(*transform)[4] - raster.x, (*transform)[5] - raster.y};
  const auto runs = text_style_runs_from_layer(layer);
  const bool shifted = std::any_of(runs.begin(), runs.end(), [](const PsdTextStyleRun& run) {
    return run.baseline_shift != 0.0 || run.font_baseline != 0;
  });
  // The raster is made of whole pixels, so its measure is up to one off by itself.
  if (!shifted && std::abs(of_file[0] - of_raster[0]) <= 1.0 && std::abs(of_file[1] - of_raster[1]) <= 1.0) {
    return std::nullopt;
  }
  return VerticalTextPlace{of_file, drawn.has_value() ? drawn->cells : cells};
}

double point_text_baseline_offset(const Layer& layer, const PsdTextGeometry& geometry) {
  // The renderer's own first baseline (kLayerMetadataTextFirstBaseline, measured from the
  // raster's top row) is exact; Photoshop lays the first line on ty. The ink-bottom scan below
  // is the fallback for rasters no Patchy render measured: right for a caps-only line, one
  // descent low for descenders, lines low for multi-line text.
  if (const auto stored = layer_metadata_value(layer, kLayerMetadataTextFirstBaseline); stored.has_value()) {
    if (const auto baseline = parse_double(*stored);
        baseline.has_value() && std::isfinite(*baseline) && *baseline > 1.0) {
      return *baseline;
    }
  }
  if (finite_text_bounds(geometry.bounding_box) && geometry.bounding_box.bottom > 1.0 &&
      text_bounds_height(geometry.bounding_box) > 1.0) {
    return geometry.bounding_box.bottom;
  }
  if (finite_text_bounds(geometry.bounds) && geometry.bounds.bottom > 1.0 &&
      text_bounds_height(geometry.bounds) > 1.0) {
    return geometry.bounds.bottom;
  }
  if (const auto size = layer_metadata_value(layer, kLayerMetadataTextSize); size.has_value()) {
    return std::max(1.0, static_cast<double>(parse_int_or(*size, 1)) * 0.75);
  }
  return 1.0;
}

double box_text_baseline_inset(const Layer& layer) {
  if (layer_text_is_vertical(layer) || text_layer_has_contour(layer)) {
    return 0.0;
  }
  const auto stored = layer_metadata_value(layer, kLayerMetadataTextBoxBaselineInset);
  if (!stored.has_value()) {
    return 0.0;
  }
  const auto inset = parse_double(*stored);
  if (!inset.has_value() || !std::isfinite(*inset) || std::abs(*inset) < 0.0005) {
    return 0.0;
  }
  // 1/64 px: the renderer's QFixed grid, exact in binary so the reader's restore reproduces
  // the original transform and a reopened file re-saves byte-identically.
  return std::round(*inset * 64.0) / 64.0;
}

// The first line's justification point from the text-local origin, as the renderer measured it
// (kLayerMetadataTextAnchorX); 0 for left-aligned text and for rasters no Patchy render measured.
double point_text_anchor_x(const Layer& layer) {
  if (const auto stored = layer_metadata_value(layer, kLayerMetadataTextAnchorX); stored.has_value()) {
    if (const auto anchor = parse_double(*stored);
        anchor.has_value() && std::isfinite(*anchor) && std::abs(*anchor) < 10000000.0) {
      return *anchor;
    }
  }
  return 0.0;
}

// The renderer's first baseline (kLayerMetadataTextFirstBaseline), when a Patchy render measured one.
std::optional<double> layer_first_baseline(const Layer& layer) {
  if (const auto stored = layer_metadata_value(layer, kLayerMetadataTextFirstBaseline); stored.has_value()) {
    if (const auto baseline = parse_double(*stored); baseline.has_value() && std::isfinite(*baseline)) {
      return baseline;
    }
  }
  return std::nullopt;
}

// The anchor the layer's file gave it, in the text-local space of the current transform
// (kLayerMetadataTextFileAnchor), when a re-render carried it along.
std::optional<std::array<double, 2>> point_text_file_anchor(const Layer& layer) {
  return layer_metadata_point(layer, kLayerMetadataTextFileAnchor);
}

// The box size the layer's file gave it (kLayerMetadataTextFileBox), while the layer's own
// whole-pixel box is still within a pixel of it.
std::optional<std::array<double, 2>> box_text_file_size(const Layer& layer, double width, double height) {
  const auto stored = layer_metadata_value(layer, kLayerMetadataTextFileBox);
  if (!stored.has_value()) {
    return std::nullopt;
  }
  const auto fields = split_space_fields(*stored);
  if (fields.size() != 2U) {
    return std::nullopt;
  }
  const auto file_width = parse_double(fields[0]);
  const auto file_height = parse_double(fields[1]);
  if (!file_width.has_value() || !file_height.has_value() || !(*file_width >= 1.0) || !(*file_height >= 1.0) ||
      std::abs(*file_width - width) > 1.0 || std::abs(*file_height - height) > 1.0) {
    return std::nullopt;
  }
  return std::array<double, 2>{*file_width, *file_height};
}

bool point_text_geometry_needs_baseline_anchor(const Layer& layer, const PsdTextGeometry& geometry) {
  if (layer_has_photoshop_text_source(layer) && should_preserve_imported_text_geometry(layer)) {
    return false;
  }
  if (!finite_text_bounds(geometry.bounding_box) || text_bounds_height(geometry.bounding_box) <= 1.0) {
    return false;
  }
  if (point_text_baseline_offset(layer, geometry) <= 1.0) {
    return false;
  }
  // A Patchy render records where its raster's top sits from the text-local origin
  // (kLayerMetadataTextRasterTop: the raster's bounds mapped back through the transform). When
  // the layer's raster really sits there from the transform's translation, that is still the
  // origin and needs the baseline anchor; a raster an extra first_baseline higher means it was
  // already moved onto the baseline (a reopened layer,
  // record_text_layout_metrics_for_reopened_text). The ink test below cannot tell a grown buffer
  // from an anchored one: CoreText's smaller ascent grows the issue 20 "M" 146 px above its
  // origin, and the ink then "starts above ty" although ty is the line top, which left the saved
  // baseline an ascent high. Nor can it judge turned text: the box around it reaches above the
  // line top too.
  const auto raster_top = layer_metadata_value(layer, kLayerMetadataTextRasterTop);
  if (raster_top.has_value()) {
    const Rect raster{0, 0, layer.bounds().width, layer.bounds().height};
    const auto actual = visible_text_local_bounds_from_layer_pixels(layer, raster, geometry.transform);
    if (const auto stored = parse_double(*raster_top);
        stored.has_value() && std::isfinite(*stored) && actual.has_value()) {
      const auto row_scale = std::hypot(geometry.transform[2], geometry.transform[3]);
      return std::abs(actual->top - *stored) * row_scale <= 1.5;
    }
  }
  return geometry.bounding_box.top >= -0.5;
}

}  // namespace

#ifdef _WIN32
std::optional<std::wstring> directwrite_localized_string(IDWriteLocalizedStrings* strings);
std::optional<std::string> directwrite_font_info_string(IDWriteFont* font, DWRITE_INFORMATIONAL_STRING_ID id);
bool directwrite_font_names_match(std::string_view lhs, std::string_view rhs);
Microsoft::WRL::ComPtr<IDWriteFont> directwrite_font_for_localized_name(IDWriteFontCollection* collection,
                                                                        std::string_view name,
                                                                        std::string_view style, bool bold,
                                                                        bool italic);
#endif

namespace {

#ifdef _WIN32
// The PostScript (or full) name of `font`, empty when the font carries neither.
std::string directwrite_postscript_name(IDWriteFont* font) {
  if (const auto postscript = directwrite_font_info_string(font, DWRITE_INFORMATIONAL_STRING_POSTSCRIPT_NAME);
      postscript.has_value()) {
    return *postscript;
  }
  if (const auto full_name = directwrite_font_info_string(font, DWRITE_INFORMATIONAL_STRING_FULL_NAME);
      full_name.has_value()) {
    return *full_name;
  }
  return {};
}

// The font in `font_family` whose face name equals `face` (ASCII case-insensitive), or null.
Microsoft::WRL::ComPtr<IDWriteFont> directwrite_font_with_face_name(IDWriteFontFamily* font_family,
                                                                    std::string_view face) {
  const auto matches = [face](const std::string& candidate) {
    if (candidate.size() != face.size()) {
      return false;
    }
    for (std::size_t index = 0; index < face.size(); ++index) {
      if (std::tolower(static_cast<unsigned char>(candidate[index])) !=
          std::tolower(static_cast<unsigned char>(face[index]))) {
        return false;
      }
    }
    return true;
  };
  const auto font_count = font_family->GetFontCount();
  for (UINT32 font_index = 0; font_index < font_count; ++font_index) {
    Microsoft::WRL::ComPtr<IDWriteFont> font;
    if (FAILED(font_family->GetFont(font_index, &font)) || !font) {
      continue;
    }
    Microsoft::WRL::ComPtr<IDWriteLocalizedStrings> face_names;
    if (FAILED(font->GetFaceNames(&face_names)) || !face_names) {
      continue;
    }
    if (const auto localized = directwrite_localized_string(face_names.Get()); localized.has_value()) {
      if (matches(utf8_from_wide(*localized))) {
        return font;
      }
    }
  }
  return {};
}

// The installed font whose WIN32 (GDI name-table) family is `family`: the name the reader stores
// when DirectWrite's own family and face disagree with what Qt lists (Balmoral LET, Franklin
// Gothic Medium; see directwrite_resolved_photoshop_font). Among that family's faces the one whose
// WIN32 subfamily is the recorded `style` wins, then the one whose subfamily says what the
// bold/italic flags say ("Plain" counts as regular), then the first. Null when no font carries
// the name.
Microsoft::WRL::ComPtr<IDWriteFont> directwrite_font_with_win32_names(IDWriteFontCollection* collection,
                                                                      std::string_view family,
                                                                      std::string_view style, bool bold,
                                                                      bool italic) {
  Microsoft::WRL::ComPtr<IDWriteFont> flags_match;
  Microsoft::WRL::ComPtr<IDWriteFont> first_match;
  const auto family_count = collection->GetFontFamilyCount();
  for (UINT32 family_index = 0; family_index < family_count; ++family_index) {
    Microsoft::WRL::ComPtr<IDWriteFontFamily> font_family;
    if (FAILED(collection->GetFontFamily(family_index, &font_family)) || !font_family) {
      continue;
    }
    const auto font_count = font_family->GetFontCount();
    for (UINT32 font_index = 0; font_index < font_count; ++font_index) {
      Microsoft::WRL::ComPtr<IDWriteFont> font;
      if (FAILED(font_family->GetFont(font_index, &font)) || !font ||
          font->GetSimulations() != DWRITE_FONT_SIMULATIONS_NONE) {
        continue;
      }
      const auto win32_family =
          directwrite_font_info_string(font.Get(), DWRITE_INFORMATIONAL_STRING_WIN32_FAMILY_NAMES);
      if (!win32_family.has_value() || !directwrite_font_names_match(*win32_family, family)) {
        continue;
      }
      const auto win32_face =
          directwrite_font_info_string(font.Get(), DWRITE_INFORMATIONAL_STRING_WIN32_SUBFAMILY_NAMES)
              .value_or(std::string());
      if (!style.empty() && directwrite_font_names_match(win32_face, style)) {
        return font;
      }
      const auto face_key = ascii_lower_copy(win32_face);
      const bool face_bold = face_key.find("bold") != std::string::npos;
      const bool face_italic =
          face_key.find("italic") != std::string::npos || face_key.find("oblique") != std::string::npos;
      if (!flags_match && face_bold == bold && face_italic == italic) {
        flags_match = font;
      }
      if (!first_match) {
        first_match = font;
      }
    }
  }
  return flags_match ? flags_match : first_match;
}

// The installed font whose full name or PostScript name is `name`. How a display family that is
// neither a DirectWrite nor a GDI family still exports as its real face: "Futura Extra Black BT"
// is FUTURAXK.TTF's full name (DirectWrite's family for it, GDI's being "Futura XBlk BT"), and a
// PostScript name kept as a family exports as itself. Simulated faces are skipped: they share
// the real face's names and would export the same PostScript name for a synthesized weight.
Microsoft::WRL::ComPtr<IDWriteFont> directwrite_font_with_full_or_postscript_name(IDWriteFontCollection* collection,
                                                                                  std::string_view name) {
  const auto family_count = collection->GetFontFamilyCount();
  for (UINT32 family_index = 0; family_index < family_count; ++family_index) {
    Microsoft::WRL::ComPtr<IDWriteFontFamily> font_family;
    if (FAILED(collection->GetFontFamily(family_index, &font_family)) || !font_family) {
      continue;
    }
    const auto font_count = font_family->GetFontCount();
    for (UINT32 font_index = 0; font_index < font_count; ++font_index) {
      Microsoft::WRL::ComPtr<IDWriteFont> font;
      if (FAILED(font_family->GetFont(font_index, &font)) || !font ||
          font->GetSimulations() != DWRITE_FONT_SIMULATIONS_NONE) {
        continue;
      }
      for (const auto id : {DWRITE_INFORMATIONAL_STRING_FULL_NAME, DWRITE_INFORMATIONAL_STRING_POSTSCRIPT_NAME}) {
        if (const auto candidate = directwrite_font_info_string(font.Get(), id);
            candidate.has_value() && directwrite_font_names_match(*candidate, name)) {
          return font;
        }
      }
    }
  }
  return {};
}

std::string photoshop_font_name_for_run(std::string_view family, std::string_view style, bool bold,
                                        bool italic) {
  const auto fallback = family_name_for_photoshop_fallback(family);
  const auto wide_family = wide_from_utf8(fallback);
  if (wide_family.empty()) {
    return fallback;
  }

  Microsoft::WRL::ComPtr<IDWriteFactory> factory;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(factory.GetAddressOf())))) {
    return fallback;
  }
  Microsoft::WRL::ComPtr<IDWriteFontCollection> collection;
  if (FAILED(factory->GetSystemFontCollection(&collection)) || !collection) {
    return fallback;
  }

  Microsoft::WRL::ComPtr<IDWriteFontFamily> font_family;
  std::string face_from_split;
  UINT32 family_index = 0;
  BOOL exists = FALSE;
  if (SUCCEEDED(collection->FindFamilyName(wide_family.c_str(), &family_index, &exists)) && exists) {
    if (FAILED(collection->GetFontFamily(family_index, &font_family))) {
      font_family.Reset();
    }
  } else {
    // A GDI family name DirectWrite does not know as a family of its own ("Balmoral LET" is
    // DirectWrite family "Balmoral LET Plain"): the WIN32 informational strings name the face
    // the reader stored, so the same PostScript name round-trips.
    if (const auto font = directwrite_font_with_win32_names(collection.Get(), fallback, style, bold, italic);
        font) {
      if (auto name = directwrite_postscript_name(font.Get()); !name.empty()) {
        return name;
      }
    }
    // A full name or PostScript name names one exact face, so it wins over the prefix split
    // below, which could otherwise strand a legacy full name on an unrelated shorter family.
    if (const auto font = directwrite_font_with_full_or_postscript_name(collection.Get(), fallback); font) {
      if (auto name = directwrite_postscript_name(font.Get()); !name.empty()) {
        return name;
      }
    }
    // A family name in another language: Qt lists fonts under the user's locale, so on a Chinese
    // Windows DingMao.ttf is its Chinese typographic family, which no en-us string above carries
    // (GitHub issue 413). Its PostScript name is what Photoshop needs.
    if (const auto font = directwrite_font_for_localized_name(collection.Get(), fallback, style, bold, italic);
        font) {
      if (auto name = directwrite_postscript_name(font.Get()); !name.empty()) {
        return name;
      }
    }
    // The display family may carry a face the flags cannot express ("ITC Lubalin Graph Demi",
    // "Arial Black"): try the longest word-prefix that IS a DirectWrite family and keep the
    // remainder as the face to look up, mirroring the read side's family+face split.
    auto prefix = fallback;
    while (font_family == nullptr) {
      const auto space = prefix.find_last_of(' ');
      if (space == std::string::npos || space == 0U) {
        break;
      }
      prefix.resize(space);
      const auto wide_prefix = wide_from_utf8(prefix);
      if (wide_prefix.empty()) {
        break;
      }
      if (SUCCEEDED(collection->FindFamilyName(wide_prefix.c_str(), &family_index, &exists)) && exists &&
          SUCCEEDED(collection->GetFontFamily(family_index, &font_family)) && font_family) {
        face_from_split = fallback.substr(prefix.size() + 1U);
        break;
      }
      font_family.Reset();
    }
  }
  if (font_family == nullptr) {
    // DirectWrite lists the system's fonts only. A font Patchy alone has (bundled, downloaded or
    // dropped on the window) is in the application's own database, and its family name by itself
    // would turn every bold, italic or semibold letter regular in the saved file.
    return application_font_face_name(family, style, bold, italic).value_or(fallback);
  }

  // The recorded style names the exact face; the face baked into a split display family is the
  // next-best witness. Only when neither matches does the bold/italic weight request decide.
  for (const auto& face : {std::string(style), face_from_split}) {
    if (face.empty()) {
      continue;
    }
    if (const auto font = directwrite_font_with_face_name(font_family.Get(), face); font) {
      if (auto name = directwrite_postscript_name(font.Get()); !name.empty()) {
        return name;
      }
    }
  }
  if (!face_from_split.empty()) {
    // A split family whose remainder names no real face is not this family plus a face at all
    // ("Century Schoolbook" with only "Century" installed): keep the name verbatim, exactly the
    // way an unknown family always exported, instead of guessing a wrong PostScript name.
    return application_font_face_name(family, style, bold, italic).value_or(fallback);
  }

  Microsoft::WRL::ComPtr<IDWriteFont> font;
  if (FAILED(font_family->GetFirstMatchingFont(bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL,
                                               italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
                                               &font)) ||
      !font) {
    return fallback;
  }
  if (auto name = directwrite_postscript_name(font.Get()); !name.empty()) {
    return name;
  }
  return fallback;
}
#else
std::string photoshop_font_name_for_run(std::string_view family, std::string_view style, bool bold,
                                        bool italic) {
  return application_font_face_name(family, style, bold, italic)
      .value_or(family_name_for_photoshop_fallback(family));
}
#endif

int font_index_for_run(std::vector<std::string>& fonts, std::string_view family, std::string_view style,
                       bool bold, bool italic) {
  const auto photoshop_name = photoshop_font_name_for_run(family, style, bold, italic);
  for (std::size_t index = 0; index < fonts.size(); ++index) {
    if (fonts[index] == photoshop_name) {
      return static_cast<int>(index);
    }
  }
  fonts.emplace_back(photoshop_name);
  return static_cast<int>(fonts.size() - 1U);
}

std::string engine_color_values(RgbColor color) {
  const auto component = [](std::uint8_t value) {
    return std::to_string(static_cast<double>(value) / 255.0);
  };
  return "1.0 " + component(color.red) + ' ' + component(color.green) + ' ' + component(color.blue);
}

std::string engine_color_object(RgbColor color) {
  return "<< /Type 1 /Values [ " + engine_color_values(color) + " ] >>";
}

std::string engine_adjustments_object() {
  return "<< /Axis [ 1.0 0.0 1.0 ] /XY [ 0.0 0.0 ] >>";
}

// A ratio for the engine text with at most six decimals and no exponent ("1.2", "1.119403"):
// Photoshop's engine parser rejects long tokens (13-character auto-leading fractions and
// negative float tracking both made it refuse the layer), and its own files write short
// decimals. Keeps a ".0" for whole values like Photoshop does.
std::string engine_short_fraction(double value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.6f", value);
  std::string text(buffer);
  while (text.size() > 1U && text.back() == '0' && text[text.size() - 2U] != '.') {
    text.pop_back();
  }
  return text;
}

// A paragraph metric (indents, spacing) for the engine text. Photoshop spells them "24.0",
// "-20.0" and "0.0", and its parser reads a bare integer token as 16.16 fixed point: the
// metadata spelling "24" that used to go here came back from Photoshop 2026 as 0.000366 px
// (24 / 65536), so every Patchy-written indent was silently lost (September 2026 readback).
std::string engine_paragraph_metric(double value) {
  return engine_short_fraction(std::isfinite(value) && std::abs(value) >= 0.000001 ? value : 0.0);
}

std::string engine_paragraph_properties(const PsdTextParagraphRun& run) {
  std::string properties = "<< /Justification ";
  properties += std::to_string(std::clamp(run.justification, 0, 6));
  properties += " /FirstLineIndent ";
  properties += engine_paragraph_metric(run.first_line_indent);
  properties += " /StartIndent ";
  properties += engine_paragraph_metric(run.start_indent);
  properties += " /EndIndent ";
  properties += engine_paragraph_metric(run.end_indent);
  properties += " /SpaceBefore ";
  properties += engine_paragraph_metric(run.space_before);
  properties += " /SpaceAfter ";
  properties += engine_paragraph_metric(run.space_after);
  // Hyphenate and its settings are the file's own (GitHub issue 683): Patchy does not
  // hyphenate, and writing "true" here turned Hyphenate on in Photoshop for every paragraph
  // Patchy rewrote. A new layer has it off, as Photoshop 2026 writes one.
  properties += " /AutoHyphenate ";
  properties += run.auto_hyphenate ? "true" : "false";
  properties += " /HyphenatedWordSize ";
  properties += std::to_string(std::clamp(run.hyphenated_word_size, 0, 1000));
  properties += " /PreHyphen ";
  properties += std::to_string(std::clamp(run.pre_hyphen, 0, 1000));
  properties += " /PostHyphen ";
  properties += std::to_string(std::clamp(run.post_hyphen, 0, 1000));
  properties += " /ConsecutiveHyphens ";
  properties += std::to_string(std::clamp(run.consecutive_hyphens, 0, 1000));
  properties += " /Zone ";
  properties += engine_paragraph_metric(run.hyphenation_zone);
  properties += " /WordSpacing [ 0.8 1.0 1.33 ] /LetterSpacing [ 0.0 0.0 0.0 ]"
                " /GlyphSpacing [ 1.0 1.0 1.0 ] /AutoLeading ";
  properties += engine_short_fraction(std::isfinite(run.auto_leading_fraction) &&
                                              run.auto_leading_fraction > 0.01 &&
                                              run.auto_leading_fraction < 10.0
                                          ? run.auto_leading_fraction
                                          : 1.2);
  properties += " /LeadingType 0 /Hanging ";
  properties += run.first_line_indent < 0.0 && run.start_indent > 0.0 ? "true" : "false";
  // The line composer is the file's own: Patchy breaks lines one at a time, and writing
  // "false" here turned Adobe Every-line Composer off in Photoshop for every paragraph Patchy
  // rewrote. A new layer has it off, as Photoshop 2026 writes one.
  properties += " /Burasagari false /KinsokuOrder 0 /EveryLineComposer ";
  properties += run.every_line_composer ? "true" : "false";
  if (run.direction == "ltr" || run.direction == "rtl") {
    // Photoshop's Middle Eastern composer key; the Latin composer ignores it. Written only for
    // an explicit direction so ordinary paragraphs stay byte-identical.
    properties += " /ParagraphDirection ";
    properties += run.direction == "rtl" ? '1' : '0';
  }
  properties += " >>";
  return properties;
}

// `upright`: the letters stand upright in vertical text (VerticalTextRunPiece).
std::string engine_style_sheet_data(const PsdTextStyleRun& run, int font_index, bool vertical = false,
                                    bool upright = true) {
  std::string style = "<< /Font ";
  style += std::to_string(std::max(0, font_index));
  const auto font_size = std::max(1.0, run.size);
  style += " /FontSize ";
  style += std::to_string(font_size);
  // /FauxBold is the SYNTHETIC embolden, never "this run is bold": the run's real weight already
  // rides in the font name font_index_for_run resolved (Georgia-Bold, not Georgia + FauxBold).
  // Writing both made Photoshop embolden an already-bold face.
  style += " /FauxBold ";
  style += run.faux_bold ? "true" : "false";
  // Same as /FauxBold: the run's real slant already rides in the font name font_index_for_run
  // resolved (Georgia-Italic, not Georgia + FauxItalic), so this is the SYNTHETIC slant alone.
  style += " /FauxItalic ";
  style += run.faux_italic ? "true" : "false";
  if (vertical) {
    // Vertical type: Photoshop writes /BaselineDirection 1 for its upright Roman default and 2
    // for "Standard Vertical Roman Alignment" (rotated); a run WITHOUT the key re-lays out
    // rotated, which is why a Patchy vertical file came back sideways (September 2026).
    style += " /BaselineDirection ";
    style += run.baseline_direction == 2 ? '2' : '1';
  }
  // A fixed-leading run must export /AutoLeading false or Photoshop ignores the value and
  // re-derives auto leading. Auto (and unspecified) runs keep the historical auto shape.
  const bool fixed_leading = !run.auto_leading && run.leading.has_value() && std::isfinite(*run.leading) &&
                             *run.leading > 0.0;
  style += fixed_leading ? " /AutoLeading false /Leading " : " /AutoLeading true /Leading ";
  style += std::to_string(fixed_leading ? *run.leading : font_size * 1.2);
  if (std::isfinite(run.tracking) && std::abs(run.tracking) > 0.0001) {
    // Photoshop writes tracking as an integer and its type engine fails a NEGATIVE float:
    // "/Tracking -305.000000" made every re-layout of the layer stop with "the result would
    // be too big" (COM bisect, September 2026); "-305" and positive floats both work.
    style += " /Tracking ";
    style += std::to_string(static_cast<long long>(std::lround(run.tracking)));
  }
  if (vertical && std::isfinite(run.horizontal_scale) && std::isfinite(run.vertical_scale) &&
      std::abs(run.horizontal_scale - run.vertical_scale) > 0.0001) {
    // Vertical text: Photoshop keeps the two exchanged for letters that stand upright. Both are written,
    // the vertical one first, which tells the reader so (engine_scales_are_photoshops).
    style += " /VerticalScale ";
    style += std::to_string(upright ? run.horizontal_scale : run.vertical_scale);
    style += " /HorizontalScale ";
    style += std::to_string(upright ? run.vertical_scale : run.horizontal_scale);
  } else {
    if (std::isfinite(run.horizontal_scale) && std::abs(run.horizontal_scale - 1.0) > 0.0001) {
      style += " /HorizontalScale ";
      style += std::to_string(run.horizontal_scale);
    }
    if (std::isfinite(run.vertical_scale) && std::abs(run.vertical_scale - 1.0) > 0.0001) {
      style += " /VerticalScale ";
      style += std::to_string(run.vertical_scale);
    }
  }
  if (std::isfinite(run.baseline_shift) && std::abs(run.baseline_shift) > 0.0001) {
    style += " /BaselineShift " + engine_short_fraction(run.baseline_shift);
  }
  // Character-panel styles (GitHub issue 346), only when set so default text stays
  // byte-identical. Photoshop pairs /Underline true with /YUnderline 0 (its "underline left",
  // the side a horizontal underline maps to in vertical type). Ordinals and Fractions have no
  // TySh key: they go to the 'Txt2' object only.
  if (run.font_caps == 1 || run.font_caps == 2) {
    style += " /FontCaps ";
    style += std::to_string(run.font_caps);
  }
  if (run.font_baseline == 1 || run.font_baseline == 2) {
    style += " /FontBaseline ";
    style += std::to_string(run.font_baseline);
  }
  if (run.underline) {
    style += " /Underline true /YUnderline 0";
  }
  if (run.strikethrough) {
    style += " /Strikethrough true";
  }
  // Photoshop's two TySh ligature keys; its other OpenType toggles are Txt2-only.
  if (!run.ligatures) {
    style += " /Ligatures false";
  }
  if (run.discretionary_ligatures) {
    style += " /DLigatures true";
  }
  // Hyphenation and spelling language (GitHub issue 682), in the TySh's own older numbering;
  // the Txt2 twin /38 carries the full one. Only a run that has one, so other text stays
  // byte-identical.
  if (run.language.has_value() && valid_photoshop_text_language(*run.language)) {
    style += " /Language ";
    style += std::to_string(photoshop_tysh_language_from_txt2(*run.language));
  }
  // The digit set's older TySh twin (GitHub issue 683): true for Hindi and Farsi digits, false
  // for Arabic ones, absent for the default set so other text stays byte-identical. The Txt2
  // /70 names the exact set; the other Middle Eastern settings have no TySh key.
  if (run.digit_set != 0) {
    style += run.digit_set == 1 ? " /HindiNumbers false" : " /HindiNumbers true";
  }
  // The TySh can only say manual (false, with the number), of the gap before each letter of the
  // run (runs_with_tysh_kerning); Metrics and Optical both read true here and the Txt2 /11 tells
  // them apart.
  if (run.kerning_mode == kTextKerningManual) {
    style += " /AutoKerning false /Kerning ";
    style += std::to_string(static_cast<long long>(std::lround(std::isfinite(run.kerning) ? run.kerning : 0.0)));
    style += " /FillColor ";
  } else {
    style += " /AutoKerning true /Kerning 0 /FillColor ";
  }
  style += engine_color_object(run.color);
  style += " >>";
  return style;
}

std::string engine_font_set(std::span<const std::string> fonts) {
  std::string font_set = "[ ";
  for (std::size_t index = 0; index < fonts.size(); ++index) {
    const auto& font = fonts[index];
    font_set += "<< /Name ";
    font_set += engine_escaped_utf16_string(font.empty() ? "Arial" : font);
    font_set += " /Script 0 /FontType ";
    font_set += index == 0U ? "0" : "1";
    font_set += " /Synthetic 0 >> ";
  }
  font_set += "]";
  return font_set;
}

std::string engine_text_resources(std::span<const std::string> fonts, const PsdTextStyleRun& normal_style,
                                  int normal_font_index, int normal_justification, bool photoshop_layout) {
  std::string resources = "<< /KinsokuSet [ ] /MojiKumiSet [ ] /TheNormalStyleSheet 0 /TheNormalParagraphSheet 0 ";
  resources += "/ParagraphSheetSet [ << /Name ";
  resources += engine_escaped_utf16_string("Normal RGB");
  resources += " /DefaultStyleSheet 0 /Properties ";
  PsdTextParagraphRun normal_paragraph;
  normal_paragraph.justification = normal_justification;
  // Photoshop's normal paragraph sheet keeps Hyphenate on (2026 captures) while every paragraph
  // run names its own value.
  normal_paragraph.auto_hyphenate = true;
  resources += engine_paragraph_properties(normal_paragraph);
  resources += " >> ] /StyleSheetSet [ << /Name ";
  resources += engine_escaped_utf16_string("Normal RGB");
  resources += " /StyleSheetData ";
  auto normal_sheet = engine_style_sheet_data(normal_style, normal_font_index);
  if (photoshop_layout && normal_sheet.size() > 3U && normal_sheet.ends_with(" >>")) {
    // The Photoshop layout mark (GitHub issue 683): Photoshop's own normal sheets carry
    // /StyleRunAlignment 2 (its default, no effect on layout); Patchy writes it only for a layer
    // in the Photoshop layout model, so a reopen of the Patchy-signed block keeps that model
    // (kLayerMetadataTextLayoutMode) instead of falling back to Qt's natural line pitch.
    normal_sheet.insert(normal_sheet.size() - 3U, " /StyleRunAlignment 2");
  }
  resources += normal_sheet;
  resources += " >> ] /FontSet ";
  resources += engine_font_set(fonts);
  resources +=
      " /SuperscriptSize 0.583 /SuperscriptPosition 0.333 /SubscriptSize 0.583 /SubscriptPosition 0.333"
      " /SmallCapSize 0.7 >>";
  return resources;
}

std::string engine_grid_info() {
  return "/GridInfo << /GridIsOn false /ShowGrid false /GridSize 18.0 /GridLeading 22.0"
         " /GridColor << /Type 1 /Values [ 1.0 0.0 0.0 1.0 ] >>"
         " /GridLeadingFillColor << /Type 1 /Values [ 1.0 0.0 0.0 1.0 ] >>"
         " /AlignLineHeightToGridFlags false >>\n";
}

std::string engine_rendered_shape(bool boxed_text, const PsdTextBoundsD& box_bounds, bool vertical) {
  const auto shape_type = boxed_text ? 1 : 0;
  // Vertical type: Photoshop 2026 writes /WritingDirection 2 in both the Shapes and the Lines
  // dictionaries and /Procession 1 (September 2026 captures, ps2026_vtext); horizontal is 0/0.
  const char* writing_direction = vertical ? "2" : "0";
  std::string rendered = "/Rendered << /Version 1 /Shapes << /WritingDirection ";
  rendered += writing_direction;
  rendered += " /Children [ << /ShapeType ";
  rendered += std::to_string(shape_type);
  rendered += " /Procession ";
  rendered += vertical ? "1" : "0";
  rendered += " /Lines << /WritingDirection ";
  rendered += writing_direction;
  rendered += " /Children [ ] >> /Cookie << /Photoshop << /ShapeType ";
  rendered += std::to_string(shape_type);
  if (boxed_text) {
    rendered += " /BoxBounds [ ";
    rendered += std::to_string(box_bounds.left);
    rendered += ' ';
    rendered += std::to_string(box_bounds.top);
    rendered += ' ';
    rendered += std::to_string(box_bounds.right);
    rendered += ' ';
    rendered += std::to_string(box_bounds.bottom);
    rendered += " ]";
  } else {
    rendered += " /PointBase [ 0.0 0.0 ]";
  }
  rendered += " /Base << /ShapeType ";
  rendered += std::to_string(shape_type);
  rendered +=
      " /TransformPoint0 [ 1.0 0.0 ] /TransformPoint1 [ 0.0 1.0 ] /TransformPoint2 [ 0.0 0.0 ]"
      " >> >> >> >> ] >> >>\n";
  return rendered;
}

std::vector<std::uint8_t> engine_data_for_text(std::string_view text, std::span<const PsdTextStyleRun> runs,
                                               std::span<const PsdTextParagraphRun> paragraph_runs, bool boxed_text,
                                               const PsdTextBoundsD& box_bounds, int anti_alias, bool vertical,
                                               bool photoshop_layout) {
  const auto engine_text = photoshop_engine_text(text);
  const auto engine_utf16 = utf8_to_utf16(engine_text);
  const auto engine_units = static_cast<int>(engine_utf16.size());
  const auto kerned_runs = runs_with_tysh_kerning(runs, engine_utf16);
  runs = kerned_runs;
  std::vector<PsdTextStyleRun> cut_runs;
  std::vector<bool> standing;
  if (vertical) {
    for (auto& piece : vertical_text_run_pieces(runs, engine_utf16)) {
      cut_runs.push_back(std::move(piece.run));
      standing.push_back(piece.upright);
    }
    runs = cut_runs;
  }
  std::vector<std::string> fonts{"AdobeInvisFont"};
  std::vector<int> font_indices;
  font_indices.reserve(runs.size());
  for (const auto& run : runs) {
    font_indices.push_back(font_index_for_run(fonts, run.family, run.style, run.bold, run.italic));
  }
  if (fonts.size() == 1U) {
    fonts.push_back("Arial");
  }

  std::vector<int> run_lengths;
  int covered = 0;
  for (const auto& run : runs) {
    if (run.length <= 0) {
      continue;
    }
    run_lengths.push_back(run.length);
    covered += run.length;
  }
  if (run_lengths.empty()) {
    run_lengths.push_back(engine_units);
  } else if (covered < engine_units) {
    run_lengths.back() += engine_units - covered;
  }

  std::vector<PsdTextParagraphRun> engine_paragraph_runs;
  int paragraph_covered = 0;
  for (const auto& run : paragraph_runs) {
    if (run.length <= 0) {
      continue;
    }
    engine_paragraph_runs.push_back(run);
    paragraph_covered += run.length;
  }
  if (engine_paragraph_runs.empty()) {
    PsdTextParagraphRun run;
    run.length = engine_units;
    engine_paragraph_runs.push_back(run);
  } else if (paragraph_covered < engine_units) {
    engine_paragraph_runs.back().length += engine_units - paragraph_covered;
  }

  std::string engine = "<<\n/EngineDict <<\n/Editor << /Text ";
  engine += engine_escaped_utf16_string(engine_text);
  engine += " >>\n/ParagraphRun << /DefaultRunData << /ParagraphSheet << /DefaultStyleSheet 0 /Properties << >> >> ";
  engine += "/Adjustments ";
  engine += engine_adjustments_object();
  engine += " >> /RunArray [ ";
  for (const auto& run : engine_paragraph_runs) {
    engine += "<< /ParagraphSheet << /DefaultStyleSheet 0 /Properties ";
    engine += engine_paragraph_properties(run);
    engine += " >> /Adjustments ";
    engine += engine_adjustments_object();
    engine += " >> ";
  }
  engine += "] /RunLengthArray [ ";
  for (const auto& run : engine_paragraph_runs) {
    engine += std::to_string(run.length);
    engine += ' ';
  }
  engine += "] /IsJoinable 1 >>\n";
  engine += "/StyleRun << /DefaultRunData << /StyleSheet << /StyleSheetData << >> >> >> /RunArray [ ";
  for (std::size_t index = 0; index < std::max<std::size_t>(runs.size(), 1U); ++index) {
    PsdTextStyleRun run;
    if (!runs.empty()) {
      run = runs[index];
    }
    const auto font_index = font_indices.empty() ? 1 : font_indices[std::min(index, font_indices.size() - 1U)];
    engine += "<< /StyleSheet << /StyleSheetData ";
    engine += engine_style_sheet_data(run, font_index, vertical, index >= standing.size() || standing[index]);
    engine += " >> >> ";
  }
  engine += "] /RunLengthArray [ ";
  for (const auto length : run_lengths) {
    engine += std::to_string(length);
    engine += ' ';
  }
  engine += "] /IsJoinable 2 >>\n";
  engine += engine_grid_info();
  engine += "/AntiAlias ";
  engine += std::to_string(std::clamp(anti_alias, 0, 16));
  engine += " /UseFractionalGlyphWidths true\n";
  engine += engine_rendered_shape(boxed_text, box_bounds, vertical);
  engine += ">>\n";
  PsdTextStyleRun normal_style = runs.empty() ? PsdTextStyleRun{} : runs.front();
  // Runs leave a style key out when it is off, and Photoshop then takes the normal sheet's value,
  // so the sheet never carries the first run's character styles (GitHub issue 346), tracking,
  // scales or baseline shift: a title's tracked first line would track every line after it.
  normal_style.tracking = 0.0;
  normal_style.horizontal_scale = 1.0;
  normal_style.vertical_scale = 1.0;
  normal_style.baseline_shift = 0.0;
  normal_style.ligatures = true;
  normal_style.discretionary_ligatures = false;
  normal_style.font_caps = 0;
  normal_style.font_baseline = 0;
  normal_style.underline = false;
  normal_style.strikethrough = false;
  normal_style.language.reset();
  normal_style.digit_set = 0;  // /HindiNumbers belongs to the runs that have a digit set
  // Every run names its own kerning; the normal sheet keeps Photoshop's default (Metrics).
  normal_style.kerning_mode = kTextKerningMetrics;
  normal_style.kerning = 0.0;
  const auto normal_font_index = font_indices.empty() ? 1 : font_indices.front();
  const auto normal_justification = engine_paragraph_runs.empty() ? 0 : engine_paragraph_runs.front().justification;
  const auto resources =
      engine_text_resources(fonts, normal_style, normal_font_index, normal_justification, photoshop_layout);
  engine += "/ResourceDict ";
  engine += resources;
  engine += "\n/DocumentResources ";
  engine += resources;
  engine += "\n>>";
  return std::vector<std::uint8_t>(engine.begin(), engine.end());
}

// The TySh 'AntA' enum value Photoshop writes beside each EngineData /AntiAlias number.
std::string_view photoshop_anti_alias_enum(int anti_alias) {
  switch (anti_alias) {
    case kTextAntiAliasNone:
      return "Anno";
    case kTextAntiAliasCrisp:
      return "AnCr";
    case kTextAntiAliasStrong:
      return "AnSt";
    case kTextAntiAliasSharp:
      return "antiAliasSharp";
    case kTextAntiAliasWindowsLcd:
      return "antiAliasPlatformLCD";
    case kTextAntiAliasWindows:
      return "antiAliasPlatformGray";
    default:
      return "AnSm";
  }
}

void write_text_descriptor(BigEndianWriter& writer, std::string_view text, std::span<const std::uint8_t> engine_data,
                           const PsdTextGeometry& geometry, int anti_alias) {
  write_descriptor_unicode_string(writer, "");
  write_descriptor_id(writer, "TxLr");
  writer.write_u32(8);
  write_descriptor_item_header(writer, "Txt ", {'T', 'E', 'X', 'T'});
  write_descriptor_unicode_string(writer, text);
  write_descriptor_enum_item(writer, "textGridding", "textGridding", "None");
  write_descriptor_enum_item(writer, "Ornt", "Ornt", geometry.vertical ? "Vrtc" : "Hrzn");
  write_descriptor_enum_item(writer, "AntA", "Annt", photoshop_anti_alias_enum(anti_alias));
  write_descriptor_object_item(writer, "bounds", geometry.bounds);
  write_descriptor_object_item(writer, "boundingBox", geometry.bounding_box);
  write_descriptor_raw_item(writer, "EngineData", engine_data);
  write_descriptor_item_header(writer, "TextIndex", {'l', 'o', 'n', 'g'});
  writer.write_u32(static_cast<std::uint32_t>(std::max(0, geometry.text_index)));
}

void write_warp_descriptor(BigEndianWriter& writer, const TextWarp* warp) {
  const bool active = warp != nullptr && !warp->style.empty();
  write_descriptor_unicode_string(writer, "");
  write_descriptor_id(writer, "warp");
  writer.write_u32(5);
  write_descriptor_enum_item(writer, "warpStyle", "warpStyle", active ? warp->style : "warpNone");
  write_descriptor_item_header(writer, "warpValue", {'d', 'o', 'u', 'b'});
  write_f64(writer, active ? warp->value : 0.0);
  write_descriptor_item_header(writer, "warpPerspective", {'d', 'o', 'u', 'b'});
  write_f64(writer, active ? warp->perspective : 0.0);
  write_descriptor_item_header(writer, "warpPerspectiveOther", {'d', 'o', 'u', 'b'});
  write_f64(writer, active ? warp->perspective_other : 0.0);
  write_descriptor_enum_item(writer, "warpRotate", "Ornt",
                             active && warp->rotate == "Vrtc" ? "Vrtc" : "Hrzn");
}

PsdTextGeometry text_geometry_for_layer(const Layer& layer, const Rect& text_bounds, bool boxed_text,
                                        const TextWarp* warp) {
  PsdTextGeometry geometry;
  geometry.vertical = layer_text_is_vertical(layer);
  geometry.transform = {1.0, 0.0, 0.0, 1.0, static_cast<double>(text_bounds.x), static_cast<double>(text_bounds.y)};
  geometry.bounds =
      PsdTextBoundsD{0.0, 0.0, static_cast<double>(std::max(1, text_bounds.width)),
                     static_cast<double>(std::max(1, text_bounds.height))};
  geometry.bounding_box = geometry.bounds;
  geometry.box_bounds = geometry.bounds;
  geometry.tail_bounds = {text_bounds.x, text_bounds.y, text_bounds.x + text_bounds.width,
                          text_bounds.y + text_bounds.height};
  bool bounding_box_from_pixels = false;
  const bool vertical_point_text = geometry.vertical && !boxed_text && warp == nullptr;
  const auto vertical_factor =
      vertical_point_text ? vertical_text_anchor_fraction(layer, *layer_metadata_value(layer, kLayerMetadataText)) : 0.0;
  const auto vertical_transform = vertical_point_text ? stored_text_transform(layer) : std::nullopt;
  const bool turned_vertical_text =
      vertical_transform.has_value() && !text_transform_only_moves(*vertical_transform) &&
      place_turned_vertical_text(layer, text_bounds, *vertical_transform, vertical_factor, geometry);
  if (vertical_point_text && !turned_vertical_text) {
    // Photoshop anchors vertical point text at the top CENTER of the first (rightmost) column
    // for top-aligned text, at the run's middle or bottom for centered/bottom-aligned text
    // (ps2026_vtext: 32 px type stores bounds x in [-16, 16] and y in [0, h], [-h/2, h/2] or
    // [-h, 0]). Patchy's upright vertical raster is the cell union plus the fixed bleed on every side
    // (vertical_text_bleed_for_size), so the anchor is recoverable from the raster rect alone.
    const auto bleed = vertical_text_bleed_for_size(layer_text_base_size(layer));
    const auto width = static_cast<double>(std::max(1, text_bounds.width));
    const auto height = static_cast<double>(std::max(1, text_bounds.height));
    const auto of_raster = vertical_text_anchor_of_raster(layer_text_base_size(layer), width, height, vertical_factor);
    const PsdTextBoundsD cells{bleed, bleed, width - bleed, height - bleed};
    const auto place = vertical_text_raster_place(layer, text_bounds, of_raster, cells)
                           .value_or(VerticalTextPlace{of_raster, cells});
    geometry.transform = {1.0, 0.0, 0.0, 1.0, static_cast<double>(text_bounds.x) + place.anchor[0],
                          static_cast<double>(text_bounds.y) + place.anchor[1]};
    geometry.bounds = place.cells;
    translate_text_bounds_local(geometry.bounds, place.anchor[0], place.anchor[1]);
    geometry.bounding_box = geometry.bounds;
    geometry.box_bounds = geometry.bounds;
    bounding_box_from_pixels = true;
  }

  if (const auto patchy_transform = layer_metadata_value(layer, kLayerMetadataTextTransform);
      patchy_transform.has_value() && !vertical_point_text) {
    if (const auto parsed = parse_double_array6(*patchy_transform); parsed.has_value()) {
      geometry.transform = *parsed;
    }
  } else if (const auto psd_transform = layer_metadata_value(layer, kLayerMetadataPsdTextTransform);
             psd_transform.has_value() && !vertical_point_text) {
    if (const auto parsed = parse_double_array6(*psd_transform); parsed.has_value()) {
      geometry.transform = *parsed;
    }
  }
  // The anchor the layer's file gave it, when a re-render carried it along
  // (kLayerMetadataTextFileAnchor): Photoshop rounds the anchor before it draws, so the
  // renderer's own measure of it, good to about a pixel, moved the glyphs a pixel on some layers.
  // The measured first baseline replaces the file's row only when the two disagree by more than
  // the pin's slack (an edit that really moved the line, such as another size): Photoshop then
  // has to draw where Patchy did.
  const auto file_anchor = !boxed_text && !geometry.vertical && !should_preserve_imported_text_geometry(layer) &&
                                   layer_metadata_value(layer, kLayerMetadataTextTransform).has_value()
                               ? point_text_file_anchor(layer)
                               : std::nullopt;
  const auto file_anchor_row = [&](std::optional<double> measured_baseline) {
    auto row = (*file_anchor)[1];
    if (measured_baseline.has_value() && std::isfinite(*measured_baseline)) {
      // The pin is good to a document pixel and the measure to a text-local one (a scaled layer's
      // small type rounds its metrics): 2 px on the page, 1.5 text-local px or 6% of the size.
      const auto row_scale = std::hypot(geometry.transform[2], geometry.transform[3]);
      const auto slack = std::max(2.0, std::max(1.5, 0.06 * layer_text_base_size(layer)) * row_scale);
      if (std::abs(row - *measured_baseline) * row_scale > slack) {
        row = *measured_baseline;
      }
    }
    return row;
  };
  if (warp != nullptr) {
    // A warped layer's pixels are the WARPED render, so neither the layer rect nor
    // the visible-pixel scan describes the text box; the warp metadata carries the
    // unwarped layout bounds in the same text-local space as the transform above.
    geometry.bounds = PsdTextBoundsD{warp->bounds_left, warp->bounds_top, warp->bounds_right,
                                     warp->bounds_bottom};
    geometry.bounding_box = geometry.bounds;
    bounding_box_from_pixels = true;
    if (!boxed_text && warp->baseline > 0.5) {
      // Photoshop anchors a point-text transform at the first-line BASELINE (its
      // own warped files store box top = -ascent): shift the top-left-origin
      // Patchy geometry there or a type re-render in Photoshop drops the text by
      // one descent (the buldge_test jump, July 2026). The shifted box top goes
      // below -0.5, which also skips the generic ink-bottom anchoring beneath.
      // Along the line the anchor is the first line's justification point, as for
      // unwarped text below (a centered warped layer was saved anchored at its left edge).
      if (file_anchor.has_value()) {
        translate_text_geometry_local(geometry, (*file_anchor)[0], file_anchor_row(warp->baseline));
      } else {
        translate_text_geometry_local(geometry, geometry.vertical ? 0.0 : point_text_anchor_x(layer),
                                      warp->baseline);
      }
    }
  } else if (turned_vertical_text) {
    bounding_box_from_pixels = true;
  } else if (const auto visible = visible_pixel_local_bounds(layer.pixels()); visible.has_value()) {
    if (const auto local_bounds = visible_text_local_bounds_from_layer_pixels(layer, *visible, geometry.transform);
        local_bounds.has_value()) {
      geometry.bounding_box = *local_bounds;
      bounding_box_from_pixels = true;
    }
  }
  const auto preserve_imported_geometry = should_preserve_imported_text_geometry(layer);
  if (preserve_imported_geometry) {
    if (const auto bounds = layer_metadata_value(layer, kLayerMetadataPsdTextBounds); bounds.has_value()) {
      if (const auto parsed = parse_text_bounds_metadata(*bounds); parsed.has_value()) {
        geometry.bounds = *parsed;
      }
    }
    if (const auto bounds = layer_metadata_value(layer, kLayerMetadataPsdTextBoundingBox); bounds.has_value()) {
      if (const auto parsed = parse_text_bounds_metadata(*bounds); parsed.has_value()) {
        geometry.bounding_box = *parsed;
      }
    } else if (!bounding_box_from_pixels) {
      geometry.bounding_box = geometry.bounds;
    }
    if (const auto bounds = layer_metadata_value(layer, kLayerMetadataPsdTextBoxBounds); bounds.has_value()) {
      if (const auto parsed = parse_text_bounds_metadata(*bounds); parsed.has_value()) {
        geometry.box_bounds = *parsed;
      }
    } else if (boxed_text) {
      geometry.box_bounds = PsdTextBoundsD{0.0, 0.0, geometry.bounds.right, geometry.bounds.bottom};
    }
    if (const auto tail = layer_metadata_value(layer, kLayerMetadataPsdTextTailBounds); tail.has_value()) {
      if (const auto parsed = parse_int_array4(*tail); parsed.has_value()) {
        geometry.tail_bounds = *parsed;
      }
    }
  } else if (boxed_text) {
    geometry.box_bounds = PsdTextBoundsD{0.0, 0.0, geometry.bounds.right, geometry.bounds.bottom};
    if (warp == nullptr) {
      // Photoshop lays a Patchy block's first baseline at box top + cap height x size; Qt's raster
      // has it at box top + winAscent. Moving the TRANSFORM ORIGIN down by the difference the
      // renderer measured (kLayerMetadataTextBoxBaselineInset) lands Photoshop's re-layout on
      // Patchy's pixels with /BoxBounds still [0 0 w h] at the origin (a non-zero /BoxBounds top
      // moves the text by TWICE its value in PS 27.9). The descriptor 'bounds' comes out with top
      // = -inset, which Photoshop ignores for layout (probed) and which lets the reader put the
      // origin back so the frame Patchy edits reopens where it was. The raster-derived
      // boundingBox and the document-space tail move with the origin and stay put on the page.
      const auto inset = box_text_baseline_inset(layer);
      if (inset != 0.0) {
        translate_text_geometry_local(geometry, 0.0, inset);
        geometry.box_bounds = PsdTextBoundsD{0.0, 0.0, geometry.bounds.right, geometry.bounds.bottom + inset};
      }
    }
  } else if (!bounding_box_from_pixels) {
    geometry.bounding_box = geometry.bounds;
  }
  if (!boxed_text && !geometry.vertical) {
    // Photoshop's point-text anchor (the TySh translation, its click point) is the first baseline
    // at the first line's justification point: the line start for left-aligned text, its middle
    // for centered, its end for right-aligned. Patchy's transform origin is the line box's top
    // left, so the anchor is a text-local point that the origin moves to. Writing the origin's
    // own column for a centered or right-aligned layer made Photoshop's next layout jump the
    // text left by half or all of its width (Testy's text-save leg, November 2026).
    if (warp == nullptr && file_anchor.has_value()) {
      translate_text_geometry_local(geometry, (*file_anchor)[0], file_anchor_row(layer_first_baseline(layer)));
    } else if ((warp == nullptr || warp->baseline <= 0.5) &&
               point_text_geometry_needs_baseline_anchor(layer, geometry)) {
      // A warped layer was anchored with its warp box above.
      translate_text_geometry_local(geometry, warp == nullptr ? point_text_anchor_x(layer) : 0.0,
                                    point_text_baseline_offset(layer, geometry));
    }
  }
  if (const auto index = layer_metadata_value(layer, kLayerMetadataPsdTextIndex); index.has_value()) {
    geometry.text_index = std::max(0, parse_int_or(*index, 0));
  }
  return geometry;
}

}  // namespace

namespace {

// Overwrites the TextIndex a finished TySh payload carries (the descriptor's "TextIndex" long
// item), for the template path that copies an imported layer's original descriptor bytes.
void override_text_index_in_payload(std::vector<std::uint8_t>& payload, std::int32_t text_index) {
  static constexpr std::string_view kKey = "TextIndexlong";
  const auto it = std::search(payload.begin(), payload.end(), kKey.begin(), kKey.end());
  if (it == payload.end() || std::distance(it, payload.end()) < static_cast<std::ptrdiff_t>(kKey.size() + 4)) {
    return;
  }
  auto* target = &*(it + static_cast<std::ptrdiff_t>(kKey.size()));
  const auto value = static_cast<std::uint32_t>(std::max(0, text_index));
  target[0] = static_cast<std::uint8_t>(value >> 24);
  target[1] = static_cast<std::uint8_t>(value >> 16);
  target[2] = static_cast<std::uint8_t>(value >> 8);
  target[3] = static_cast<std::uint8_t>(value);
}

}  // namespace

namespace {

// Each line of an item that has a line break in it gets a paragraph run of its own, as in Photoshop's files:
// with one run over both lines Photoshop lays them out as one.
void split_paragraph_runs_at_line_breaks(std::vector<PsdTextParagraphRun>& runs, const std::vector<std::uint16_t>& text) {
  std::vector<PsdTextParagraphRun> split;
  for (const auto& run : runs) {
    const auto end = std::min(run.start + run.length, static_cast<int>(text.size()));
    auto line = run;
    for (int at = run.start; at + 1 < end; ++at) {
      if (text[static_cast<std::size_t>(at)] == 3U) {
        line.length = at + 1 - line.start;
        split.push_back(line);
        line.start = at + 1;
      }
    }
    line.length = run.start + run.length - line.start;
    split.push_back(line);
  }
  runs = std::move(split);
}

}  // namespace

std::optional<TextEngineInputs> text_engine_inputs_for_layer(const Layer& layer, const Rect& bounds) {
  const auto text = layer_metadata_value(layer, kLayerMetadataText);
  if (!text.has_value() || (text->empty() && !text_layer_has_contour(layer))) {
    return std::nullopt;
  }
  auto runs = text_runs_for_layer(layer, *text);
  if (runs.empty() && text->empty()) {
    auto run = fallback_text_run_from_metadata(layer);
    run.start = 0;
    run.length = 1;  // the native story's terminal paragraph character
    runs.push_back(std::move(run));
  }
  if (runs.empty()) {
    return std::nullopt;
  }
  auto paragraph_runs = paragraph_runs_for_layer(layer, *text);
  // Photoshop has no auto direction and reads /Justification relative to the paragraph's own
  // (GitHub issue 683): an auto paragraph whose first strong character lays it out right to left
  // is written right to left, in the TySh and the Txt2 /33 alike, so Photoshop orders its lines
  // and places its alignment the way Patchy drew them, and a reopen keeps both.
  {
    const auto utf16 = utf8_to_utf16(*text);
    for (auto& run : paragraph_runs) {
      if (!run.direction.empty() || run.start < 0 || static_cast<std::size_t>(run.start) >= utf16.size()) {
        continue;
      }
      const auto length = std::min(static_cast<std::size_t>(std::max(0, run.length)),
                                   utf16.size() - static_cast<std::size_t>(run.start));
      if (first_strong_text_direction(std::span<const std::uint16_t>(utf16.data() + run.start, length)) == "rtl") {
        run.direction = "rtl";
      }
    }
    // Patchy's left and right indents go out as Photoshop's start and end ones.
    swap_right_to_left_paragraph_indents(paragraph_runs);
  }
  // Qt-natural layers advance lines by Qt's line height, not Photoshop's 1.2 x size; the
  // renderer records that pitch as a fraction (kLayerMetadataTextAutoLeading) and it rides the
  // paragraph /AutoLeading so a re-layout keeps every line where Qt drew it. Photoshop-layout
  // layers already carry the paragraph's own fraction.
  if (layer_metadata_value(layer, kLayerMetadataTextLayoutMode).value_or(std::string_view{}) !=
      kTextLayoutModePhotoshop) {
    if (const auto stored = layer_metadata_value(layer, kLayerMetadataTextAutoLeading); stored.has_value()) {
      if (const auto fraction = parse_double(*stored);
          fraction.has_value() && std::isfinite(*fraction) && *fraction > 0.01 && *fraction < 10.0) {
        // Six decimals: Photoshop 27.9 rasterized a layer whose engine data said
        // "/AutoLeading 1.11940298507" ("an error prevented them from being read") while
        // "1.119402985" and "1.1194" were fine, so the token must stay short. 1e-6 of the size
        // is far below a pixel, and the value re-reads exactly through the paragraph column.
        const auto rounded = std::round(*fraction * 1000000.0) / 1000000.0;
        for (auto& run : paragraph_runs) {
          run.auto_leading_fraction = rounded;
        }
      }
    }
  }
  TextEngineInputs inputs;
  inputs.text = photoshop_engine_text(*text);
  if (!paragraph_runs.empty() && paragraph_runs.back().length == 0) {
    // A last list item without a letter: its paragraph break is all there is of it.
    inputs.text.push_back('\r');
    paragraph_runs.back().length = 1;
  }
  split_paragraph_runs_at_line_breaks(paragraph_runs, utf8_to_utf16(inputs.text));
  inputs.boxed = layer_metadata_value(layer, kLayerMetadataTextFlow).value_or(std::string_view{}) == "box";
  inputs.box_width = bounds.width;
  inputs.box_height = bounds.height;
  if (inputs.boxed) {
    if (const auto width = layer_metadata_value(layer, kLayerMetadataTextBoxWidth); width.has_value()) {
      inputs.box_width = std::max(1, parse_int_or(*width, bounds.width));
    }
    if (const auto height = layer_metadata_value(layer, kLayerMetadataTextBoxHeight); height.has_value()) {
      inputs.box_height = std::max(1, parse_int_or(*height, bounds.height));
    }
    // The file's own fractional box, when a re-render left the box alone.
    if (!text_layer_has_contour(layer) && !should_preserve_imported_text_geometry(layer)) {
      if (const auto file_size = box_text_file_size(layer, inputs.box_width, inputs.box_height); file_size.has_value()) {
        inputs.box_width = (*file_size)[0];
        inputs.box_height = (*file_size)[1];
      }
    }
  }
  inputs.vertical = layer_text_is_vertical(layer);
  inputs.area = text_area_for_layer(layer);
  if (auto frame = text_path_frame_for_layer(layer)) {
    inputs.path = std::move(frame->path);
    inputs.path_range = frame->range;
  }
  inputs.photoshop_layout =
      layer_metadata_value(layer, kLayerMetadataTextLayoutMode).value_or(std::string_view{}) == kTextLayoutModePhotoshop;
  {
    auto kerning = text_object_kerning(runs, utf8_to_utf16(inputs.text));
    inputs.layer_runs = std::move(runs);
    runs = std::move(kerning.runs);
    inputs.kern_numbers = std::move(kerning.numbers);
  }
  inputs.run_font_names.reserve(runs.size());
  for (const auto& run : runs) {
    inputs.run_font_names.push_back(photoshop_font_name_for_run(run.family, run.style, run.bold, run.italic));
  }
  inputs.runs = std::move(runs);
  inputs.paragraph_runs = std::move(paragraph_runs);
  return inputs;
}

bool text_layer_keeps_photoshop_type_block(const Layer& layer) {
  if (layer_keeps_dynamic_text(layer)) {
    return true;
  }
  const auto text = layer_metadata_value(layer, kLayerMetadataText);
  return text.has_value() && (!text->empty() || text_layer_has_contour(layer)) && should_preserve_imported_text_geometry(layer) &&
         photoshop_type_tool_payload_from_template(layer, *text).has_value();
}

std::optional<std::vector<std::uint8_t>> photoshop_type_tool_payload_for_layer(const Layer& layer,
                                                                               const Rect& bounds,
                                                                               std::optional<std::int32_t> text_index_override) {
  const auto text = layer_metadata_value(layer, kLayerMetadataText);
  if (!text.has_value() || (text->empty() && !text_layer_has_contour(layer))) {
    return std::nullopt;
  }
  if (!text_index_override.has_value()) {
    if (auto dynamic_payload = dynamic_type_tool_payload_for_layer(layer); dynamic_payload.has_value()) {
      return dynamic_payload;
    }
  }
  if (should_preserve_imported_text_geometry(layer)) {
    if (auto templated_payload = photoshop_type_tool_payload_from_template(layer, *text);
        templated_payload.has_value()) {
      if (text_index_override.has_value()) {
        override_text_index_in_payload(*templated_payload, *text_index_override);
      }
      return templated_payload;
    }
  }
  const auto inputs = text_engine_inputs_for_layer(layer, bounds);
  if (!inputs.has_value()) {
    return std::nullopt;
  }
  const auto& runs = inputs->layer_runs;
  const auto& paragraph_runs = inputs->paragraph_runs;
  auto text_bounds = bounds;
  const auto boxed_text = inputs->boxed;
  if (boxed_text) {
    text_bounds.width = static_cast<int>(std::lround(inputs->box_width));
    text_bounds.height = static_cast<int>(std::lround(inputs->box_height));
  }
  const auto warp = text_warp_from_layer(layer);
  const bool warp_active = warp.has_value() && !text_warp_is_identity(*warp);
  auto geometry = text_geometry_for_layer(layer, text_bounds, boxed_text,
                                          warp_active ? &*warp : nullptr);
  if (text_index_override.has_value()) {
    geometry.text_index = *text_index_override;
  }
  if (inputs->path.has_value()) {
    // Photoshop records path text in the TySh as a box holding the contour's bounds, in the
    // text-local space its transform maps (docs/path-text.md); the contour is in the Txt2 frame.
    if (const auto contour_bounds = inputs->path->bounds()) {
      geometry.box_bounds.left = contour_bounds->left;
      geometry.box_bounds.top = contour_bounds->top;
      geometry.box_bounds.right = contour_bounds->right;
      geometry.box_bounds.bottom = contour_bounds->bottom;
    }
  }
  if (boxed_text && !warp_active && !inputs->area.has_value() && !inputs->path.has_value() &&
      !should_preserve_imported_text_geometry(layer)) {
    // The geometry was laid out on the whole-pixel box; the file's fractional size
    // (text_engine_inputs_for_layer) goes into the box's far edges.
    const auto extra_width = inputs->box_width - static_cast<double>(text_bounds.width);
    const auto extra_height = inputs->box_height - static_cast<double>(text_bounds.height);
    if (std::abs(extra_width) <= 1.0 && std::abs(extra_height) <= 1.0) {
      geometry.bounds.right += extra_width;
      geometry.bounds.bottom += extra_height;
      geometry.box_bounds.right += extra_width;
      geometry.box_bounds.bottom += extra_height;
    }
  }
  const auto anti_alias_metadata = layer_metadata_value(layer, kLayerMetadataTextAntiAlias);
  const auto anti_alias = anti_alias_metadata.has_value() ? parse_int_or(*anti_alias_metadata, 3) : 3;
  const bool photoshop_layout =
      layer_metadata_value(layer, kLayerMetadataTextLayoutMode).value_or(std::string_view{}) == kTextLayoutModePhotoshop;
  const auto engine_data = engine_data_for_text(inputs->text, runs, paragraph_runs, boxed_text, geometry.box_bounds,
                                                anti_alias, geometry.vertical, photoshop_layout);
  const auto& descriptor_text = inputs->text;

  const auto build_payload = [&](std::span<const std::uint8_t> engine_bytes) {
    BigEndianWriter writer;
    writer.write_u16(1);
    for (const auto value : geometry.transform) {
      write_f64(writer, value);
    }
    writer.write_u16(50);
    writer.write_u32(16);
    write_text_descriptor(writer, descriptor_text, engine_bytes, geometry, anti_alias);
    writer.write_u16(1);
    writer.write_u32(16);
    write_warp_descriptor(writer, warp_active ? &*warp : nullptr);
    if (warp_active) {
      // Photoshop stores the warp's reference box (the text 'bounds') as four
      // big-endian float32s in the TySh tail when warped, zeros otherwise.
      write_f32(writer, static_cast<float>(geometry.bounds.left));
      write_f32(writer, static_cast<float>(geometry.bounds.top));
      write_f32(writer, static_cast<float>(geometry.bounds.right));
      write_f32(writer, static_cast<float>(geometry.bounds.bottom));
    } else {
      for (const auto value : geometry.tail_bounds) {
        write_i32(writer, value);
      }
    }
    return writer.bytes();
  };
  auto payload = build_payload(engine_data);
  if ((payload.size() % 2U) != 0U) {
    // The TySh tail is read end-anchored (last 16 bytes) by Photoshop and by
    // Patchy's own reader, so the even-length envelope pad must never land
    // after it. Keep the body itself even instead: engine data tolerates
    // trailing whitespace, and Photoshop never writes an odd TySh either.
    auto padded_engine_data = engine_data;
    padded_engine_data.push_back('\n');
    payload = build_payload(padded_engine_data);
  }
  return payload;
}

bool should_write_generated_text_block(const EncodedLayer& encoded) {
  if (encoded.layer == nullptr || encoded.kind != EncodedLayerKind::Pixel || !layer_is_text(*encoded.layer)) {
    return false;
  }
  const auto raster_status = layer_metadata_value(*encoded.layer, kLayerMetadataTextRasterStatus).value_or(std::string_view{});
  if ((raster_status == "psd_raster_preview" || raster_status == "placeholder") &&
      !text_transform_overrides_psd_template(*encoded.layer)) {
    return false;
  }
  return layer_metadata_value(*encoded.layer, kLayerMetadataText).has_value();
}

std::vector<PsdTextStyleRun> text_style_runs_from_layer(const Layer& layer) {
  const auto text = layer_metadata_value(layer, kLayerMetadataText);
  if (!text.has_value()) {
    return {};
  }
  return text_runs_for_layer(layer, *text);
}

std::vector<PsdTextParagraphRun> text_paragraph_runs_from_layer(const Layer& layer) {
  const auto text = layer_metadata_value(layer, kLayerMetadataText);
  if (!text.has_value()) {
    return {};
  }
  return paragraph_runs_for_layer(layer, *text);
}

}  // namespace patchy::psd
