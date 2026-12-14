#include "formats/pdf_transparency_groups.hpp"

#include "formats/miniz/miniz.h"
#include "formats/pdf_file.hpp"
#include "formats/pdf_syntax.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <map>
#include <set>
#include <span>
#include <string_view>
#include <utility>

namespace patchy::pdf {
namespace {

// 23101 is not a multiple of 257, so no 8-bit component (which widens to n * 257) lands
// on it, and the nearest ones (89 and 90) are more than 28 steps away.
constexpr std::uint16_t kMarkerRed = 23101;

// Up to nine decimals, never an exponent and never the C locale's decimal point.
std::string number_text(double value) {
  if (!std::isfinite(value) || std::abs(value) > 1e15) {
    return "0";
  }
  const double magnitude = std::abs(value);
  double whole = std::floor(magnitude);
  auto fraction = static_cast<std::uint64_t>(std::llround((magnitude - whole) * 1e9));
  if (fraction >= 1000000000ULL) {
    whole += 1.0;
    fraction = 0;
  }
  std::string text = std::to_string(static_cast<std::uint64_t>(whole));
  if (fraction != 0) {
    std::string digits = std::to_string(fraction);
    digits.insert(0, 9 - digits.size(), '0');
    while (digits.back() == '0') {
      digits.pop_back();
    }
    text += '.';
    text += digits;
  }
  if (value < 0.0 && (whole != 0.0 || fraction != 0)) {
    text.insert(0, 1, '-');
  }
  return text;
}

void append_name(std::string_view name, std::string& out) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  out += '/';
  for (const char raw : name) {
    const auto c = static_cast<unsigned char>(raw);
    if (c > 32 && c < 127 && c != '#' && is_regular(c)) {
      out += raw;
    } else {
      out += '#';
      out += kHex[c >> 4];
      out += kHex[c & 15];
    }
  }
}

// A parsed object back as PDF syntax. Streams are never written this way (their
// dictionaries are, by the callers that rebuild one).
void serialize(const Object& object, std::string& out) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  if (object.is_boolean()) {
    out += object.boolean() ? "true" : "false";
  } else if (object.is_integer()) {
    out += std::to_string(object.integer());
  } else if (object.is_real()) {
    out += number_text(object.number());
  } else if (object.is_name()) {
    append_name(object.name(), out);
  } else if (object.is_string()) {
    out += '<';
    for (const char raw : object.string()) {
      const auto c = static_cast<unsigned char>(raw);
      out += kHex[c >> 4];
      out += kHex[c & 15];
    }
    out += '>';
  } else if (const auto reference = object.reference(); reference.has_value()) {
    out += std::to_string(reference->number) + " " + std::to_string(reference->generation) + " R";
  } else if (const auto* array = object.array(); array != nullptr) {
    out += '[';
    for (const auto& item : *array) {
      out += ' ';
      serialize(item, out);
    }
    out += " ]";
  } else if (const auto* dictionary = object.dictionary(); dictionary != nullptr) {
    out += "<<";
    for (const auto& [key, value] : *dictionary) {
      out += '\n';
      append_name(key, out);
      out += ' ';
      serialize(value, out);
    }
    out += "\n>>";
  } else {
    out += "null";
  }
}

std::string serialized(const Dictionary& dictionary) {
  std::string out;
  serialize(Object(dictionary), out);
  return out;
}

std::vector<std::uint8_t> deflate(std::span<const std::uint8_t> data) {
  mz_ulong bound = mz_compressBound(static_cast<mz_ulong>(data.size()));
  std::vector<std::uint8_t> result(bound);
  if (mz_compress2(result.data(), &bound, data.data(), static_cast<mz_ulong>(data.size()), MZ_DEFAULT_LEVEL) !=
      MZ_OK) {
    return {};
  }
  result.resize(bound);
  return result;
}

std::vector<std::uint8_t> deflate(std::string_view text) {
  return deflate(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

// --- the cross-reference table -------------------------------------------------

struct XrefTable {
  std::size_t offset{0};  // of the "xref" keyword
  // By object number; nullopt for a free entry.
  std::vector<std::optional<std::size_t>> objects;
};

bool read_digits(const std::vector<std::uint8_t>& bytes, std::size_t& pos, std::size_t& value) {
  while (pos < bytes.size() && (bytes[pos] == ' ' || bytes[pos] == '\r' || bytes[pos] == '\n')) {
    ++pos;
  }
  const std::size_t start = pos;
  value = 0;
  while (pos < bytes.size() && bytes[pos] >= '0' && bytes[pos] <= '9' && pos - start < 18) {
    value = value * 10 + static_cast<std::size_t>(bytes[pos] - '0');
    ++pos;
  }
  return pos > start;
}

bool starts_with(const std::vector<std::uint8_t>& bytes, std::size_t pos, std::string_view text) {
  return pos + text.size() <= bytes.size() &&
         std::equal(text.begin(), text.end(), bytes.begin() + static_cast<std::ptrdiff_t>(pos));
}

// One section that starts at object 0 and is followed by the trailer: what QPdfWriter
// writes. Anything else is not this pass's file.
std::optional<XrefTable> read_xref_table(const std::vector<std::uint8_t>& bytes) {
  constexpr std::string_view kStart = "startxref";
  if (bytes.size() < kStart.size()) {
    return std::nullopt;
  }
  std::size_t start = std::string::npos;
  for (std::size_t i = bytes.size() - kStart.size() + 1; i-- > 0;) {
    if (starts_with(bytes, i, kStart)) {
      start = i;
      break;
    }
  }
  if (start == std::string::npos) {
    return std::nullopt;
  }
  XrefTable table;
  std::size_t cursor = start + kStart.size();
  if (!read_digits(bytes, cursor, table.offset) || !starts_with(bytes, table.offset, "xref")) {
    return std::nullopt;
  }
  cursor = table.offset + 4;
  std::size_t first = 0;
  std::size_t count = 0;
  if (!read_digits(bytes, cursor, first) || !read_digits(bytes, cursor, count) || first != 0 || count == 0 ||
      count > 50'000'000) {
    return std::nullopt;
  }
  while (cursor < bytes.size() && (bytes[cursor] == ' ' || bytes[cursor] == '\r' || bytes[cursor] == '\n')) {
    ++cursor;
  }
  if (cursor + count * 20 > bytes.size()) {
    return std::nullopt;
  }
  table.objects.resize(count);
  for (std::size_t index = 0; index < count; ++index) {
    const std::size_t entry = cursor + index * 20;
    std::size_t offset = 0;
    for (std::size_t digit = 0; digit < 10; ++digit) {
      const auto c = bytes[entry + digit];
      if (c < '0' || c > '9') {
        return std::nullopt;
      }
      offset = offset * 10 + static_cast<std::size_t>(c - '0');
    }
    const auto kind = bytes[entry + 17];
    if (kind == 'n') {
      if (offset >= table.offset) {
        return std::nullopt;
      }
      table.objects[index] = offset;
    } else if (kind != 'f') {
      return std::nullopt;
    }
  }
  cursor += count * 20;
  while (cursor < bytes.size() && (bytes[cursor] == ' ' || bytes[cursor] == '\r' || bytes[cursor] == '\n')) {
    ++cursor;
  }
  if (!starts_with(bytes, cursor, "trailer")) {
    return std::nullopt;  // a second subsection
  }
  return table;
}

// --- content streams -------------------------------------------------------------

struct Matrix {
  double a{1.0};
  double b{0.0};
  double c{0.0};
  double d{1.0};
  double e{0.0};
  double f{0.0};
};

// `m cm`: the new matrix is m followed by the current one.
Matrix concatenated(const Matrix& m, const Matrix& ctm) {
  return Matrix{m.a * ctm.a + m.b * ctm.c,         m.a * ctm.b + m.b * ctm.d,
                m.c * ctm.a + m.d * ctm.c,         m.c * ctm.b + m.d * ctm.d,
                m.e * ctm.a + m.f * ctm.c + ctm.e, m.e * ctm.b + m.f * ctm.d + ctm.f};
}

std::optional<Matrix> inverted(const Matrix& m) {
  const double determinant = m.a * m.d - m.b * m.c;
  if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12) {
    return std::nullopt;
  }
  return Matrix{m.d / determinant,
                -m.b / determinant,
                -m.c / determinant,
                m.a / determinant,
                (m.c * m.f - m.d * m.e) / determinant,
                (m.b * m.e - m.a * m.f) / determinant};
}

std::string matrix_text(const Matrix& m) {
  return number_text(m.a) + " " + number_text(m.b) + " " + number_text(m.c) + " " + number_text(m.d) + " " +
         number_text(m.e) + " " + number_text(m.f);
}

std::string group_state_name(std::uint32_t id) { return "PGS" + std::to_string(id); }
std::string group_form_name(std::uint32_t id) { return "PFm" + std::to_string(id); }

std::optional<std::uint32_t> marker_id(const std::vector<double>& rgb) {
  const auto component = [](double value) -> std::optional<std::uint32_t> {
    const double scaled = value * 65535.0;
    const double rounded = std::round(scaled);
    if (!(rounded >= 0.0 && rounded <= 65535.0) || std::abs(scaled - rounded) > 0.25) {
      return std::nullopt;
    }
    return static_cast<std::uint32_t>(rounded);
  };
  const auto red = component(rgb[0]);
  const auto green = component(rgb[1]);
  const auto blue = component(rgb[2]);
  if (!red.has_value() || *red != kMarkerRed || !green.has_value() || !blue.has_value()) {
    return std::nullopt;
  }
  return (*green << 16U) | *blue;
}

struct RewrittenContent {
  bool ok{false};
  std::string content;
  std::vector<std::uint32_t> groups;  // the markers found, in order
  Matrix page_matrix;                 // the matrix in force at the stream's first `q`
};

// Replaces every marker (a path filled while the fill colour is a marker colour) with
// the Do of its group. The CTM is followed through q, Q and cm so the group, whose own
// content starts from the page's default space, is drawn back in that space.
RewrittenContent rewrite_markers(std::span<const std::uint8_t> content) {
  RewrittenContent result;
  struct State {
    Matrix ctm;
    std::optional<std::uint32_t> marker;
  };
  State state;
  std::vector<State> stack;
  std::vector<double> numbers;
  bool operands_numeric = true;
  std::optional<std::size_t> operands_begin;
  std::optional<std::size_t> path_begin;
  bool saw_first_save = false;
  std::size_t copied = 0;
  const auto text = [&content](std::size_t begin, std::size_t end) {
    return std::string_view(reinterpret_cast<const char*>(content.data()) + begin, end - begin);
  };

  Lexer lexer(content);
  for (;;) {
    lexer.skip_whitespace_and_comments();
    const std::size_t token_begin = lexer.position();
    auto token = lexer.next();
    if (!token.has_value()) {
      break;
    }
    if (!token->is_keyword()) {
      if (!operands_begin.has_value()) {
        operands_begin = token_begin;
      }
      if (token->object.is_number()) {
        numbers.push_back(token->object.number());
      } else {
        operands_numeric = false;
      }
      continue;
    }
    const std::string& op = token->keyword;
    const std::size_t token_end = lexer.position();
    const std::size_t operation_begin = operands_begin.value_or(token_begin);
    if (op == "BI") {
      return result;  // inline image data is not tokens; Qt never writes one
    }
    if (op == "q") {
      if (!saw_first_save) {
        saw_first_save = true;
        result.page_matrix = state.ctm;
      }
      stack.push_back(state);
    } else if (op == "Q") {
      if (stack.empty()) {
        return result;
      }
      state = stack.back();
      stack.pop_back();
    } else if (op == "cm") {
      if (!operands_numeric || numbers.size() != 6) {
        return result;
      }
      state.ctm = concatenated(Matrix{numbers[0], numbers[1], numbers[2], numbers[3], numbers[4], numbers[5]},
                               state.ctm);
    } else if (op == "scn" || op == "sc" || op == "rg") {
      state.marker = operands_numeric && numbers.size() == 3 ? marker_id(numbers) : std::nullopt;
    } else if (op == "cs" || op == "g" || op == "k") {
      state.marker.reset();
    } else if (op == "m" || op == "re" || op == "l" || op == "c" || op == "v" || op == "y" || op == "h") {
      if (!path_begin.has_value()) {
        path_begin = operation_begin;
      }
    } else if (op == "f" || op == "F" || op == "f*" || op == "B" || op == "B*" || op == "b" || op == "b*") {
      if (state.marker.has_value() && path_begin.has_value()) {
        const auto back = inverted(state.ctm);
        if (!back.has_value()) {
          return result;
        }
        result.content.append(text(copied, *path_begin));
        result.content += "q " + matrix_text(*back) + " cm /" + group_state_name(*state.marker) + " gs /" +
                          group_form_name(*state.marker) + " Do Q\n";
        result.groups.push_back(*state.marker);
        copied = token_end;
      }
      path_begin.reset();
    } else if (op == "S" || op == "s" || op == "n") {
      path_begin.reset();
    }
    numbers.clear();
    operands_numeric = true;
    operands_begin.reset();
  }
  result.content.append(text(copied, content.size()));
  result.ok = true;
  return result;
}

// --- assembly ----------------------------------------------------------------------

struct PageInfo {
  Reference page;
  Reference contents;
  Reference resources;
  std::optional<std::uint32_t> group;  // the group drawn on this page, when it is one
  std::array<double, 4> media_box{};
  RewrittenContent content;
};

std::string stream_object(const std::string& dictionary_entries, std::span<const std::uint8_t> data) {
  std::string body = "<< " + dictionary_entries + " /Length " + std::to_string(data.size()) + " >>\nstream\n";
  body.append(reinterpret_cast<const char*>(data.data()), data.size());
  body += "\nendstream";
  return body;
}

std::string box_text(const std::array<double, 4>& box) {
  return "[" + number_text(box[0]) + " " + number_text(box[1]) + " " + number_text(box[2]) + " " +
         number_text(box[3]) + "]";
}

bool blend_mode_name_is_plain(std::string_view name) {
  return !name.empty() && std::all_of(name.begin(), name.end(), [](char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
  });
}

}  // namespace

TransparencyMarkerColor transparency_marker_color(std::uint32_t id) noexcept {
  return TransparencyMarkerColor{kMarkerRed, static_cast<std::uint16_t>(id >> 16U),
                                 static_cast<std::uint16_t>(id & 0xFFFFU)};
}

bool apply_transparency_groups(std::vector<std::uint8_t>& bytes, const TransparencyPlan& plan) {
  if (plan.empty()) {
    return true;
  }
  std::vector<std::string> notices;
  const auto file = File::open(bytes, &notices);
  if (!file.has_value() || file->is_encrypted() || !notices.empty()) {
    return false;
  }
  const auto table = read_xref_table(bytes);
  if (!table.has_value()) {
    return false;
  }

  // The groups of the plan, and the page each is drawn on.
  std::map<std::uint32_t, const TransparencyGroup*> groups;
  for (const auto& group : plan.groups) {
    if (!blend_mode_name_is_plain(group.blend_mode) || !groups.emplace(group.id, &group).second) {
      return false;
    }
    if (group.mask.has_value() &&
        (group.mask->width <= 0 || group.mask->height <= 0 ||
         group.mask->gray.size() !=
             static_cast<std::size_t>(group.mask->width) * static_cast<std::size_t>(group.mask->height))) {
      return false;
    }
  }

  // The page tree as Qt writes it: one node whose kids are the pages.
  const auto pages_reference = file->catalog().get("Pages").reference();
  if (!pages_reference.has_value()) {
    return false;
  }
  const Object& pages_node = file->object(*pages_reference);
  const auto* kids = file->get(pages_node, "Kids").array();
  if (pages_node.dictionary() == nullptr || kids == nullptr || kids->size() != plan.pages.size()) {
    return false;
  }
  std::vector<PageInfo> pages(kids->size());
  std::map<std::uint32_t, std::size_t> group_pages;
  std::set<std::uint32_t> object_numbers_in_use;
  for (std::size_t index = 0; index < pages.size(); ++index) {
    auto& info = pages[index];
    const auto page_reference = (*kids)[index].reference();
    if (!page_reference.has_value()) {
      return false;
    }
    const Object& page = file->object(*page_reference);
    const auto contents = page.get("Contents").reference();
    const auto resources = page.get("Resources").reference();
    const auto media_box = file->numbers(file->get(page, "MediaBox"));
    if (file->get(page, "Type").name() != "Page" || !contents.has_value() || !resources.has_value() ||
        media_box.size() != 4) {
      return false;
    }
    info.page = *page_reference;
    info.contents = *contents;
    info.resources = *resources;
    info.group = plan.pages[index];
    std::copy(media_box.begin(), media_box.end(), info.media_box.begin());
    if (!object_numbers_in_use.insert(info.page.number).second ||
        !object_numbers_in_use.insert(info.contents.number).second) {
      return false;
    }
    if (info.group.has_value()) {
      if (!groups.contains(*info.group) || !group_pages.emplace(*info.group, index).second) {
        return false;
      }
    }
    const Object& stream = file->object(info.contents);
    if (stream.stream() == nullptr) {
      return false;
    }
    const auto chain = file->filter_chain(stream);
    if (!chain.empty() && (chain.size() != 1 || chain.front().kind != FilterKind::Flate)) {
      return false;
    }
    const auto decoded = file->stream_data(stream);
    if (!decoded.error.empty() || decoded.image_codec != FilterKind::None) {
      return false;
    }
    info.content = rewrite_markers(decoded.data);
    if (!info.content.ok) {
      return false;
    }
  }
  if (group_pages.size() != groups.size() ||
      std::none_of(pages.begin(), pages.end(), [](const PageInfo& page) { return !page.group.has_value(); })) {
    return false;
  }
  // Every marker names a group of the plan, and no group is drawn twice.
  std::set<std::uint32_t> drawn;
  for (const auto& page : pages) {
    for (const auto id : page.content.groups) {
      if (!groups.contains(id) || !drawn.insert(id).second) {
        return false;
      }
    }
  }

  // New and replaced objects. A group whose marker Qt never wrote (everything clipped
  // away) keeps its page's objects, unused; its page still leaves the tree.
  auto next_object = static_cast<std::uint32_t>(table->objects.size());
  std::map<std::uint32_t, std::string> replaced;
  std::vector<std::pair<std::uint32_t, std::string>> added;
  std::map<std::uint32_t, std::uint32_t> state_objects;  // group id -> its ExtGState
  for (const auto id : drawn) {
    const TransparencyGroup& group = *groups.at(id);
    const PageInfo& page = pages[group_pages.at(id)];
    std::string state = "<< /Type /ExtGState /BM /" + group.blend_mode + " /ca " +
                        number_text(std::clamp(group.opacity, 0.0, 1.0)) + " /AIS false";
    if (group.mask.has_value()) {
      const auto& mask = *group.mask;
      const auto image_data = deflate(std::span<const std::uint8_t>(mask.gray));
      if (image_data.empty()) {
        return false;
      }
      const std::uint32_t image_object = next_object++;
      added.emplace_back(image_object,
                         stream_object("/Type /XObject /Subtype /Image /Width " + std::to_string(mask.width) +
                                           " /Height " + std::to_string(mask.height) +
                                           " /ColorSpace /DeviceGray /BitsPerComponent 8 /Filter /FlateDecode",
                                       image_data));
      // The mask is drawn in the space the gs is executed in, which is the page's default
      // space (the marker's replacement undoes the CTM first): the page matrix, then the
      // image's place in device space.
      const std::string mask_content =
          "q " + matrix_text(page.content.page_matrix) + " cm " +
          matrix_text(Matrix{mask.device_matrix[0], mask.device_matrix[1], mask.device_matrix[2],
                             mask.device_matrix[3], mask.device_matrix[4], mask.device_matrix[5]}) +
          " cm /Im0 Do Q\n";
      const std::uint32_t form_object = next_object++;
      added.emplace_back(
          form_object,
          stream_object("/Type /XObject /Subtype /Form /FormType 1 /BBox " + box_text(page.media_box) +
                            " /Group << /S /Transparency /CS /DeviceGray /I true >> /Resources << /XObject << /Im0 " +
                            std::to_string(image_object) + " 0 R >> >>",
                        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(mask_content.data()),
                                                      mask_content.size())));
      state += " /SMask << /Type /Mask /S /Luminosity /G " + std::to_string(form_object) + " 0 R /BC [" +
               number_text(static_cast<double>(mask.outside) / 255.0) + "] >>";
    }
    state += " >>";
    const std::uint32_t state_object = next_object++;
    added.emplace_back(state_object, std::move(state));
    state_objects.emplace(id, state_object);
  }

  std::vector<Object> real_pages;
  for (const auto& page : pages) {
    const bool is_drawn_group = page.group.has_value() && drawn.contains(*page.group);
    if (is_drawn_group || !page.content.groups.empty()) {
      const auto data = deflate(page.content.content);
      if (data.empty()) {
        return false;
      }
      std::string entries = "/Filter /FlateDecode";
      if (is_drawn_group) {
        entries = "/Type /XObject /Subtype /Form /FormType 1 /BBox " + box_text(page.media_box) +
                  " /Group << /S /Transparency /CS /DeviceRGB /I " +
                  (groups.at(*page.group)->isolated ? "true" : "false") + " >> /Resources " +
                  std::to_string(page.resources.number) + " " + std::to_string(page.resources.generation) +
                  " R /Filter /FlateDecode";
      }
      replaced[page.contents.number] = stream_object(entries, data);
    }
    if (!page.content.groups.empty()) {
      // The names the rewritten content uses, added to the page's own resources (a group
      // page keeps the resources object it was painted with).
      const Object& resources = file->object(page.resources);
      const auto* dictionary = resources.dictionary();
      if (dictionary == nullptr || resources.stream() != nullptr) {
        return false;
      }
      Dictionary updated = *dictionary;
      const auto sub_dictionary = [&](std::string_view key) {
        const auto* found = file->get(resources, key).dictionary();
        return found != nullptr ? *found : Dictionary{};
      };
      Dictionary states = sub_dictionary("ExtGState");
      Dictionary xobjects = sub_dictionary("XObject");
      for (const auto id : page.content.groups) {
        states[group_state_name(id)] = Object(Reference{state_objects.at(id), 0});
        const auto& form = pages[group_pages.at(id)].contents;
        xobjects[group_form_name(id)] = Object(form);
      }
      updated["ExtGState"] = Object(std::move(states));
      updated["XObject"] = Object(std::move(xobjects));
      // Two pages sharing one resources object would each rebuild it from the original.
      if (replaced.contains(page.resources.number)) {
        return false;
      }
      replaced[page.resources.number] = serialized(updated);
    }
    if (page.group.has_value()) {
      replaced[page.page.number] = "null";
      continue;
    }
    real_pages.emplace_back(page.page);
    const Object& page_object = file->object(page.page);
    Dictionary updated = *page_object.dictionary();
    if (!updated.contains("Group")) {
      // Blend modes composite in the page group's space: say RGB, as every paint here is.
      Dictionary page_group;
      page_group["S"] = Object(Object::Name{"Transparency"});
      page_group["CS"] = Object(Object::Name{"DeviceRGB"});
      updated["Group"] = Object(std::move(page_group));
      replaced[page.page.number] = serialized(updated);
    }
  }
  {
    Dictionary updated = *pages_node.dictionary();
    updated["Count"] = Object(static_cast<std::int64_t>(real_pages.size()));
    updated["Kids"] = Object(std::move(real_pages));
    replaced[pages_reference->number] = serialized(updated);
  }

  // Rebuild the file: every object at its old number, in its old order, then the new
  // ones, then one table.
  std::vector<std::pair<std::size_t, std::uint32_t>> order;  // offset, number
  for (std::uint32_t number = 0; number < table->objects.size(); ++number) {
    if (table->objects[number].has_value()) {
      order.emplace_back(*table->objects[number], number);
    }
  }
  std::sort(order.begin(), order.end());
  if (order.empty()) {
    return false;
  }
  for (const auto& [offset, number] : order) {
    std::size_t cursor = offset;
    std::size_t parsed = 0;
    if (!read_digits(bytes, cursor, parsed) || parsed != number) {
      return false;  // the table does not point at this object
    }
  }
  for (const auto& [number, body] : replaced) {
    if (number >= table->objects.size() || !table->objects[number].has_value()) {
      return false;
    }
  }
  std::vector<std::uint8_t> out;
  out.reserve(bytes.size() + 4096);
  const auto append = [&out](std::string_view text) { out.insert(out.end(), text.begin(), text.end()); };
  out.insert(out.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(order.front().first));
  std::vector<std::optional<std::size_t>> offsets(next_object);
  for (std::size_t index = 0; index < order.size(); ++index) {
    const auto [offset, number] = order[index];
    const std::size_t end = index + 1 < order.size() ? order[index + 1].first : table->offset;
    offsets[number] = out.size();
    if (const auto found = replaced.find(number); found != replaced.end()) {
      append(std::to_string(number) + " 0 obj\n");
      append(found->second);
      append("\nendobj\n");
    } else {
      out.insert(out.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                 bytes.begin() + static_cast<std::ptrdiff_t>(end));
    }
  }
  for (const auto& [number, body] : added) {
    offsets[number] = out.size();
    append(std::to_string(number) + " 0 obj\n");
    append(body);
    append("\nendobj\n");
  }
  const std::size_t xref_offset = out.size();
  append("xref\n0 " + std::to_string(offsets.size()) + "\n");
  for (std::size_t number = 0; number < offsets.size(); ++number) {
    char entry[32];
    if (offsets[number].has_value()) {
      if (*offsets[number] > 9'999'999'999ULL) {
        return false;
      }
      std::snprintf(entry, sizeof(entry), "%010llu 00000 n \n", static_cast<unsigned long long>(*offsets[number]));
    } else {
      std::snprintf(entry, sizeof(entry), "0000000000 65535 f \n");
    }
    append(entry);
  }
  const auto* trailer = file->trailer().dictionary();
  if (trailer == nullptr) {
    return false;
  }
  Dictionary updated_trailer = *trailer;
  updated_trailer.erase("Prev");
  updated_trailer.erase("XRefStm");
  updated_trailer["Size"] = Object(static_cast<std::int64_t>(offsets.size()));
  append("trailer\n" + serialized(updated_trailer) + "\nstartxref\n" + std::to_string(xref_offset) + "\n%%EOF\n");
  bytes = std::move(out);
  return true;
}

}  // namespace patchy::pdf
