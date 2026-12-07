#include "formats/illustrator_file.hpp"

#include "formats/pdf_content.hpp"
#include "formats/pdf_file.hpp"
#include "formats/pdf_syntax.hpp"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>

namespace patchy::formats {
namespace {

// The words every version of the note has, in the form normalized() gives them.
constexpr std::string_view kWithoutContentPhrase = "saved without pdf content";

// Lower-case ASCII with every run of anything else collapsed to one space, so the phrase
// is found whether the note's lines are separate strings, separate runs, or kerned apart.
std::string normalized(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  bool pending_space = false;
  for (const char raw : text) {
    const auto character = static_cast<unsigned char>(raw);
    const bool letter = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
                        (character >= '0' && character <= '9');
    if (!letter) {
      pending_space = !out.empty();
      continue;
    }
    if (pending_space) {
      out.push_back(' ');
      pending_space = false;
    }
    out.push_back(static_cast<char>(character >= 'A' && character <= 'Z' ? character - 'A' + 'a' : character));
  }
  return out;
}

// The page as a reader finds it: every run of text, joined.
struct TextSink final : pdf::ContentSink {
  std::string text;
  void on_path(const pdf::PaintedPath&) override {}
  void on_text(const pdf::TextRun& run) override {
    text += run.utf8;
    text.push_back(' ');
  }
  void on_image(const pdf::PlacedImage&) override {}
  void on_shading(std::shared_ptr<const pdf::ResolvedShading>, const VectorPath&) override {}
  void on_notice(const std::string&) override {}
};

// The note is a paragraph of text: a page whose own content is longer than this is artwork,
// and is not walked a second time just to learn that.
constexpr std::size_t kLongestNoteContentBytes = 64U * 1024U;

std::vector<std::uint8_t> page_content(const pdf::File& file, const pdf::Page& page) {
  std::vector<std::uint8_t> content;
  const auto append = [&](const pdf::Object& stream_object) {
    const auto data = file.stream_data(stream_object);
    content.insert(content.end(), data.data.begin(), data.data.end());
    content.push_back('\n');
  };
  const auto& contents = file.get(page.dict, "Contents");
  if (contents.stream() != nullptr) {
    append(contents);
  } else if (const auto* array = contents.array(); array != nullptr) {
    for (const auto& entry : *array) {
      if (const auto& stream_object = file.resolve(entry); stream_object.stream() != nullptr) {
        append(stream_object);
      }
      if (content.size() > kLongestNoteContentBytes) {
        break;
      }
    }
  }
  return content;
}

// The strings of the page's own content stream as they are written, for a note whose font
// gives the interpreter nothing to turn into Unicode: in a simple encoding the bytes are
// the letters.
std::string content_string_operands(const std::vector<std::uint8_t>& content) {
  std::string text;
  pdf::Lexer lexer(content);
  // A page of text is a few hundred tokens; the cap only bounds a file that is not one.
  for (int tokens = 0; tokens < 100000; ++tokens) {
    const auto before = lexer.position();
    const auto token = lexer.next();
    if (!token.has_value() || lexer.position() == before) {
      break;
    }
    if (token->is_keyword()) {
      continue;
    }
    if (token->object.is_string()) {
      text += token->object.string();
    } else if (const auto* array = token->object.array(); array != nullptr) {
      // A TJ array is one stretch of text cut up for kerning: no gaps between its strings.
      for (const auto& entry : *array) {
        if (entry.is_string()) {
          text += entry.string();
        }
      }
    } else {
      continue;
    }
    text.push_back(' ');
  }
  return text;
}

// Every keyword of `content` in order, with the name operand that precedes a `Do`. False
// when the stream holds more tokens than a note page or its form ever does.
struct Operator {
  std::string keyword;
  std::string name;  // the XObject of a Do
};
bool operators_of(std::span<const std::uint8_t> content, std::vector<Operator>& out) {
  pdf::Lexer lexer(content);
  std::string last_name;
  for (int tokens = 0; tokens < 20000; ++tokens) {
    const auto before = lexer.position();
    const auto token = lexer.next();
    if (!token.has_value() || lexer.position() == before) {
      return true;
    }
    if (!token->is_keyword()) {
      last_name = token->object.is_name() ? std::string(token->object.name()) : std::string();
      continue;
    }
    out.push_back(Operator{token->keyword, token->keyword == "Do" ? last_name : std::string()});
    last_name.clear();
  }
  return false;
}

bool one_of(std::string_view keyword, std::initializer_list<std::string_view> set) {
  return std::find(set.begin(), set.end(), keyword) != set.end();
}

// The page Illustrator writes in place of artwork, recognized by its shape so the language
// of the note does not matter (Illustrator 31 files, every compatibility level from 9 up):
// an Illustrator page (/PieceInfo /Illustrator) whose own content only clips and draws ONE
// form XObject, once or tiled across the page, and that form holds nothing but text. Real
// artwork never looks like this: its content opens with a layer's marked-content operator
// (/OC or /Layer ... BDC), which is not among the operators accepted here.
bool page_is_only_a_tiled_text_form(const pdf::File& file, const pdf::Page& page,
                                    const std::vector<std::uint8_t>& content) {
  if (!file.get(file.get(page.dict, "PieceInfo"), "Illustrator").is_dictionary()) {
    return false;
  }
  std::vector<Operator> page_operators;
  if (!operators_of(content, page_operators)) {
    return false;
  }
  std::string form_name;
  for (const auto& op : page_operators) {
    if (op.keyword == "Do") {
      if (op.name.empty() || (!form_name.empty() && op.name != form_name)) {
        return false;
      }
      form_name = op.name;
    } else if (!one_of(op.keyword, {"q", "Q", "re", "W", "W*", "n", "cm", "TL", "gs"})) {
      return false;
    }
  }
  if (form_name.empty()) {
    return false;
  }
  const auto& form = file.get(file.get(page.resources, "XObject"), form_name);
  if (form.stream() == nullptr || file.get(form, "Subtype").name() != "Form") {
    return false;
  }
  const auto form_data = file.stream_data(form);
  if (form_data.data.size() > kLongestNoteContentBytes) {
    return false;
  }
  std::vector<Operator> form_operators;
  if (!operators_of(form_data.data, form_operators)) {
    return false;
  }
  bool shows_text = false;
  for (const auto& op : form_operators) {
    if (one_of(op.keyword, {"Tj", "TJ", "'", "\""})) {
      shows_text = true;
    } else if (!one_of(op.keyword, {"BT", "ET", "Tf", "Tc", "Tw", "Ts", "Tz", "Tr",  "TL", "Tm", "Td", "TD",
                                    "T*", "rg", "RG", "g",  "G",  "k",  "K",  "cs",  "CS", "sc", "SC", "scn",
                                    "SCN", "gs", "q", "Q",  "cm", "ri", "i",  "BMC", "BDC", "EMC"})) {
      return false;  // a path, an image, a shading, another form: artwork
    }
  }
  return shows_text;
}

bool starts_with(std::span<const std::uint8_t> bytes, std::string_view prefix) noexcept {
  return bytes.size() >= prefix.size() &&
         std::equal(prefix.begin(), prefix.end(), bytes.begin(),
                    [](char expected, std::uint8_t actual) { return static_cast<std::uint8_t>(expected) == actual; });
}

}  // namespace

IllustratorFileKind classify_illustrator_file_head(std::span<const std::uint8_t> head) noexcept {
  // PostScript first: an EPS may carry a PDF-looking comment further in, never the reverse.
  auto text = head;
  if (starts_with(text, "\xEF\xBB\xBF")) {
    text = text.subspan(3);
  }
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' ||
                           text.front() == '\n' || text.front() == 0x04)) {  // 0x04: a printer job's Ctrl-D
    text = text.subspan(1);
  }
  // "%!PS-Adobe-3.0", and the binary header of an EPS that carries a preview.
  if (starts_with(text, "%!PS") || starts_with(head, "\xC5\xD0\xD3\xC6")) {
    return IllustratorFileKind::PostScript;
  }
  // The PDF header may sit up to 1024 bytes in (ISO 32000-1 clause 7.5.2).
  const std::string_view window(reinterpret_cast<const char*>(head.data()), std::min<std::size_t>(head.size(), 1029));
  return window.find("%PDF-") != std::string_view::npos ? IllustratorFileKind::Pdf : IllustratorFileKind::Other;
}

IllustratorFileKind classify_illustrator_file(std::vector<std::uint8_t> bytes) {
  const auto head = classify_illustrator_file_head(bytes);
  if (head != IllustratorFileKind::Pdf) {
    return head;
  }
  try {
    const auto file = pdf::File::open(std::move(bytes), nullptr);
    if (!file.has_value() || !file->decryption_ok() || file->pages().empty()) {
      return IllustratorFileKind::Pdf;  // the PDF reader says what is wrong with it
    }
    const auto& page = file->pages().front();
    const auto content = page_content(*file, page);
    if (content.size() > kLongestNoteContentBytes) {
      return IllustratorFileKind::Pdf;
    }
    // The shape first: it needs no font and no language.
    if (page_is_only_a_tiled_text_form(*file, page, content)) {
      return IllustratorFileKind::PdfWithoutContent;
    }
    if (normalized(content_string_operands(content)).find(kWithoutContentPhrase) != std::string::npos) {
      return IllustratorFileKind::PdfWithoutContent;
    }
    TextSink sink;
    pdf::probe_page_content(*file, page, 1.0, sink);
    if (normalized(sink.text).find(kWithoutContentPhrase) != std::string::npos) {
      return IllustratorFileKind::PdfWithoutContent;
    }
  } catch (const std::exception&) {
    // A page this cannot walk is still a PDF; the import reports it.
  }
  return IllustratorFileKind::Pdf;
}

}  // namespace patchy::formats
