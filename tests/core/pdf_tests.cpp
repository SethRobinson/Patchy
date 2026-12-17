#include "color/color_management.hpp"
#include "core/gray_conversion.hpp"
#include "core/layer_metadata.hpp"
#include "core/pdf_source_page.hpp"
#include "core/smart_object.hpp"
#include "formats/illustrator_file.hpp"
#include "formats/image_open_diagnosis.hpp"
#include "formats/pdf_content.hpp"
#include "formats/pdf_crypt.hpp"
#include "formats/pdf_function.hpp"
#include "formats/pdf_document_io.hpp"
#include "formats/pdf_file.hpp"
#include "formats/pdf_fonts.hpp"
#include "formats/pdf_filters.hpp"
#include "formats/pdf_image_writer.hpp"
#include "formats/pdf_syntax.hpp"
#include "formats/pdf_text_layers.hpp"
#include "formats/pdf_text_merge.hpp"
#include "formats/pdf_transparency_groups.hpp"
#include "local_psd_fixtures.hpp"
#include "pdf_encrypted_fixture.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_text_runs.hpp"
#include "render/compositor.hpp"
#include "test_harness.hpp"
#include "unicode_path_names.hpp"
#include "formats/miniz/miniz.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <locale>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// PDF syntax, stream filters, and document structure. The vector importer that sits
// on top of these is exercised separately; everything here is the plumbing.

namespace {

std::span<const std::uint8_t> as_bytes(std::string_view text) {
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

std::vector<std::uint8_t> bytes_of(std::string_view text) {
  const auto span = as_bytes(text);
  return {span.begin(), span.end()};
}

std::string as_text(const std::vector<std::uint8_t>& data) {
  return std::string(reinterpret_cast<const char*>(data.data()), data.size());
}

std::vector<std::uint8_t> zlib_compress(std::string_view text) {
  mz_ulong bound = mz_compressBound(static_cast<mz_ulong>(text.size()));
  std::vector<std::uint8_t> out(bound);
  const auto status = mz_compress(out.data(), &bound, reinterpret_cast<const unsigned char*>(text.data()),
                                  static_cast<mz_ulong>(text.size()));
  CHECK(status == MZ_OK);
  out.resize(bound);
  return out;
}

// Builds a syntactically complete PDF with a correct classic xref table, so the
// structure tests exercise the real offset path rather than the rebuild fallback.
// `objects` are the bodies of objects 1..N, in order.
std::vector<std::uint8_t> build_pdf(const std::vector<std::string>& objects, std::string_view trailer_extra = {}) {
  std::string pdf = "%PDF-1.7\n";
  std::vector<std::size_t> offsets;
  offsets.reserve(objects.size());
  for (std::size_t index = 0; index < objects.size(); ++index) {
    offsets.push_back(pdf.size());
    pdf += std::to_string(index + 1) + " 0 obj\n" + objects[index] + "\nendobj\n";
  }
  const std::size_t xref_offset = pdf.size();
  pdf += "xref\n0 " + std::to_string(objects.size() + 1) + "\n0000000000 65535 f \n";
  for (const auto offset : offsets) {
    char entry[24];
    std::snprintf(entry, sizeof(entry), "%010zu 00000 n \n", offset);
    pdf += entry;
  }
  pdf += "trailer\n<</Size " + std::to_string(objects.size() + 1) + "/Root 1 0 R" + std::string(trailer_extra) +
         ">>\nstartxref\n" + std::to_string(xref_offset) + "\n%%EOF\n";
  return bytes_of(pdf);
}

// A two-page document: page 1 is 144x72 pt, page 2 is 72x144 pt and rotated 90.
std::vector<std::uint8_t> two_page_pdf() {
  return build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R 5 0 R]/Count 2/Resources<</Font<</F1 7 0 R>>>>>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 144 72]/Contents 4 0 R>>",
      "<</Length 25>>\nstream\n1 0 0 rg 0 0 144 72 re f\nendstream",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 72 144]/Rotate 90/Contents 6 0 R>>",
      "<</Length 25>>\nstream\n0 0 1 rg 0 0 72 144 re f\nendstream",
      "<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>",
  });
}

void pdf_lexer_reads_every_object_type() {
  const std::string source =
      "42 -7 3.5 -.25 4. true false null "
      "/Name /With#20Space "
      "(simple) (nested (parens) ok) (esc\\(\\)\\\\\\n\\t\\101) "
      "<48656C6C6F> <48656C6C6F7> "
      "[1 2 /Three] <</Key 1/Ref 9 0 R>> 12 0 R";
  patchy::pdf::Lexer lexer(as_bytes(source));

  CHECK(lexer.next_object().integer() == 42);
  CHECK(lexer.next_object().integer() == -7);
  CHECK(std::abs(lexer.next_object().number() - 3.5) < 1e-9);
  CHECK(std::abs(lexer.next_object().number() + 0.25) < 1e-9);
  CHECK(std::abs(lexer.next_object().number() - 4.0) < 1e-9);
  CHECK(lexer.next_object().boolean());
  CHECK(!lexer.next_object().boolean(true));
  CHECK(lexer.next_object().is_null());

  CHECK(lexer.next_object().name() == "Name");
  // #-escapes decode in names.
  CHECK(lexer.next_object().name() == "With Space");

  CHECK(lexer.next_object().string() == "simple");
  // Balanced inner parentheses stay in the string without escaping.
  CHECK(lexer.next_object().string() == "nested (parens) ok");
  // \( \) \\ \n \t and the octal \101 = 'A'.
  CHECK(lexer.next_object().string() == "esc()\\\n\tA");

  CHECK(lexer.next_object().string() == "Hello");
  // An odd trailing hex digit is padded with zero: 0x70 = 'p'.
  CHECK(lexer.next_object().string() == "Hellop");

  const auto array = lexer.next_object();
  CHECK(array.array() != nullptr);
  CHECK(array.array()->size() == 3);
  CHECK((*array.array())[2].name() == "Three");

  const auto dict = lexer.next_object();
  CHECK(dict.dictionary() != nullptr);
  CHECK(dict.get("Key").integer() == 1);
  // "9 0 R" is three tokens in the grammar; the lexer folds it into one reference.
  CHECK(dict.get("Ref").reference().has_value());
  CHECK(dict.get("Ref").reference()->number == 9);

  const auto reference = lexer.next_object();
  CHECK(reference.reference().has_value());
  CHECK(reference.reference()->number == 12);
}

void pdf_lexer_survives_damaged_input() {
  // Unterminated string, unbalanced dictionary, a stray closer, and a keyword where
  // a value belongs. None of these may hang or throw: real files carry all of them.
  patchy::pdf::Lexer lexer(as_bytes("<</A 1 /B >> ] (unterminated"));
  const auto dict = lexer.next_object();
  CHECK(dict.dictionary() != nullptr);
  CHECK(dict.get("A").integer() == 1);
  // /B had no value, so it is absent or null; either way it must not corrupt /A.
  CHECK(dict.get("B").is_null());

  // The lexer must always make progress; a stall would hang the importer.
  std::size_t guard = 0;
  while (!lexer.at_end() && guard < 100) {
    const auto before = lexer.position();
    if (!lexer.next().has_value()) {
      break;
    }
    CHECK(lexer.position() > before);
    ++guard;
  }
  CHECK(guard < 100);
}

void pdf_filters_decode_every_supported_codec() {
  // ASCII85: "Hello" per the standard worked example.
  const auto ascii85 = patchy::pdf::decode_ascii85(as_bytes("87cURD]~>"));
  CHECK(ascii85.ok());
  CHECK(as_text(ascii85.data) == "Hello");
  // 'z' is shorthand for four zero bytes.
  const auto ascii85_zero = patchy::pdf::decode_ascii85(as_bytes("z~>"));
  CHECK(ascii85_zero.data.size() == 4);
  CHECK(ascii85_zero.data[0] == 0 && ascii85_zero.data[3] == 0);

  const auto hex = patchy::pdf::decode_ascii_hex(as_bytes("48 65 6C 6C 6F>"));
  CHECK(hex.ok());
  CHECK(as_text(hex.data) == "Hello");

  // RunLength: literal run of 3, then 4 copies of 'x', then the 128 terminator.
  const std::vector<std::uint8_t> run_length_input{2, 'a', 'b', 'c', 253, 'x', 128};
  const auto run_length = patchy::pdf::decode_run_length(run_length_input);
  CHECK(run_length.ok());
  CHECK(as_text(run_length.data) == "abcxxxx");

  const std::string original = "Patchy PDF filter round trip, padded out so Flate has something to chew on.";
  const auto flate = patchy::pdf::inflate_bytes(zlib_compress(original));
  CHECK(flate.ok());
  CHECK(as_text(flate.data) == original);

  // A truncated Flate stream keeps what decoded and reports the damage instead of
  // losing the whole page.
  auto truncated = zlib_compress(original);
  truncated.resize(truncated.size() / 2);
  const auto partial = patchy::pdf::inflate_bytes(truncated);
  CHECK(!partial.ok());

  // Image codecs are recognized but never decoded here: the bytes come back
  // untouched and flagged so the caller hands them to Qt.
  const auto dct = patchy::pdf::apply_filter(patchy::pdf::FilterKind::Dct, as_bytes("\xFF\xD8\xFF"), {});
  CHECK(dct.image_codec == patchy::pdf::FilterKind::Dct);
  CHECK(dct.data.size() == 3);
  CHECK(patchy::pdf::image_codec_extension(patchy::pdf::FilterKind::Dct) == "jpg");
}

void pdf_png_predictor_undoes_row_filters() {
  // Two rows of three 8-bit RGB pixels. Row 0 uses filter 0 (None), row 1 uses
  // filter 2 (Up), so row 1 decodes to row 0 plus its own deltas.
  std::vector<std::uint8_t> data{
      0, 10, 20, 30, 40, 50, 60, 70, 80, 90,  //
      2, 1,  1,  1,  1,  1,  1,  1,  1,  1,   //
  };
  const auto result = patchy::pdf::undo_predictor(std::move(data), 12, 3, 8, 3);
  CHECK(result.ok());
  CHECK(result.data.size() == 18);
  CHECK(result.data[0] == 10);
  CHECK(result.data[8] == 90);
  CHECK(result.data[9] == 11);   // 10 + 1
  CHECK(result.data[17] == 91);  // 90 + 1

  // Filter 1 (Sub) walks left by one whole pixel, not one byte.
  std::vector<std::uint8_t> sub{1, 10, 20, 30, 5, 5, 5};
  const auto sub_result = patchy::pdf::undo_predictor(std::move(sub), 15, 3, 8, 2);
  CHECK(sub_result.data.size() == 6);
  CHECK(sub_result.data[3] == 15);  // 10 + 5
  CHECK(sub_result.data[5] == 35);  // 30 + 5
}

// Issue 778: Illustrator 9 writes /Colors 3 /BitsPerComponent 4 for the predictor of
// its 8-bit images. Twelve bits per pixel step back TWO bytes (the bits rounded up to
// whole bytes), and the rows are the parameters' rows: six bytes for four columns,
// whatever the image's own row is, with a last row that may stop early.
void pdf_png_predictor_rounds_sub_byte_pixels_up_and_keeps_a_partial_row() {
  std::vector<std::uint8_t> data{
      1, 10, 20, 1, 2, 3, 4,  // Sub: each byte adds the one two back
      2, 1,  1,  1, 1, 1, 1,  // Up
      1, 5,  6,  7,           // Sub again, three bytes and the data ends
  };
  const auto result = patchy::pdf::undo_predictor(std::move(data), 15, 3, 4, 4);
  CHECK(result.ok());
  const std::vector<std::uint8_t> expected{10, 20, 11, 22, 14, 26,  //
                                           11, 21, 12, 23, 15, 27,  //
                                           5,  6,  12};
  CHECK(result.data == expected);

  // Paeth and Average look two bytes back as well.
  std::vector<std::uint8_t> filtered{
      0, 10, 10, 10, 10, 10, 10,  // None
      4, 5,  7,  1,  1,  1,  1,   // Paeth: left wins from the third byte on
      3, 1,  1,  1,  1,  1,  1,   // Average of left and up
  };
  const auto mixed = patchy::pdf::undo_predictor(std::move(filtered), 15, 3, 4, 4);
  CHECK(mixed.ok());
  const std::vector<std::uint8_t> mixed_expected{10, 10, 10, 10, 10, 10,  //
                                                 15, 17, 16, 18, 17, 19,  //
                                                 8,  9,  13, 14, 16, 17};
  CHECK(mixed.data == mixed_expected);

  // A whole pixel of one bit still steps one byte.
  std::vector<std::uint8_t> one_bit{1, 3, 4, 5};
  const auto bits = patchy::pdf::undo_predictor(std::move(one_bit), 15, 1, 1, 24);
  CHECK(bits.data == (std::vector<std::uint8_t>{3, 7, 12}));
}

// Illustrator's .ai (issue 778): a PDF whose page is the artwork, a PDF whose page is only
// the note that it was saved without PDF content, or PostScript from Illustrator 8 or
// older. The files are made up in those shapes.
void illustrator_file_kinds_are_told_apart() {
  using patchy::formats::IllustratorFileKind;
  using patchy::formats::classify_illustrator_file;
  using patchy::formats::classify_illustrator_file_head;
  const auto one_page = [](const std::string& content, const std::string& stream_extra = {},
                           const std::string& stream_bytes = {}) {
    const std::string& body = stream_bytes.empty() ? content : stream_bytes;
    return build_pdf({
        "<</Type/Catalog/Pages 2 0 R>>",
        "<</Type/Pages/Kids[3 0 R]/Count 1>>",
        "<</Type/Page/Parent 2 0 R/MediaBox[0 0 400 300]/Contents 4 0 R/Resources<</Font<</F1 5 0 R>>>>>>",
        "<</Length " + std::to_string(body.size()) + stream_extra + ">>\nstream\n" + body + "\nendstream",
        "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding"
        "/FirstChar 32/LastChar 122/Widths[250]>>",
    });
  };

  // Artwork: shapes and ordinary text.
  CHECK(classify_illustrator_file(one_page("1 0 0 rg 10 20 30 40 re f BT /F1 12 Tf 40 250 Td (Stamp Collectors) Tj ET")) ==
        IllustratorFileKind::Pdf);

  // The note, its lines separate strings as a paragraph is written...
  const std::string note =
      "BT /F1 12 Tf 14 TL 40 250 Td (This is an Adobe\\256 Illustrator\\256 File that was) Tj T* "
      "(saved without PDF Content.) Tj T* (To Place or open this file in other) Tj ET";
  CHECK(classify_illustrator_file(one_page(note)) == IllustratorFileKind::PdfWithoutContent);
  // ...split mid-phrase and kerned, in hex, in another letter case, or compressed.
  CHECK(classify_illustrator_file(one_page(
            "BT /F1 12 Tf 40 250 Td [(This file was sa) -20 (ved with) 15 (out PDF)] TJ 0 -14 Td (CONTENT) Tj ET")) ==
        IllustratorFileKind::PdfWithoutContent);
  CHECK(classify_illustrator_file(one_page(
            "BT /F1 12 Tf 40 250 Td <736176656420776974686F75742050444620636F6E74656E74> Tj ET")) ==
        IllustratorFileKind::PdfWithoutContent);
  const auto packed = zlib_compress(note);
  CHECK(classify_illustrator_file(one_page(note, "/Filter/FlateDecode", as_text(packed))) ==
        IllustratorFileKind::PdfWithoutContent);
  // Words that only resemble it are artwork.
  CHECK(classify_illustrator_file(one_page("BT /F1 12 Tf 40 250 Td (saved with PDF content) Tj ET")) ==
        IllustratorFileKind::Pdf);
  // So is a page too long to be the note, whatever it says: it is not walked for it.
  std::string long_page = note;
  while (long_page.size() < 70000) {
    long_page += " 0 0 1 rg 10 20 30 40 re f";
  }
  CHECK(classify_illustrator_file(one_page(long_page)) == IllustratorFileKind::Pdf);
  // A PDF this cannot look into is left to the PDF reader.
  CHECK(classify_illustrator_file(bytes_of("%PDF-1.4\nnothing that parses")) == IllustratorFileKind::Pdf);

  // The page Illustrator 31 really writes (checked against its files at every compatibility
  // level from 9 up): the note sits in a form XObject that the page tiles across itself,
  // on a page with Illustrator's /PieceInfo entry. Recognized by that shape, so a note in
  // another language counts, here German words in kerned pieces.
  const auto tiled_note = [](const std::string& page_extra, const std::string& page_content,
                             const std::string& form_content) {
    return build_pdf({
        "<</Type/Catalog/Pages 2 0 R>>",
        "<</Type/Pages/Kids[3 0 R]/Count 1>>",
        "<</Type/Page/Parent 2 0 R/MediaBox[0 0 380 300]/Contents 4 0 R/Resources<</XObject<</Fm0 5 0 R>>>>" +
            page_extra + ">>",
        "<</Length " + std::to_string(page_content.size()) + ">>\nstream\n" + page_content + "\nendstream",
        "<</Type/XObject/Subtype/Form/BBox[-103 71 103 -71]/Resources<</Font<</T1_0 6 0 R>>>>/Length " +
            std::to_string(form_content.size()) + ">>\nstream\n" + form_content + "\nendstream",
        "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>",
        "<</Private<</NumBlock 1>>>>",
    });
  };
  const std::string piece_info = "/PieceInfo<</Illustrator 7 0 R>>";
  const std::string tiles =
      "q 0 300 380 -300 re W n q 1 0 0 -1 154.66 142.64 cm 0 TL/Fm0 Do Q q 1 0 0 -1 154.66 313.81 cm 0 TL/Fm0 Do Q Q";
  const std::string german_note =
      "BT 0 0 0 rg /T1_0 1 Tf 0 Tc 12 0 0 -12 -103 -61 Tm [(D)7 (iese Datei wur)5 (de ohne)]TJ 0 -1.2 Td "
      "[(PDF-I)-10 (nhalt gesicher)4 (t.)]TJ ET";
  CHECK(classify_illustrator_file(tiled_note(piece_info, tiles, german_note)) == IllustratorFileKind::PdfWithoutContent);
  // One tile is enough (a small artboard), and so is the note drawn without a clip.
  CHECK(classify_illustrator_file(tiled_note(piece_info, "q 1 0 0 -1 154.66 142.64 cm /Fm0 Do Q", german_note)) ==
        IllustratorFileKind::PdfWithoutContent);
  // Not that shape: no Illustrator entry on the page, a form that draws something, artwork
  // beside the form, or a layer's marked content around it, which every real artwork page has.
  CHECK(classify_illustrator_file(tiled_note("", tiles, german_note)) == IllustratorFileKind::Pdf);
  CHECK(classify_illustrator_file(tiled_note(piece_info, tiles, german_note + " 0 0 10 10 re f")) ==
        IllustratorFileKind::Pdf);
  CHECK(classify_illustrator_file(tiled_note(piece_info, tiles + " 0 0 10 10 re f", german_note)) ==
        IllustratorFileKind::Pdf);
  CHECK(classify_illustrator_file(tiled_note(piece_info, "/Layer /MC0 BDC q /Fm0 Do Q EMC", german_note)) ==
        IllustratorFileKind::Pdf);
  CHECK(classify_illustrator_file(tiled_note(piece_info, "q 0 300 380 -300 re W n Q", german_note)) ==
        IllustratorFileKind::Pdf);
  // The English note in that real shape is found either way.
  const std::string english_note =
      "BT /T1_0 1 Tf 12 0 0 -12 -103 -61 Tm [(T)7 (his is an A)11.9 (dobe\\256 I)-10 (llustr)5.1 (a)4 (t)5.9 "
      "(or\\256 F)25.9 (ile tha)4 (t w)4 (as)]TJ 0 -1.2 Td [(sa)8 (v)10 (ed without PDF C)11 (on)4 (t)6 (en)4 (t)3 (.)]TJ ET";
  CHECK(classify_illustrator_file(tiled_note("", tiles, english_note)) == IllustratorFileKind::PdfWithoutContent);

  // PostScript: Illustrator 8 and older, with or without a byte-order mark or a printer
  // job's Ctrl-D in front, and an EPS with a preview header.
  CHECK(classify_illustrator_file(bytes_of("%!PS-Adobe-3.0\n%%Creator: Adobe Illustrator(R) 8.0\n")) ==
        IllustratorFileKind::PostScript);
  CHECK(classify_illustrator_file_head(as_bytes("\xEF\xBB\xBF%!PS-Adobe-2.0 EPSF-1.2\n")) ==
        IllustratorFileKind::PostScript);
  CHECK(classify_illustrator_file_head(as_bytes("\x04%!PS-Adobe-3.0\n")) == IllustratorFileKind::PostScript);
  CHECK(classify_illustrator_file_head(as_bytes("\xC5\xD0\xD3\xC6\x1E")) == IllustratorFileKind::PostScript);
  // A PostScript file that mentions a PDF header further in is still PostScript.
  CHECK(classify_illustrator_file_head(as_bytes("%!PS-Adobe-3.0\n%%Title: (%PDF-1.4 notes)\n")) ==
        IllustratorFileKind::PostScript);

  // Anything else under the name, and nothing at all.
  CHECK(classify_illustrator_file(bytes_of("\x89PNG\r\n\x1a\n")) == IllustratorFileKind::Other);
  CHECK(classify_illustrator_file({}) == IllustratorFileKind::Other);
  // The head of a PDF says PDF; which kind takes the page.
  CHECK(classify_illustrator_file_head(as_bytes("%PDF-1.5\n")) == IllustratorFileKind::Pdf);

  // The open path's "is the name wrong for the content" test agrees: .ai names a PDF.
  CHECK(patchy::formats::extensions_share_format("ai", "pdf"));
  CHECK(patchy::formats::extensions_share_format("AI", "pdf"));
  CHECK(!patchy::formats::extensions_share_format("ai", "png"));
}

void pdf_file_reads_pages_and_inherited_attributes() {
  auto file = patchy::pdf::File::open(two_page_pdf(), nullptr);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return;
  }
  CHECK(file->version() == "1.7");
  CHECK(!file->is_encrypted());
  CHECK(file->pages().size() == 2);

  const auto& first = file->pages()[0];
  CHECK(std::abs(first.media_box[2] - 144.0) < 1e-9);
  CHECK(std::abs(first.media_box[3] - 72.0) < 1e-9);
  // No /CropBox anywhere, so it defaults to /MediaBox.
  CHECK(std::abs(first.crop_box[2] - 144.0) < 1e-9);
  CHECK(first.rotate == 0);
  // /Resources sits on the Pages node and must be inherited by both leaves.
  CHECK(file->get(first.resources, "Font").is_dictionary());

  const auto& second = file->pages()[1];
  CHECK(std::abs(second.media_box[3] - 144.0) < 1e-9);
  CHECK(second.rotate == 90);

  // Content streams decode, and an indirect /Length resolves.
  const auto content = file->stream_data(file->get(first.dict, "Contents"));
  CHECK(content.error.empty());
  CHECK(as_text(content.data).find("144 72 re") != std::string::npos);
}

void pdf_file_rebuilds_a_damaged_cross_reference_table() {
  auto bytes = two_page_pdf();
  // Corrupt every xref offset the way an editor that appends without fixing the
  // table does. Acrobat rebuilds by scanning; so must we.
  const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  const auto xref = text.find("xref\n0 ");
  CHECK(xref != std::string_view::npos);
  for (std::size_t index = xref; index + 10 < bytes.size(); ++index) {
    if (bytes[index] >= '1' && bytes[index] <= '9') {
      bytes[index] = '9';
    }
  }

  std::vector<std::string> notices;
  auto file = patchy::pdf::File::open(std::move(bytes), &notices);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return;
  }
  CHECK(file->pages().size() == 2);
  CHECK(!notices.empty());
  const auto content = file->stream_data(file->get(file->pages()[0].dict, "Contents"));
  CHECK(as_text(content.data).find("144 72 re") != std::string::npos);
}

void pdf_file_recovers_a_wrong_stream_length() {
  // /Length says 5 but the data is longer. Producers get this wrong constantly, so
  // the reader verifies against "endstream" rather than trusting the number.
  auto file = patchy::pdf::File::open(build_pdf({
                                          "<</Type/Catalog/Pages 2 0 R>>",
                                          "<</Type/Pages/Kids[3 0 R]/Count 1>>",
                                          "<</Type/Page/Parent 2 0 R/MediaBox[0 0 10 10]/Contents 4 0 R>>",
                                          "<</Length 5>>\nstream\n0 0 1 rg 0 0 10 10 re f\nendstream",
                                      }),
                                      nullptr);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return;
  }
  const auto content = file->stream_data(file->get(file->pages()[0].dict, "Contents"));
  CHECK(as_text(content.data).find("10 10 re f") != std::string::npos);
}

// A page tree that is gone sends the reader to every object that calls itself a page, and
// an object whose cross-reference offset is stale makes that same pass rebuild the table
// by scanning the file. Both pages must come out of it: the pass used to walk the very
// table the rebuild replaced.
void pdf_file_recovers_pages_when_a_stale_offset_rebuilds_the_table() {
  const auto built = build_pdf({
      "<</Type/Catalog/Pages 9 0 R>>",
      "<</Type/Page/MediaBox[0 0 10 10]>>",
      "<</Type/Page/MediaBox[0 0 20 20]>>",
  });
  std::string text(built.begin(), built.end());
  const std::string_view table = "\nxref\n0 4\n";
  const auto entries = text.find(table);
  CHECK(entries != std::string::npos);
  if (entries == std::string::npos) {
    return;
  }
  // Twenty bytes an entry: object 2's offset becomes object 3's.
  const auto first_entry = entries + table.size();
  text.replace(first_entry + 2U * 20U, 10U, text.substr(first_entry + 3U * 20U, 10U));
  std::vector<std::string> notices;
  const auto file = patchy::pdf::File::open(bytes_of(text), &notices);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return;
  }
  CHECK(file->pages().size() == 2U);
  if (file->pages().size() == 2U) {
    CHECK(file->pages()[0].media_box[2] == 10.0);
    CHECK(file->pages()[1].media_box[2] == 20.0);
  }
}

void pdf_file_resolves_object_streams() {
  // Objects 1-3 live inside a compressed object stream, reached through a
  // cross-reference stream. This is how every PDF 1.5+ producer writes files, so it
  // has to work without the classic table.
  const std::string bodies[] = {
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]>>",
  };
  // Offsets are computed, never hand-counted: the header is what tells the reader
  // where each packed object starts, so a miscount would test the wrong thing.
  std::string packed;
  std::string header;
  for (std::size_t index = 0; index < std::size(bodies); ++index) {
    header += std::to_string(index + 1) + " " + std::to_string(packed.size()) + " ";
    packed += bodies[index];
    packed.push_back(' ');
  }
  const std::string payload = header + packed;
  const auto compressed = zlib_compress(payload);

  std::string pdf = "%PDF-1.5\n";
  const std::size_t objstm_offset = pdf.size();
  pdf += "4 0 obj\n<</Type/ObjStm/N 3/First " + std::to_string(header.size()) + "/Length " +
         std::to_string(compressed.size()) + "/Filter/FlateDecode>>\nstream\n";
  pdf.append(reinterpret_cast<const char*>(compressed.data()), compressed.size());
  pdf += "\nendstream\nendobj\n";

  // A cross-reference stream with W [1 2 1]: type, then a 2-byte field, then 1 byte.
  std::vector<std::uint8_t> xref_rows;
  const auto push_row = [&xref_rows](std::uint8_t type, std::uint16_t second, std::uint8_t third) {
    xref_rows.push_back(type);
    xref_rows.push_back(static_cast<std::uint8_t>(second >> 8));
    xref_rows.push_back(static_cast<std::uint8_t>(second & 0xFF));
    xref_rows.push_back(third);
  };
  push_row(0, 0, 0);                                            // object 0, free
  push_row(2, 4, 0);                                            // object 1 in stream 4, index 0
  push_row(2, 4, 1);                                            // object 2 in stream 4, index 1
  push_row(2, 4, 2);                                            // object 3 in stream 4, index 2
  push_row(1, static_cast<std::uint16_t>(objstm_offset), 0);    // object 4 at its offset
  const std::size_t xref_offset = pdf.size();
  push_row(1, static_cast<std::uint16_t>(xref_offset), 0);      // object 5, the xref stream itself

  pdf += "5 0 obj\n<</Type/XRef/Size 6/W[1 2 1]/Root 1 0 R/Length " + std::to_string(xref_rows.size()) +
         ">>\nstream\n";
  pdf.append(reinterpret_cast<const char*>(xref_rows.data()), xref_rows.size());
  pdf += "\nendstream\nendobj\nstartxref\n" + std::to_string(xref_offset) + "\n%%EOF\n";

  auto file = patchy::pdf::File::open(bytes_of(pdf), nullptr);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return;
  }
  CHECK(file->pages().size() == 1);
  CHECK(std::abs(file->pages()[0].media_box[2] - 200.0) < 1e-9);
  CHECK(file->get(file->catalog(), "Pages").is_dictionary());
}

// Real-world samples, skipped when the untracked fixtures are absent (they are on
// the remote builders). These are ordinary ReportLab documents: a classic xref
// table, Flate and ASCII85 content, embedded TrueType subsets.
void pdf_local_real_documents_parse_if_available() {
  struct Sample {
    const char* file_name;
    std::size_t expected_pages;
    double expected_width;
  };
  // Both are A4: 595.2756 x 841.8898 pt.
  const Sample samples[] = {
      {"HoloVCS_C2_A4_Brochure.pdf", 1, 595.2756},
      {"Arduino_vs_ESP32_Spider_Bot_A4_Poster.pdf", 1, 595.2756},
  };

  std::size_t checked = 0;
  for (const auto& sample : samples) {
    const auto path = patchy::test::local_format_fixture_path("pdf", sample.file_name);
    if (!std::filesystem::exists(path)) {
      std::cout << "  note: optional fixture missing: " << patchy::test::fixture_display_path(path) << '\n';
      continue;
    }
    ++checked;
    std::ifstream stream(path, std::ios::binary);
    CHECK(stream.good());
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                                          std::istreambuf_iterator<char>());
    CHECK(!bytes.empty());

    std::vector<std::string> notices;
    auto file = patchy::pdf::File::open(bytes, &notices);
    CHECK(file.has_value());
    if (!file.has_value()) {
      continue;
    }
    // A well-formed file must parse through the real xref, never the rebuild path.
    CHECK(notices.empty());
    CHECK(!file->is_encrypted());
    CHECK(file->pages().size() == sample.expected_pages);
    if (file->pages().empty()) {
      continue;
    }

    const auto& page = file->pages().front();
    CHECK(std::abs(page.media_box[2] - sample.expected_width) < 0.01);
    CHECK(std::abs(page.media_box[3] - 841.8898) < 0.01);

    // The content stream decodes and holds real operators.
    const auto content = file->stream_data(file->get(page.dict, "Contents"));
    CHECK(content.error.empty());
    CHECK(content.data.size() > 1000);
    const auto text = as_text(content.data);
    CHECK(text.find(" re") != std::string::npos);
    CHECK(text.find("BT") != std::string::npos);
    CHECK(text.find("Tf") != std::string::npos);

    // Fonts resolve through the inherited /Resources.
    const auto& fonts = file->get(file->get(page.resources, "Font"), "F1");
    CHECK(fonts.is_dictionary());
    CHECK(file->get(fonts, "BaseFont").is_name());

    // Every XObject the page names must decode or be an image codec handed onward.
    const auto& xobjects = file->get(page.resources, "XObject");
    if (const auto* dict = xobjects.dictionary(); dict != nullptr) {
      for (const auto& [name, value] : *dict) {
        const auto& xobject = file->resolve(value);
        if (xobject.stream() == nullptr) {
          continue;
        }
        const auto data = file->stream_data(xobject);
        CHECK(!data.data.empty());
      }
    }
  }
  if (checked == 0) {
    patchy::test::skip("no optional fixture present (local-test-fixtures/pdf)");
  }
}

// Monotype's PostScript names, which LibreOffice and Word write for the Windows core fonts, mark
// the family with "PS" and the face with "MT". "TimesNewRomanPS" is no font's family, so the
// Bold and Italic lines of a Times New Roman PDF came in with a missing font (GitHub issue 851).
// The markers go and the family is spaced as the font names it; other names keep the split.
void pdf_font_names_drop_monotype_markers() {
  struct Expected {
    const char* base_font;
    const char* family;
    const char* style;
    bool bold;
    bool italic;
  };
  const std::array<Expected, 11> cases{{
      {"TimesNewRomanPSMT", "Times New Roman", "", false, false},
      {"TimesNewRomanPS-BoldMT", "Times New Roman", "Bold", true, false},
      {"TimesNewRomanPS-ItalicMT", "Times New Roman", "Italic", false, true},
      {"TimesNewRomanPS-BoldItalicMT", "Times New Roman", "BoldItalic", true, true},
      {"QWERTY+TimesNewRomanPS-BoldMT", "Times New Roman", "Bold", true, false},
      {"CourierNewPS-ItalicMT", "Courier New", "Italic", false, true},
      {"CourierNewPS-BoldMT", "Courier New", "Bold", true, false},
      {"Arial-BoldMT", "Arial", "Bold", true, false},
      // Names outside the convention keep the split at the first hyphen.
      {"GillSansMT-Bold", "GillSansMT", "Bold", true, false},
      {"PatchyNoSuchFont-SemiboldCondensed", "PatchyNoSuchFont", "SemiboldCondensed", true, false},
      {"Futura-Black", "Futura", "Black", true, false},
  }};
  for (const auto& expected : cases) {
    const auto parsed = patchy::pdf::parse_base_font_name(expected.base_font);
    CHECK(parsed.family == expected.family);
    CHECK(parsed.style == expected.style);
    CHECK(parsed.bold == expected.bold);
    CHECK(parsed.italic == expected.italic);
  }
}

void pdf_font_names_split_subset_tags_and_styles() {
  // A subset tag is exactly six uppercase letters and a '+'.
  const auto subset = patchy::pdf::parse_base_font_name("AAAAAA+SegoeUI-Bold");
  CHECK(subset.family == "SegoeUI");
  CHECK(subset.style == "Bold");
  CHECK(subset.bold);
  CHECK(!subset.italic);

  // Six letters but no '+', so nothing is stripped.
  CHECK(patchy::pdf::parse_base_font_name("ABCDEFGlyphic").family == "ABCDEFGlyphic");
  // Lowercase in the tag position is not a subset tag either.
  CHECK(patchy::pdf::parse_base_font_name("aaaaaa+Times").family == "aaaaaa+Times");

  const auto both = patchy::pdf::parse_base_font_name("BCDEFG+TimesNewRomanPS-BoldItalicMT");
  CHECK(both.family == "Times New Roman");
  CHECK(both.bold);
  CHECK(both.italic);

  // The comma form, and a name with no separator at all.
  CHECK(patchy::pdf::parse_base_font_name("Arial,BoldItalic").bold);
  CHECK(patchy::pdf::parse_base_font_name("Arial,BoldItalic").italic);
  CHECK(patchy::pdf::parse_base_font_name("ArialBold").bold);

  const auto plain = patchy::pdf::parse_base_font_name("Helvetica");
  CHECK(plain.family == "Helvetica");
  CHECK(!plain.bold);
  CHECK(!plain.italic);
  // Oblique counts as italic; Black and Heavy count as bold.
  CHECK(patchy::pdf::parse_base_font_name("Helvetica-Oblique").italic);
  CHECK(patchy::pdf::parse_base_font_name("Futura-Black").bold);
}

void pdf_glyph_names_map_to_unicode() {
  CHECK(patchy::pdf::unicode_for_glyph_name("A") == U'A');
  CHECK(patchy::pdf::unicode_for_glyph_name("space") == U' ');
  CHECK(patchy::pdf::unicode_for_glyph_name("bullet") == 0x2022);
  CHECK(patchy::pdf::unicode_for_glyph_name("emdash") == 0x2014);
  CHECK(patchy::pdf::unicode_for_glyph_name("quoteright") == 0x2019);
  CHECK(patchy::pdf::unicode_for_glyph_name("fi") == 0xFB01);
  // Composed accented names rather than a table entry each.
  CHECK(patchy::pdf::unicode_for_glyph_name("eacute") == 0x00E9);
  CHECK(patchy::pdf::unicode_for_glyph_name("Adieresis") == 0x00C4);
  CHECK(patchy::pdf::unicode_for_glyph_name("ntilde") == 0x00F1);
  CHECK(patchy::pdf::unicode_for_glyph_name("scaron") == 0x0161);
  // The algorithmic forms.
  CHECK(patchy::pdf::unicode_for_glyph_name("uni20AC") == 0x20AC);
  CHECK(patchy::pdf::unicode_for_glyph_name("u1F600") == 0x1F600);
  // A variant suffix falls back to the base name.
  CHECK(patchy::pdf::unicode_for_glyph_name("one.oldstyle") == U'1');
  // Names that carry no Unicode meaning must say so rather than guess.
  CHECK(patchy::pdf::unicode_for_glyph_name("g42") == 0);
  CHECK(patchy::pdf::unicode_for_glyph_name("") == 0);
}

void pdf_to_unicode_cmap_reads_chars_and_ranges() {
  const std::string cmap =
      "/CIDInit /ProcSet findresource begin\n"
      "1 begincodespacerange <0000> <FFFF> endcodespacerange\n"
      "2 beginbfchar\n<0003> <0020>\n<0024> <0041>\n endbfchar\n"
      "2 beginbfrange\n<0030> <0039> <0030>\n<0041> <0043> [<0058> <0059> <005A>]\n endbfrange\n"
      "endcmap\n";
  const auto mapping = patchy::pdf::parse_to_unicode_cmap(as_bytes(cmap));

  CHECK(mapping.at(0x0003) == U' ');
  CHECK(mapping.at(0x0024) == U'A');
  // A bfrange with a scalar destination increments.
  CHECK(mapping.at(0x0030) == U'0');
  CHECK(mapping.at(0x0039) == U'9');
  // A bfrange with an array destination takes one entry per code.
  CHECK(mapping.at(0x0041) == U'X');
  CHECK(mapping.at(0x0043) == U'Z');
  // The codespacerange numbers must not leak in as entries.
  CHECK(!mapping.contains(1));
  CHECK(!mapping.contains(2));
}

void pdf_simple_font_encodings_decode_text() {
  // WinAnsi with a /Differences override, /Widths, and no /ToUnicode: the path a
  // standard-14 font takes.
  auto file = patchy::pdf::File::open(
      build_pdf({
          "<</Type/Catalog/Pages 2 0 R>>",
          "<</Type/Pages/Kids[3 0 R]/Count 1>>",
          "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Resources<</Font<</F1 4 0 R>>>>>>",
          "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/FirstChar 65/LastChar 67"
          "/Widths[600 700 800]/Encoding<</BaseEncoding/WinAnsiEncoding/Differences[67 /bullet]>>>>",
      }),
      nullptr);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return;
  }
  const auto& page = file->pages().front();
  const auto& font_dict = file->get(file->get(page.resources, "Font"), "F1");
  const auto font = patchy::pdf::load_font(*file, font_dict);

  CHECK(font.kind == patchy::pdf::FontKind::Type1);
  CHECK(font.family == "Helvetica");
  CHECK(!font.two_byte);
  CHECK(font.has_widths);

  const auto glyphs = font.decode("ABC");
  CHECK(glyphs.size() == 3);
  CHECK(glyphs[0].unicode == U'A');
  CHECK(glyphs[1].unicode == U'B');
  // /Differences remapped code 67 from 'C' to a bullet.
  CHECK(glyphs[2].unicode == 0x2022);
  CHECK(std::abs(glyphs[0].width - 0.6) < 1e-9);
  CHECK(std::abs(glyphs[2].width - 0.8) < 1e-9);
  CHECK(std::abs(font.string_width("ABC") - 2.1) < 1e-9);

  // The WinAnsi high block, which is CP1252 and not Latin-1.
  const std::string high_bytes(1, static_cast<char>(0x93));
  CHECK(font.decode(high_bytes)[0].unicode == 0x201C);  // left double quote
  const std::string euro(1, static_cast<char>(0x80));
  CHECK(font.decode(euro)[0].unicode == 0x20AC);
  // Above 0x9F WinAnsi is plain Latin-1.
  const std::string latin(1, static_cast<char>(0xE9));
  CHECK(font.decode(latin)[0].unicode == 0x00E9);

  // Only the single-byte code 32 takes word spacing.
  CHECK(font.decode(" ")[0].is_word_space);
  CHECK(!font.decode("A")[0].is_word_space);
}

void pdf_composite_font_reads_two_byte_codes_and_w_widths() {
  auto file = patchy::pdf::File::open(
      build_pdf({
          "<</Type/Catalog/Pages 2 0 R>>",
          "<</Type/Pages/Kids[3 0 R]/Count 1>>",
          "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Resources<</Font<</F1 4 0 R>>>>>>",
          "<</Type/Font/Subtype/Type0/BaseFont/ABCDEF+NotoSansJP/Encoding/Identity-H"
          "/DescendantFonts[5 0 R]>>",
          "<</Type/Font/Subtype/CIDFontType2/BaseFont/ABCDEF+NotoSansJP/DW 1000"
          "/W[1 [500 600] 10 12 750]>>",
      }),
      nullptr);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return;
  }
  const auto& page = file->pages().front();
  const auto font = patchy::pdf::load_font(*file, file->get(file->get(page.resources, "Font"), "F1"));

  CHECK(font.kind == patchy::pdf::FontKind::Type0);
  CHECK(font.two_byte);
  CHECK(font.family == "NotoSansJP");
  CHECK(font.has_widths);

  // Identity-H: each pair of bytes is one code, big-endian.
  const std::string codes{0x00, 0x01, 0x00, 0x0B};
  const auto glyphs = font.decode(codes);
  CHECK(glyphs.size() == 2);
  CHECK(glyphs[0].code == 1);
  CHECK(glyphs[1].code == 11);
  // /W's "c [w w]" form covers codes 1 and 2; its "cFirst cLast w" form covers 10-12.
  CHECK(std::abs(glyphs[0].width - 0.5) < 1e-9);
  CHECK(std::abs(glyphs[1].width - 0.75) < 1e-9);
  // An unlisted code falls back to /DW, not to the simple-font default.
  const std::string unlisted{0x01, 0x00};
  CHECK(std::abs(font.decode(unlisted)[0].width - 1.0) < 1e-9);
  // Two-byte codes never take word spacing, even when a byte happens to be 32.
  CHECK(!glyphs[0].is_word_space);
}

void pdf_local_real_document_fonts_decode_if_available() {
  const auto path = patchy::test::local_format_fixture_path("pdf", "HoloVCS_C2_A4_Brochure.pdf");
  patchy::test::skip_unless_exists(path);
  std::ifstream stream(path, std::ios::binary);
  CHECK(stream.good());
  const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                                        std::istreambuf_iterator<char>());
  auto file = patchy::pdf::File::open(bytes, nullptr);
  CHECK(file.has_value());
  if (!file.has_value() || file->pages().empty()) {
    return;
  }

  const auto& fonts = file->get(file->pages().front().resources, "Font");
  const auto* dict = fonts.dictionary();
  CHECK(dict != nullptr);
  if (dict == nullptr) {
    return;
  }

  // The document names six fonts: Helvetica plus four embedded TrueType subsets
  // and one more standard face.
  CHECK(dict->size() >= 5);
  bool saw_subset = false;
  for (const auto& [name, value] : *dict) {
    const auto font = patchy::pdf::load_font(*file, file->resolve(value));
    CHECK(!font.family.empty());
    // Every subset tag must be stripped: "AAAAAA+Consolas" -> "Consolas".
    CHECK(font.family.find('+') == std::string::npos);
    if (font.base_font.find('+') == std::string::npos) {
      continue;
    }
    saw_subset = true;
    // The subsets carry /ToUnicode, which is what makes their text recoverable.
    CHECK(!font.to_unicode.empty());
    CHECK(font.has_widths);
    // Real text from the page: this string appears in the brochure verbatim.
    const auto glyphs = font.decode("HoloVCS");
    CHECK(glyphs.size() == 7);
  }
  CHECK(saw_subset);

  // Decode a real text run and confirm it comes back as the authored words. The
  // brochure writes them as plain literal strings under WinAnsi-compatible subsets.
  const auto& consolas_or_segoe = file->resolve(dict->begin()->second);
  const auto font = patchy::pdf::load_font(*file, consolas_or_segoe);
  std::string decoded;
  for (const auto& glyph : font.decode("HoloVCS")) {
    if (glyph.unicode != 0xFFFD && glyph.unicode < 0x80) {
      decoded.push_back(static_cast<char>(glyph.unicode));
    }
  }
  CHECK(decoded == "HoloVCS");
}

// Records everything the interpreter emits, in page order.
struct RecordingSink final : patchy::pdf::ContentSink {
  std::vector<patchy::pdf::PaintedPath> paths;
  std::vector<patchy::pdf::TextRun> texts;
  std::vector<patchy::pdf::PlacedImage> images;
  int shadings{0};
  std::vector<std::string> notices;
  // Announced transparency groups, and everything in arrival order: "path", "text:<words>",
  // "image", "group+", "group-".
  std::vector<patchy::pdf::GroupStyle> groups;
  // Soft masks, in the order they were opened ("mask+", "mask-" in the events).
  std::vector<patchy::pdf::SoftMask> masks;
  std::vector<std::string> events;

  void on_path(const patchy::pdf::PaintedPath& path) override {
    paths.push_back(path);
    events.emplace_back("path");
  }
  void on_text(const patchy::pdf::TextRun& run) override {
    texts.push_back(run);
    events.push_back("text:" + run.utf8);
  }
  void on_image(const patchy::pdf::PlacedImage& image) override {
    images.push_back(image);
    events.emplace_back("image");
  }
  void on_group_begin(const patchy::pdf::GroupStyle& style) override {
    groups.push_back(style);
    events.emplace_back("group+");
  }
  void on_group_end() override { events.emplace_back("group-"); }
  void on_soft_mask_begin(const patchy::pdf::SoftMask& mask) override {
    masks.push_back(mask);
    events.emplace_back("mask+");
  }
  void on_soft_mask_end() override { events.emplace_back("mask-"); }
  void on_shading(std::shared_ptr<const patchy::pdf::ResolvedShading>, const patchy::VectorPath&) override {
    ++shadings;
  }
  void on_notice(const std::string& text) override { notices.push_back(text); }

  [[nodiscard]] std::string all_text() const {
    std::string joined;
    for (const auto& run : texts) {
      joined += run.utf8;
      joined.push_back('\n');
    }
    return joined;
  }
};

// Runs one content stream against a document built around it.
RecordingSink interpret(const std::string& content, const std::string& extra_objects = {},
                        const std::string& page_extra = {}) {
  std::vector<std::string> objects = {
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R" + page_extra + ">>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
  };
  if (!extra_objects.empty()) {
    // The caller supplies whole objects separated by a form feed.
    std::size_t start = 0;
    while (start < extra_objects.size()) {
      const auto end = extra_objects.find('\f', start);
      objects.push_back(extra_objects.substr(start, end == std::string::npos ? end : end - start));
      if (end == std::string::npos) {
        break;
      }
      start = end + 1;
    }
  }
  RecordingSink sink;
  auto file = patchy::pdf::File::open(build_pdf(objects), nullptr);
  CHECK(file.has_value());
  if (!file.has_value() || file->pages().empty()) {
    return sink;
  }
  // One pixel per point keeps the arithmetic in the assertions readable.
  patchy::pdf::execute_page(*file, file->pages().front(), 1.0, sink);
  return sink;
}

void pdf_page_transform_flips_and_rotates() {
  patchy::pdf::Page page;
  page.media_box[0] = 0.0;
  page.media_box[1] = 0.0;
  page.media_box[2] = 200.0;
  page.media_box[3] = 100.0;
  std::copy(std::begin(page.media_box), std::end(page.media_box), std::begin(page.crop_box));

  // PDF user space is y-up from the bottom-left; document space is y-down from the
  // top-left, so the page's top-left corner (0, 100) must land on (0, 0).
  const auto upright = patchy::pdf::page_base_transform(page, 1.0);
  auto point = patchy::formats::map_point(upright, 0.0, 100.0);
  CHECK(std::abs(point[0]) < 1e-9);
  CHECK(std::abs(point[1]) < 1e-9);
  point = patchy::formats::map_point(upright, 200.0, 0.0);
  CHECK(std::abs(point[0] - 200.0) < 1e-9);
  CHECK(std::abs(point[1] - 100.0) < 1e-9);
  auto size = patchy::pdf::page_pixel_size(page, 1.0);
  CHECK(size[0] == 200 && size[1] == 100);

  // Scale carries through.
  size = patchy::pdf::page_pixel_size(page, 2.0);
  CHECK(size[0] == 400 && size[1] == 200);

  // A rotated page swaps the document's dimensions.
  page.rotate = 90;
  size = patchy::pdf::page_pixel_size(page, 1.0);
  CHECK(size[0] == 100 && size[1] == 200);
  const auto rotated = patchy::pdf::page_base_transform(page, 1.0);
  // Every corner must still land inside the rotated page.
  for (const auto& corner : {std::pair{0.0, 0.0}, std::pair{200.0, 0.0}, std::pair{0.0, 100.0},
                             std::pair{200.0, 100.0}}) {
    const auto mapped = patchy::formats::map_point(rotated, corner.first, corner.second);
    CHECK(mapped[0] >= -1e-6 && mapped[0] <= 100.0 + 1e-6);
    CHECK(mapped[1] >= -1e-6 && mapped[1] <= 200.0 + 1e-6);
  }

  // A crop box smaller than the media box sets the origin and the size.
  page.rotate = 0;
  page.crop_box[0] = 50.0;
  page.crop_box[1] = 20.0;
  page.crop_box[2] = 150.0;
  page.crop_box[3] = 80.0;
  size = patchy::pdf::page_pixel_size(page, 1.0);
  CHECK(size[0] == 100 && size[1] == 60);
  point = patchy::formats::map_point(patchy::pdf::page_base_transform(page, 1.0), 50.0, 80.0);
  CHECK(std::abs(point[0]) < 1e-9);
  CHECK(std::abs(point[1]) < 1e-9);
}

void pdf_interpreter_builds_paths_with_colors_and_winding() {
  const auto sink = interpret(
      "1 0 0 rg 10 20 30 40 re f\n"                       // a filled rectangle
      "0 0 1 RG 4 w 1 J 1 j [3 2] 0 d 5 5 m 60 70 l S\n"  // a stroked line
      "0 1 0 rg 0 0 10 10 re 20 20 10 10 re f*\n");       // two subpaths, even-odd

  CHECK(sink.paths.size() == 3);
  if (sink.paths.size() != 3) {
    return;
  }

  // Fill: red, one closed subpath of four anchors, y flipped into document space.
  const auto& rectangle = sink.paths[0];
  CHECK(rectangle.has_fill);
  CHECK(!rectangle.has_stroke);
  CHECK(rectangle.fill.color.red == 255);
  CHECK(rectangle.fill.color.green == 0);
  CHECK(rectangle.path.subpaths.size() == 1);
  CHECK(rectangle.path.subpaths[0].anchors.size() == 4);
  CHECK(rectangle.path.subpaths[0].closed);
  const auto bounds = rectangle.path.bounds();
  CHECK(bounds.has_value());
  if (bounds.has_value()) {
    CHECK(std::abs(bounds->left - 10.0) < 1e-9);
    CHECK(std::abs(bounds->right - 40.0) < 1e-9);
    // The rectangle spans y 20..60 in PDF space, so 40..80 down from the top of a
    // 100-point page.
    CHECK(std::abs(bounds->top - 40.0) < 1e-9);
    CHECK(std::abs(bounds->bottom - 80.0) < 1e-9);
  }

  // Stroke: blue, width and joins carried, dashes preserved.
  const auto& line = sink.paths[1];
  CHECK(!line.has_fill);
  CHECK(line.has_stroke);
  CHECK(line.stroke.color.blue == 255);
  CHECK(std::abs(line.stroke_style.width - 4.0) < 1e-9);
  CHECK(line.stroke_style.cap == patchy::VectorStrokeCap::Round);
  CHECK(line.stroke_style.join == patchy::VectorStrokeJoin::Round);
  CHECK(line.stroke_style.dashes.size() == 2);
  CHECK(!line.path.subpaths.empty());
  CHECK(!line.path.subpaths[0].closed);

  // Even-odd fill: both subpaths in one shape group, which is core's even-odd rule.
  const auto& holes = sink.paths[2];
  CHECK(holes.fill_even_odd);
  CHECK(holes.path.subpaths.size() == 2);
  CHECK(holes.path.subpaths[0].shape_group == holes.path.subpaths[1].shape_group);
}

void pdf_interpreter_tracks_graphics_state_and_clipping() {
  const auto sink = interpret(
      "q 1 0 0 rg 0 0 5 5 re f Q\n"          // red inside the save
      "0 0 10 10 re f\n"                     // black again after the restore
      "q 0 0 50 50 re W n 0 0 100 100 re f Q\n"  // clipped fill
      "0 0 20 20 re f\n");                   // clip is gone after Q

  CHECK(sink.paths.size() == 4);
  if (sink.paths.size() != 4) {
    return;
  }
  CHECK(sink.paths[0].fill.color.red == 255);
  // q/Q restored the colour.
  CHECK(sink.paths[1].fill.color.red == 0);
  // W n set a clip that the following fill carries.
  CHECK(!sink.paths[2].clip.subpaths.empty());
  // Q popped it.
  CHECK(sink.paths[3].clip.subpaths.empty());

  // A second clip intersects rather than replacing, which core expresses as a
  // separate shape group combined with Intersect.
  const auto nested = interpret("q 0 0 50 50 re W n 10 10 30 30 re W n 0 0 100 100 re f Q\n");
  CHECK(nested.paths.size() == 1);
  if (!nested.paths.empty()) {
    const auto& clip = nested.paths[0].clip;
    CHECK(clip.subpaths.size() == 2);
    if (clip.subpaths.size() == 2) {
      CHECK(clip.subpaths[0].shape_group != clip.subpaths[1].shape_group);
      CHECK(clip.subpaths[1].op == patchy::PathCombineOp::Intersect);
    }
  }
}

void pdf_interpreter_converts_color_spaces() {
  // DeviceCMYK through the naive ink mix, and DeviceGray.
  const auto sink = interpret(
      "0 0 0 1 k 0 0 5 5 re f\n"        // pure black
      "0 1 1 0 k 0 0 5 5 re f\n"        // magenta + yellow = red
      "0.5 g 0 0 5 5 re f\n");
  CHECK(sink.paths.size() == 3);
  if (sink.paths.size() != 3) {
    return;
  }
  CHECK(sink.paths[0].fill.color.red == 0 && sink.paths[0].fill.color.blue == 0);
  CHECK(sink.paths[1].fill.color.red == 255);
  CHECK(sink.paths[1].fill.color.green == 0);
  CHECK(sink.paths[1].fill.color.blue == 0);
  CHECK(std::abs(static_cast<int>(sink.paths[2].fill.color.red) - 128) <= 1);

  // An Indexed palette resolves through its base space.
  const auto indexed = interpret(
      "/CS0 cs 1 sc 0 0 5 5 re f\n",
      {},
      "/Resources<</ColorSpace<</CS0[/Indexed /DeviceRGB 1 <FF000000FF00>]>>>>");
  CHECK(indexed.paths.size() == 1);
  if (!indexed.paths.empty()) {
    // Index 1 is the second RGB triple in the table: 00 FF 00.
    CHECK(indexed.paths[0].fill.color.green == 255);
    CHECK(indexed.paths[0].fill.color.red == 0);
  }

  // ICCBased takes its component count from /N without applying the profile.
  const auto icc = interpret("/CS1 cs 0 0 1 sc 0 0 5 5 re f\n",
                             "<</N 3/Length 0>>\nstream\n\nendstream",
                             "/Resources<</ColorSpace<</CS1[/ICCBased 5 0 R]>>>>");
  CHECK(icc.paths.size() == 1);
  if (!icc.paths.empty()) {
    CHECK(icc.paths[0].fill.color.blue == 255);
  }
}

void pdf_interpreter_extracts_text_runs_with_position() {
  const auto sink = interpret(
      "BT /F1 12 Tf 1 0 0 1 20 80 Tm (Hello) Tj ET\n"
      "BT /F1 12 Tf 14 TL 1 0 0 1 20 80 Tm (One) ' (Two) ' ET\n",
      "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding"
      "/FirstChar 32/LastChar 122/Widths[500]>>",
      "/Resources<</Font<</F1 5 0 R>>>>");

  CHECK(sink.texts.size() == 3);
  if (sink.texts.size() != 3) {
    return;
  }
  CHECK(sink.texts[0].utf8 == "Hello");
  CHECK(std::abs(sink.texts[0].font_size - 12.0) < 1e-9);
  CHECK(sink.texts[0].family == "Helvetica");
  // Tm places the baseline at (20, 80) in PDF space, i.e. 20 down from the top of a
  // 100-point page.
  CHECK(std::abs(sink.texts[0].transform.e - 20.0) < 1e-9);
  CHECK(std::abs(sink.texts[0].transform.f - 20.0) < 1e-9);
  // The y axis is flipped, so the text matrix's vertical scale is negative.
  CHECK(sink.texts[0].transform.d < 0.0);

  // The quote operator advances by the leading each time.
  CHECK(sink.texts[1].utf8 == "One");
  CHECK(sink.texts[2].utf8 == "Two");
  CHECK(std::abs(sink.texts[2].transform.f - sink.texts[1].transform.f - 14.0) < 1e-6);
}

void pdf_interpreter_applies_kerning_and_spacing_to_text() {
  // A TJ array with a kerning adjustment, and Tc/Tw/Tz spacing.
  const auto sink = interpret(
      "BT /F1 10 Tf 1 0 0 1 0 90 Tm [(A) -1000 (B)] TJ ET\n"
      "BT /F1 10 Tf 2 Tc 1 0 0 1 0 50 Tm (AB) Tj ET\n"
      "BT /F1 10 Tf 200 Tz 1 0 0 1 0 20 Tm (AB) Tj ET\n"
      "BT /F1 10 Tf 0 Tc 100 Tz 1 0 0 1 0 5 Tm [(A) -50 (B) 120 (A)] TJ 1 0 0 rg (B) Tj ET\n",
      "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding"
      "/FirstChar 65/LastChar 66/Widths[500 500]>>",
      "/Resources<</Font<</F1 5 0 R>>>>");

  CHECK(sink.texts.size() == 6);
  if (sink.texts.size() != 6) {
    return;
  }
  // A full-em jump inside the TJ array is positioning, not kerning: the two halves
  // become separate runs, and the -1000 pushes the second one a full em to the right
  // of where "A" left off.
  CHECK(sink.texts[0].utf8 == "A");
  CHECK(sink.texts[1].utf8 == "B");
  const double gap = sink.texts[1].transform.e - sink.texts[0].transform.e;
  // 'A' advances 0.5 em = 5 units, plus the 1000/1000 em = 10 unit kern.
  CHECK(std::abs(gap - 15.0) < 1e-6);
  // Ordinary kerning keeps the word together: one run "ABA" whose intended width
  // folds the shifts in (5 + 0.5 + 5 - 1.2 + 5), and the following Tj (its own run,
  // being another colour) starts where the array left the pen.
  CHECK(sink.texts[4].utf8 == "ABA");
  CHECK(std::abs(sink.texts[4].intended_width - 14.3) < 1e-6);
  CHECK(sink.texts[5].utf8 == "B");
  CHECK(std::abs(sink.texts[5].transform.e - sink.texts[4].transform.e - 14.3) < 1e-6);

  // Character spacing widens the run's intended width: 2 glyphs x (5 + 2).
  CHECK(sink.texts[2].width_is_known);
  CHECK(std::abs(sink.texts[2].intended_width - 14.0) < 1e-6);
  // Horizontal scale doubles both the advance and the transform's x scale. The Tc of
  // 2 set in the previous block is STILL in effect: the text state parameters live
  // in the graphics state and are reset by q/Q, never by BT/ET (clause 9.3), so the
  // width here is 2 x (5 + 2) x 2, not 2 x 5 x 2.
  CHECK(std::abs(sink.texts[3].intended_width - 28.0) < 1e-6);
  CHECK(std::abs(sink.texts[3].transform.a - 20.0) < 1e-6);
}

// Issue 778: Illustrator ends a paragraph's last line with a line feed shown in its WinAnsi
// Type1 font. The encoding names no glyph at a line end, so it draws nothing: the line is all
// the text, and nothing was lost to report. A symbolic font's code 10 may be a real glyph and
// still counts as unmapped.
void pdf_interpreter_ignores_line_end_codes_in_simple_fonts() {
  const char* const resources = "/Resources<</Font<</F1 5 0 R>>>>";
  const char* const font =
      "<</Type/Font/Subtype/Type1/BaseFont/Myriad-Roman/Encoding/WinAnsiEncoding"
      "/FirstChar 32/LastChar 66/Widths[250 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 600 500]"
      "/FontDescriptor 6 0 R>>\f"
      "<</Type/FontDescriptor/FontName/Myriad-Roman/Flags 32/FontBBox[0 -200 1000 800]/ItalicAngle 0"
      "/Ascent 750/Descent -250/CapHeight 650/StemV 80>>";
  const auto sink = interpret("BT /F1 1 Tf 10 0 0 10 20 80 Tm (A)Tj 0.6 0 Td (B)Tj 0.5 0 Td (\\n)Tj ET\n"
                              "BT 10 0 0 10 20 60 Tm (\\r)Tj ET\n",
                              font, resources);
  CHECK(sink.notices.empty());
  CHECK(sink.texts.size() == 1);
  if (!sink.texts.empty()) {
    CHECK(sink.texts[0].utf8 == "AB");
  }

  const char* const symbolic =
      "<</Type/Font/Subtype/Type1/BaseFont/ABCDEF+Dingbats/Encoding/WinAnsiEncoding"
      "/FirstChar 32/LastChar 66/Widths[250 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 600 500]"
      "/FontDescriptor 6 0 R>>\f"
      "<</Type/FontDescriptor/FontName/ABCDEF+Dingbats/Flags 4/FontBBox[0 -200 1000 800]/ItalicAngle 0"
      "/Ascent 750/Descent -250/CapHeight 650/StemV 80>>";
  const auto kept = interpret("BT /F1 1 Tf 10 0 0 10 20 80 Tm (\\n)Tj ET\n", symbolic, resources);
  CHECK(kept.notices.size() == 1);
  if (kept.notices.size() == 1) {
    CHECK(kept.notices[0] == patchy::pdf::unmapped_font_notice("Dingbats"));
  }
}

// The unmapped-font notes of an import are one note naming each font once, whichever page
// or run each came from (issue 778).
void pdf_unmapped_font_notices_merge_into_one() {
  std::vector<std::string> notices;
  patchy::pdf::add_pdf_notice(notices, "A PDF font resource was missing and was substituted.");
  patchy::pdf::add_pdf_notice(notices, patchy::pdf::unmapped_font_notice("Myriad-Roman"));
  patchy::pdf::add_pdf_notice(notices, patchy::pdf::unmapped_font_notice("Myriad-Bold"));
  patchy::pdf::add_pdf_notice(notices, patchy::pdf::unmapped_font_notice("Myriad-Roman"));
  patchy::pdf::add_pdf_notice(notices, patchy::pdf::unmapped_font_notice("Myriad-Bold, Minion-Regular"));
  patchy::pdf::add_pdf_notice(notices, "A PDF font resource was missing and was substituted.");
  CHECK(notices.size() == 2);
  if (notices.size() == 2) {
    CHECK(notices[0] == "A PDF font resource was missing and was substituted.");
    CHECK(notices[1] == patchy::pdf::unmapped_font_notice("Myriad-Roman, Myriad-Bold, Minion-Regular"));
    const std::string prefix = patchy::pdf::unmapped_font_notice_prefix();
    const std::string suffix = patchy::pdf::unmapped_font_notice_suffix();
    CHECK(notices[1] == prefix + "Myriad-Roman, Myriad-Bold, Minion-Regular" + suffix);
  }
}

// The font of the join tests: A, B and the space are 600, 500 and 250 wide.
const char* const kJoinFont =
    "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding"
    "/FirstChar 32/LastChar 66/Widths[250 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 600 500]>>";
const char* const kJoinResources = "/Resources<</Font<</F1 5 0 R>>>>";

// Issue 778: Illustrator 9 (and Qt's PDF engine) write every letter as its own Tj with a
// Td between. Operators that draw in one style and each start where the last left the
// pen are one run, so a line is one text layer.
void pdf_interpreter_joins_letter_by_letter_text_into_one_run() {
  // Illustrator's form: a unit font scaled by Tm, Td moves in ems. The move after the
  // first A is 0.588 where its advance is 0.6: pair kerning, folded into the width.
  const auto sink = interpret(
      "BT /F1 1 Tf 10 0 0 10 20 80 Tm (A)Tj 0.588 0 Td (B)Tj 0.5 0 Td ( )Tj 0.25 0 Td (A)Tj 0.6 0 Td (B)Tj ET\n"
      // The next line, in its own text object: a new run.
      "BT 10 0 0 10 20 68 Tm (B)Tj 0.5 0 Td (A)Tj ET\n",
      kJoinFont, kJoinResources);
  CHECK(sink.texts.size() == 2);
  if (sink.texts.size() != 2) {
    return;
  }
  const auto& line = sink.texts[0];
  CHECK(line.utf8 == "AB AB");
  // Placed by the first letter: Tm's origin, the unit font scaled to 10.
  CHECK(std::abs(line.transform.e - 20.0) < 1e-9);
  CHECK(std::abs(line.transform.f - 20.0) < 1e-9);
  CHECK(std::abs(line.transform.a - 10.0) < 1e-9);
  CHECK(std::abs(line.font_size - 1.0) < 1e-9);
  // From the first letter's origin to the end of the last: the four moves and B's advance.
  CHECK(line.width_is_known);
  CHECK(std::abs(line.intended_width - (0.588 + 0.5 + 0.25 + 0.6 + 0.5)) < 1e-9);
  CHECK(sink.texts[1].utf8 == "BA");
  CHECK(std::abs(sink.texts[1].transform.f - 32.0) < 1e-9);
  CHECK(std::abs(sink.texts[1].intended_width - 1.1) < 1e-9);

  // The same through a rotated text matrix, absolute Tm per letter, and a TJ array that
  // carries on from a Tj: where the pen is decides, not which operator moved it.
  const auto turned = interpret(
      "BT /F1 10 Tf 0 1 -1 0 50 10 Tm (A)Tj 0 1 -1 0 50 16 Tm [(B) -100 (A)]TJ (B)Tj ET\n", kJoinFont,
      kJoinResources);
  CHECK(turned.texts.size() == 1);
  if (!turned.texts.empty()) {
    CHECK(turned.texts[0].utf8 == "ABAB");
    CHECK(std::abs(turned.texts[0].intended_width - (6.0 + 5.0 + 1.0 + 6.0 + 5.0)) < 1e-9);
  }

  // The document reader builds one layer for the line, named by its words, and hands
  // the Qt pass the run's whole width (document pixels at 2 px per point).
  const std::string content =
      "BT /F1 1 Tf 10 0 0 10 20 80 Tm (A)Tj 0.588 0 Td (B)Tj 0.5 0 Td ( )Tj 0.25 0 Td (A)Tj 0.6 0 Td (B)Tj ET\n";
  patchy::pdf::VectorReadOptions options;
  options.pixels_per_point = 2.0;
  const auto result = patchy::pdf::read_page_as_vectors(
      build_pdf({
          "<</Type/Catalog/Pages 2 0 R>>",
          "<</Type/Pages/Kids[3 0 R]/Count 1>>",
          std::string("<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R") + kJoinResources + ">>",
          "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
          kJoinFont,
      }),
      options);
  CHECK(result.text_layers == 1);
  CHECK(result.document.layers().size() == 1);
  if (result.document.layers().size() == 1) {
    const auto& layer = result.document.layers()[0];
    CHECK(layer.name() == "AB AB");
    CHECK(layer.metadata().at(patchy::kLayerMetadataText) == "AB AB");
    CHECK(std::abs(std::stod(layer.metadata().at(patchy::kLayerMetadataPdfTextIntendedWidth)) - 2.438 * 10.0 * 2.0) <
          1e-6);
  }
}

// What still ends a run: a real gap along the line (a word gap written as a move, a tab,
// a column), another baseline, a step backwards, and any change of style.
void pdf_interpreter_splits_text_runs_at_gaps_and_style_changes() {
  const auto texts_of = [](const std::string& content) {
    std::vector<std::string> texts;
    for (const auto& run : interpret(content, kJoinFont, kJoinResources).texts) {
      texts.push_back(run.utf8);
    }
    return texts;
  };
  using Texts = std::vector<std::string>;
  // A is 6 units wide at size 10. One unit of kerning either way joins...
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 7 0 Td (B)Tj ET\n") == Texts{"AB"});
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 5 0 Td (B)Tj ET\n") == Texts{"AB"});
  // ...a quarter of an em (a space's worth, with no space written) does not, nor does a column.
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 8.5 0 Td (B)Tj ET\n") == (Texts{"A", "B"}));
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 60 0 Td (B)Tj ET\n") == (Texts{"A", "B"}));
  // Drawn again from the line start (a faked bold, or a shadow a little lower), or on the
  // line below. A letter raised on the same line is a step of the run, not a new one
  // (pdf_interpreter_joins_letters_at_other_heights_as_steps).
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 0.3 0 Td (A)Tj ET\n") == (Texts{"A", "A"}));
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 0.3 -0.3 Td (A)Tj ET\n") == (Texts{"A", "A"}));
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 6 -12 Td (B)Tj ET\n") == (Texts{"A", "B"}));
  // Colour, size, spacing, stretch, render mode, blend mode and clip each start a run.
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 6 0 Td 1 0 0 rg (B)Tj ET\n") == (Texts{"A", "B"}));
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 6 0 Td /F1 12 Tf (B)Tj ET\n") == (Texts{"A", "B"}));
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 6 0 Td 1 Tc (B)Tj ET\n") == (Texts{"A", "B"}));
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 6 0 Td 150 Tz (B)Tj ET\n") == (Texts{"A", "B"}));
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 6 0 Td 1 Tr (B)Tj ET\n") == (Texts{"A", "B"}));
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj ET q 0 0 100 100 re W n BT 26 80 Td (B)Tj ET Q\n") ==
        (Texts{"A", "B"}));
  // The same two letters with nothing between them, for contrast, across text objects.
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj ET BT 26 80 Td (B)Tj ET\n") == Texts{"AB"});

  // Something painted between two letters keeps its place in the stacking order: the
  // run ends before it.
  const auto stacked = interpret("BT /F1 10 Tf 20 80 Td (A)Tj ET 0 0 5 5 re f BT 26 80 Td (B)Tj ET\n", kJoinFont,
                                 kJoinResources);
  CHECK(stacked.texts.size() == 2);
  CHECK(stacked.paths.size() == 1);

  // A font that declares no widths gives no pen position to compare, so its operators
  // stay separate runs; one TJ array is still one run.
  const auto unmeasured = interpret(
      "BT /F1 10 Tf 20 80 Td (A)Tj 6 0 Td (B)Tj 20 0 Td [(A) -50 (B)]TJ ET\n",
      "<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>", kJoinResources);
  CHECK(unmeasured.texts.size() == 3);
  if (unmeasured.texts.size() == 3) {
    CHECK(unmeasured.texts[2].utf8 == "AB");
  }
}

// Issue 778, round 4: letters of one line set at different heights are one run with steps.
// A text rise (Ts) or a moved origin both count; the next letter must start where the pen is.
// Lettering whose letters are each placed by hand is usually letterspaced as well: a gap of up
// to an em joins between operators of one glyph each, and only with a change of height.
void pdf_interpreter_joins_letters_at_other_heights_as_steps() {
  const auto runs_of = [](const std::string& content) {
    return interpret(content, kJoinFont, kJoinResources).texts;
  };
  const auto near = [](double a, double b) { return std::abs(a - b) < 1e-9; };

  // A rise: "B" 4 units above "A", written where A's advance ended.
  const auto raised = runs_of("BT /F1 10 Tf 20 80 Td (A)Tj 6 0 Td 4 Ts (B)Tj ET\n");
  CHECK(raised.size() == 1);
  if (raised.size() == 1) {
    const auto& run = raised[0];
    CHECK(run.utf8 == "AB");
    CHECK(near(run.intended_width, 11.0));
    CHECK(run.steps.size() == 1);
    if (run.steps.size() == 1) {
      CHECK(run.steps[0].utf8_start == 1);
      CHECK(near(run.steps[0].rise, 4.0));
      CHECK(near(run.steps[0].gap, 0.0));
    }
    CHECK(run.character_starts == (std::vector<double>{0.0, 6.0}));
  }
  // Back on the first baseline afterwards: a second step, at height zero.
  const auto back = runs_of("BT /F1 10 Tf 20 80 Td (A)Tj 6 0 Td 4 Ts (B)Tj 5 0 Td 0 Ts (A)Tj ET\n");
  CHECK(back.size() == 1);
  if (back.size() == 1 && back[0].steps.size() == 2) {
    CHECK(back[0].utf8 == "ABA");
    CHECK(back[0].steps[1].utf8_start == 2);
    CHECK(near(back[0].steps[1].rise, 0.0));
  } else {
    CHECK(back.size() == 1 && back[0].steps.size() == 2);
  }

  // Lettering: every letter its own text object, 0.6 em apart, each at its own height (a
  // unit font scaled by Tm, as Illustrator writes it). A is 0.6 em wide and B 0.5.
  const auto lettering = runs_of("BT /F1 1 Tf 10 0 0 10 20 80 Tm (A)Tj ET\n"
                                 "BT 10 0 0 10 32 83 Tm (B)Tj ET\n"
                                 "BT 10 0 0 10 43 79 Tm (A)Tj ET\n");
  CHECK(lettering.size() == 1);
  if (lettering.size() == 1) {
    const auto& run = lettering[0];
    CHECK(run.utf8 == "ABA");
    // Placed by its first letter; from there to the end of the last.
    CHECK(near(run.transform.e, 20.0) && near(run.transform.f, 20.0));
    CHECK(near(run.intended_width, 2.3 + 0.6));
    CHECK(run.steps.size() == 2);
    if (run.steps.size() == 2) {
      CHECK(run.steps[0].utf8_start == 1 && near(run.steps[0].rise, 0.3) && near(run.steps[0].gap, 0.6));
      CHECK(run.steps[1].utf8_start == 2 && near(run.steps[1].rise, -0.1) && near(run.steps[1].gap, 0.6));
    }
    CHECK(run.character_starts.size() == 3);
    if (run.character_starts.size() == 3) {
      CHECK(near(run.character_starts[1], 1.2) && near(run.character_starts[2], 2.3));
    }
  }

  using Texts = std::vector<std::string>;
  const auto texts_of = [&runs_of](const std::string& content) {
    Texts texts;
    for (const auto& run : runs_of(content)) {
      texts.push_back(run.utf8);
    }
    return texts;
  };
  // What stays apart. Words (operators of more than one glyph) placed apart at different
  // heights are labels, not lettering.
  CHECK(texts_of("BT /F1 1 Tf 10 0 0 10 20 80 Tm (AB)Tj ET BT 10 0 0 10 37 83 Tm (BA)Tj ET\n") ==
        (Texts{"AB", "BA"}));
  // Letters spaced out on ONE baseline: a gap that wide is a word gap, a tab or a column.
  CHECK(texts_of("BT /F1 1 Tf 10 0 0 10 20 80 Tm (A)Tj ET BT 10 0 0 10 32 80 Tm (B)Tj ET\n") == (Texts{"A", "B"}));
  // More than an em away along the line, or most of a line higher.
  CHECK(texts_of("BT /F1 1 Tf 10 0 0 10 20 80 Tm (A)Tj ET BT 10 0 0 10 38 83 Tm (B)Tj ET\n") == (Texts{"A", "B"}));
  CHECK(texts_of("BT /F1 1 Tf 10 0 0 10 20 80 Tm (A)Tj ET BT 10 0 0 10 26 89 Tm (B)Tj ET\n") == (Texts{"A", "B"}));
  // A rise does not join across another size or colour either.
  CHECK(texts_of("BT /F1 10 Tf 20 80 Td (A)Tj 6 0 Td 4 Ts /F1 6 Tf (B)Tj ET\n") == (Texts{"A", "B"}));
  // In a run that has stepped, a spaced letter on the same height as the one before carries on.
  CHECK(texts_of("BT /F1 1 Tf 10 0 0 10 20 80 Tm (A)Tj ET BT 10 0 0 10 32 83 Tm (B)Tj ET "
                 "BT 10 0 0 10 43 83 Tm (A)Tj ET\n") == Texts{"ABA"});

  // The document reader: one layer, a style run per stretch with its height as the baseline
  // shift, the gap as tracking on the letter before it (thousandths of an em), and where the
  // file starts each letter for the render pass (document pixels at 2 px per point).
  const std::string content = "BT /F1 1 Tf 10 0 0 10 20 80 Tm (A)Tj ET\n"
                              "BT 10 0 0 10 32 83 Tm (B)Tj ET\n"
                              "BT 10 0 0 10 43 79 Tm (A)Tj ET\n";
  patchy::pdf::VectorReadOptions options;
  options.pixels_per_point = 2.0;
  const auto result = patchy::pdf::read_page_as_vectors(
      build_pdf({
          "<</Type/Catalog/Pages 2 0 R>>",
          "<</Type/Pages/Kids[3 0 R]/Count 1>>",
          std::string("<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R") + kJoinResources + ">>",
          "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
          kJoinFont,
      }),
      options);
  CHECK(result.text_layers == 1);
  CHECK(result.document.layers().size() == 1);
  if (result.document.layers().size() == 1) {
    const auto& layer = result.document.layers()[0];
    CHECK(layer.metadata().at(patchy::kLayerMetadataText) == "ABA");
    CHECK(layer.metadata().at(patchy::kLayerMetadataPdfTextCharacterStarts) == "0 24 46");
    const auto runs = patchy::psd::text_style_runs_from_layer(layer);
    CHECK(runs.size() == 3);
    if (runs.size() == 3) {
      CHECK(runs[0].start == 0 && runs[0].length == 1 && runs[1].start == 1 && runs[2].start == 2);
      CHECK(std::abs(runs[0].baseline_shift) < 1e-6 && std::abs(runs[0].tracking - 600.0) < 1e-3);
      CHECK(std::abs(runs[1].baseline_shift - 0.3) < 1e-6 && std::abs(runs[1].tracking - 600.0) < 1e-3);
      CHECK(std::abs(runs[2].baseline_shift + 0.1) < 1e-6 && std::abs(runs[2].tracking) < 1e-3);
    }
  }
}

// Issue 778, round 4, on the issue's own file: the ten letters of "RÉPUBLIQUE", each a point
// text of its own at its own height in the Illustrator 9 file, are one text layer with the
// heights as baseline shifts, and every text layer starts on the baseline the file gives it.
void pdf_local_stamp_text_keeps_the_files_baselines_if_available() {
  const auto path = patchy::test::local_format_fixture_path("pdf", "issue-778-Stamp.pdf");
  patchy::test::skip_unless_exists(path);
  std::ifstream stream(path, std::ios::binary);
  CHECK(stream.good());
  const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  patchy::pdf::VectorReadOptions options;
  options.pixels_per_point = 2.0;
  const auto result = patchy::pdf::read_page_as_vectors(bytes, options);

  // Where the file's text matrices put each line's first letter, in page points, and the
  // page's origin (the MediaBox is -90 90 702 702): x right of -90, y down from 702.
  struct Expected {
    const char* text;
    double x;
    double y;
    int seen{0};
  };
  std::vector<Expected> expected{{"Stamp Collectors", 483.0, 522.001},
                                 {"e-mail", 493.0, 225.0},
                                 {"DEUTSCHE BUNDESPOST", 167.771, 456.1934},
                                 {"Wissenschaft", 167.7358, 390.1582},
                                 {"3,00", 254.8408, 392.6973},
                                 {"R\xC3\x89PUBLIQUE", 255.8174, 448.3877}};
  const auto number_list = [](const std::string& text) {
    std::vector<double> numbers;
    std::size_t at = 0;
    while (at < text.size()) {
      std::size_t used = 0;
      numbers.push_back(std::stod(text.substr(at), &used));
      at += used;
      while (at < text.size() && text[at] == ' ') {
        ++at;
      }
    }
    return numbers;
  };
  int nippon = 0;
  int sixty = 0;
  int menu = 0;
  bool lone_letter = false;
  const auto visit = [&](auto&& self, const std::vector<patchy::Layer>& layers) -> void {
    for (const auto& layer : layers) {
      self(self, layer.children());
      const auto text = layer.metadata().find(patchy::kLayerMetadataText);
      const auto xfrm = layer.metadata().find(patchy::kLayerMetadataPdfTextXfrm);
      if (text == layer.metadata().end() || xfrm == layer.metadata().end()) {
        continue;
      }
      const auto matrix = number_list(xfrm->second);
      CHECK(matrix.size() == 6);
      if (matrix.size() != 6) {
        continue;
      }
      const auto starts_at = [&matrix](double x, double y) {
        return std::abs(matrix[4] - (x + 90.0) * 2.0) < 0.01 && std::abs(matrix[5] - (702.0 - y) * 2.0) < 0.01;
      };
      for (auto& item : expected) {
        if (text->second == item.text) {
          ++item.seen;
          CHECK(starts_at(item.x, item.y));
        }
      }
      // Two stamps say NIPPON and three have a 60: each is where its own matrix puts it.
      nippon += text->second == "NIPPON" && (starts_at(24.6025, 451.8579) || starts_at(83.9429, 387.1953)) ? 1 : 0;
      sixty += text->second == "60" && (starts_at(211.8462, 390.0098) || starts_at(83.7588, 392.7168) ||
                                        starts_at(37.458, 394.0791))
                   ? 1
                   : 0;
      lone_letter = lone_letter || text->second == "R" || text->second == "P" || text->second == "Q";
      if (text->second.rfind("Artistic", 0) == 0) {
        ++menu;
        CHECK(starts_at(30.0, 502.0));
        // The menu line is one layer, and the file says where each of its words starts:
        // "Classics" is its 17th character, 48.34 pt along the line (96.68 px).
        const auto starts = layer.metadata().find(patchy::kLayerMetadataPdfTextCharacterStarts);
        CHECK(starts != layer.metadata().end());
        if (starts != layer.metadata().end()) {
          const auto offsets = number_list(starts->second);
          CHECK(offsets.size() == text->second.size());
          if (offsets.size() > 16) {
            CHECK(std::abs(offsets[16] - 96.68) < 0.01);
          }
        }
      }
      if (text->second != "R\xC3\x89PUBLIQUE") {
        continue;
      }
      // One style run per letter: its height above the R's baseline in ems (the reader's
      // size here is the unit font's 1; the 5.4691 pt are in the matrix), and the space the
      // file leaves after it as tracking.
      const auto runs = patchy::psd::text_style_runs_from_layer(layer);
      const std::array<double, 10> baselines{448.3877, 450.7529, 448.585,  448.3662, 447.5947,
                                             450.7607, 449.2412, 451.4814, 451.0947, 450.3105};
      CHECK(runs.size() == baselines.size());
      if (runs.size() != baselines.size()) {
        continue;
      }
      for (std::size_t index = 0; index < runs.size(); ++index) {
        CHECK(runs[index].start == static_cast<int>(index) && runs[index].length == 1);
        CHECK(std::abs(runs[index].baseline_shift - (baselines[index] - baselines[0]) / 5.4691) < 1e-3);
        // Letterspaced by more than half an em, except after the last letter.
        CHECK(index + 1 == runs.size() ? std::abs(runs[index].tracking) < 1e-6
                                       : runs[index].tracking > 400.0 && runs[index].tracking < 1000.0);
      }
    }
  };
  visit(visit, result.document.layers());
  for (const auto& item : expected) {
    CHECK(item.seen == 1);
  }
  CHECK(nippon == 2);
  CHECK(sixty == 3);
  CHECK(menu == 1);
  CHECK(!lone_letter);
}

// Issue 859: what the document reader makes of a word processor's page. The fonts are 500
// wide for every character: F1 Times New Roman, F2 its bold, F3 Arial. One pixel per point on
// a 600 x 400 page, so a baseline at y is at 400 - y in the document.
patchy::pdf::VectorReadResult read_text_page(const std::string& content) {
  std::string widths = "/Encoding/WinAnsiEncoding/FirstChar 32/LastChar 126/Widths[";
  for (int code = 32; code <= 126; ++code) {
    widths += "500 ";
  }
  widths += "]>>";
  const std::string font = "<</Type/Font/Subtype/TrueType/BaseFont/";
  patchy::pdf::VectorReadOptions options;
  options.pixels_per_point = 1.0;
  return patchy::pdf::read_page_as_vectors(
      build_pdf({
          "<</Type/Catalog/Pages 2 0 R>>",
          "<</Type/Pages/Kids[3 0 R]/Count 1>>",
          "<</Type/Page/Parent 2 0 R/MediaBox[0 0 600 400]/Contents 4 0 R"
          "/Resources<</Font<</F1 5 0 R/F2 6 0 R/F3 7 0 R>>>>>>",
          "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
          font + "TimesNewRomanPSMT" + widths,
          font + "TimesNewRomanPS-BoldMT" + widths,
          font + "ArialMT" + widths,
      }),
      options);
}

// The layers' texts (a shape or an image as its name) from the top of the Layers panel down.
std::vector<std::string> panel_names(const patchy::pdf::VectorReadResult& result) {
  std::vector<std::string> names;
  const auto& layers = result.document.layers();
  for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
    const auto text = layer->metadata().find(patchy::kLayerMetadataText);
    names.push_back(text == layer->metadata().end() ? layer->name() : text->second);
  }
  return names;
}

std::string text_show(const char* font, double size, double x, double y, const std::string& text) {
  std::string escaped;
  for (const char character : text) {
    if (character == '(' || character == ')') {
      escaped.push_back('\\');
    }
    escaped.push_back(character);
  }
  return "BT /" + std::string(font) + " " + std::to_string(size) + " Tf " + std::to_string(x) + " " +
         std::to_string(y) + " Td (" + escaped + ")Tj ET\n";
}

std::vector<double> listed_numbers(const std::string& text) {
  std::istringstream stream(text);
  stream.imbue(std::locale::classic());
  std::vector<double> numbers;
  for (double number = 0.0; stream >> number;) {
    numbers.push_back(number);
  }
  return numbers;
}

using PanelNames = std::vector<std::string>;

// A clip that holds everything an object paints is no mask: the page and the rows a word
// processor clips to. One that cuts something stays.
void pdf_vector_import_leaves_out_clips_that_cut_nothing() {
  const auto masked = [](const std::string& content) {
    const auto result = read_text_page(content);
    CHECK(result.document.layers().size() == 1);
    return result.document.layers().size() == 1 && result.document.layers()[0].vector_mask() != nullptr;
  };
  const std::string line = text_show("F1", 20, 50, 200, "Words");
  CHECK(!masked("q 0 0.028 599.97 399.97 re W* n " + line + " Q\n"));
  // A row a hair above the font's descent (0.22 em, 4.4 here), as LibreOffice writes it.
  CHECK(!masked("q 0 195.8 600 24 re W* n " + line + " Q\n"));
  // The page and the row, one inside the other.
  CHECK(!masked("q 0 0 600 400 re W n 0 195 600 24 re W n " + line + " Q\n"));
  // Cut through the letters, at their left, or at the end of the line (50 + 5 x 10 = 100).
  CHECK(masked("q 0 200 600 8 re W n " + line + " Q\n"));
  CHECK(masked("q 55 190 600 30 re W n " + line + " Q\n"));
  CHECK(masked("q 0 190 95 30 re W n " + line + " Q\n"));
  CHECK(masked("q 0 0 600 400 re W n 0 200 600 8 re W n " + line + " Q\n"));
  // Not a rectangle, and a hole cut by a second outline, even where both hold the text.
  CHECK(masked("q -600 200 m 300 1000 l 1200 200 l 300 -600 l h W n " + line + " Q\n"));
  CHECK(masked("q 0 0 600 400 re 10 10 580 380 re W* n " + line + " Q\n"));

  // Shapes by their outline and their stroke.
  CHECK(!masked("q 0 0 600 400 re W n 100 100 50 50 re f Q\n"));
  CHECK(!masked("q 90 90 70 70 re W n 100 100 50 50 re f Q\n"));
  CHECK(masked("q 110 90 70 70 re W n 100 100 50 50 re f Q\n"));
  CHECK(masked("q 99 99 52 52 re W n 6 w 100 100 50 50 re S Q\n"));
  // An image on its square.
  const std::string image = "BI /W 1 /H 1 /CS /G /BPC 8 ID \x40 EI";
  CHECK(!masked("q 90 90 70 70 re W n 50 0 0 50 100 100 cm " + image + " Q\n"));
  CHECK(masked("q 90 90 40 70 re W n 50 0 0 50 100 100 cm " + image + " Q\n"));
}

// One line of text in several fonts, sizes or text objects is one layer with style runs.
void pdf_vector_import_joins_a_line_across_fonts_and_clips() {
  const auto names = [](const std::string& content) { return panel_names(read_text_page(content)); };
  // "(2007" in bold 14 and "2027)" in Regular 12, the second a fiftieth of an em past the pen:
  // 83 + 5 x 7 = 118.
  const auto mixed = read_text_page(text_show("F2", 14, 83, 200, "(2007") + text_show("F1", 12, 118.2, 200, "2027)"));
  CHECK(mixed.document.layers().size() == 1);
  CHECK(mixed.text_layers == 1);
  if (mixed.document.layers().size() == 1) {
    const auto& layer = mixed.document.layers()[0];
    const auto& metadata = layer.metadata();
    CHECK(metadata.at(patchy::kLayerMetadataText) == "(20072027)");
    CHECK(metadata.at(patchy::kLayerMetadataTextFlow) == "point");
    CHECK(metadata.at(patchy::kLayerMetadataTextBold) == "true");
    CHECK(!metadata.contains(patchy::kLayerMetadataTextLayoutMode));
    const auto runs = patchy::psd::text_style_runs_from_layer(layer);
    CHECK(runs.size() == 2);
    if (runs.size() == 2) {
      CHECK(runs[0].start == 0 && runs[0].length == 5 && runs[0].bold && std::abs(runs[0].size - 14.0) < 1e-6);
      CHECK(runs[1].start == 5 && runs[1].length == 5 && !runs[1].bold && std::abs(runs[1].size - 12.0) < 1e-6);
      CHECK(!runs[1].leading.has_value());
    }
    // Every character where the file starts it, and the end of the line.
    const auto starts = listed_numbers(metadata.at(patchy::kLayerMetadataPdfTextCharacterStarts));
    const std::vector<double> expected{0, 7, 14, 21, 28, 35.2, 41.2, 47.2, 53.2, 59.2};
    CHECK(starts.size() == expected.size());
    for (std::size_t index = 0; index < std::min(starts.size(), expected.size()); ++index) {
      CHECK(std::abs(starts[index] - expected[index]) < 1e-6);
    }
    CHECK(std::abs(std::stod(metadata.at(patchy::kLayerMetadataPdfTextIntendedWidth)) - 65.2) < 1e-6);
  }
  // The same sizes written as a unit font under a scaled matrix.
  const auto scaled = read_text_page("BT /F2 1 Tf 14 0 0 14 83 200 Tm (\\(2007)Tj /F1 12 Tf 1 0 0 1 118 200 Tm (2027\\))Tj ET\n");
  CHECK(scaled.document.layers().size() == 1);
  if (scaled.document.layers().size() == 1) {
    const auto runs = patchy::psd::text_style_runs_from_layer(scaled.document.layers()[0]);
    CHECK(runs.size() == 2 && std::abs(runs.back().size / runs.front().size - 12.0 / 14.0) < 1e-6);
    CHECK(std::stod(scaled.document.layers()[0].metadata().at(patchy::kLayerMetadataTextSize)) == runs.front().size);
  }

  // A size below zero under a matrix that turns it back is the same text as any other.
  const auto negative = read_text_page("BT /F1 -12 Tf -1 0 0 -1 100 200 Tm (neg)Tj ET\n");
  CHECK(negative.document.layers().size() == 1);
  if (negative.document.layers().size() == 1) {
    const auto& metadata = negative.document.layers()[0].metadata();
    const auto runs = patchy::psd::text_style_runs_from_layer(negative.document.layers()[0]);
    CHECK(metadata.at(patchy::kLayerMetadataTextSize) == "12");
    CHECK(runs.size() == 1 && std::abs(runs[0].size - 12.0) < 1e-6);
    CHECK(listed_numbers(metadata.at(patchy::kLayerMetadataPdfTextCharacterStarts)) == (std::vector<double>{0, 6, 12}));
    CHECK(std::abs(std::stod(metadata.at(patchy::kLayerMetadataPdfTextIntendedWidth)) - 18.0) < 1e-6);
  }

  // A page number after "Page | " with the clip changing between them, and the lone space a
  // writer sets at the end of a line. Both clips hold the text.
  CHECK(names("q 0 0 600 400 re W* n " + text_show("F3", 12, 400, 53.65, "Page | ") + "Q q 0 50.7 600 14.6 re W* n " +
              text_show("F3", 12, 442.05, 53.65, "1") + text_show("F3", 12, 448.03, 53.65, " ") + "Q\n") ==
        PanelNames{"Page | 1 "});
  // A clip that cuts stays with its own text.
  CHECK(names("q 0 0 600 400 re W* n " + text_show("F1", 12, 100, 200, "Page ") + "Q q 0 200 600 4 re W* n " +
              text_show("F1", 12, 130, 200, "12") + "Q\n") == (PanelNames{"Page ", "12"}));
  // A word gap written as a move (0.3 em) becomes a space; wider is a column (0.6 em), and
  // letters spaced out one by one are no words.
  const auto words = read_text_page(text_show("F1", 10, 100, 200, "one") + text_show("F2", 10, 118, 200, "two"));
  CHECK(panel_names(words) == PanelNames{"one two"});
  if (words.document.layers().size() == 1) {
    CHECK(listed_numbers(words.document.layers()[0].metadata().at(patchy::kLayerMetadataPdfTextCharacterStarts)) ==
          (std::vector<double>{0, 5, 10, 15, 18, 23, 28}));
  }
  CHECK(names(text_show("F1", 10, 100, 200, "one") + text_show("F2", 10, 121, 200, "two")).size() == 2);
  CHECK(names(text_show("F1", 10, 100, 200, "o") + text_show("F1", 10, 108, 200, "n")).size() == 2);
  // A colored word is a style run as well.
  const auto colored = read_text_page(text_show("F1", 10, 100, 200, "see ") + "0 0 1 rg " +
                                      text_show("F1", 10, 120, 200, "here") + "0 g " + text_show("F1", 10, 140, 200, "."));
  CHECK(panel_names(colored) == PanelNames{"see here."});
  if (colored.document.layers().size() == 1) {
    const auto runs = patchy::psd::text_style_runs_from_layer(colored.document.layers()[0]);
    CHECK(runs.size() == 3 && runs[1].color.blue == 255 && runs[2].color.blue == 0);
  }
  // Another baseline, outlined text and something painted between stay apart.
  CHECK(names(text_show("F1", 10, 100, 200, "one") + text_show("F2", 8, 115, 204, "two")).size() == 2);
  CHECK(names(text_show("F1", 10, 100, 200, "one") + "1 Tr " + text_show("F2", 10, 115, 200, "two")).size() == 2);
  CHECK(names(text_show("F1", 10, 100, 200, "one") + "300 20 50 50 re f " + text_show("F2", 10, 115, 200, "two"))
            .size() == 3);
}

// Lines that follow each other evenly from one left edge are one point text layer: a line
// break per line and the file's distance between them as leading.
void pdf_vector_import_joins_even_lines_into_a_paragraph() {
  const auto names = [](const std::string& content) { return panel_names(read_text_page(content)); };
  const auto line = [](double x, double y, const std::string& text, const char* font = "F1", double size = 16) {
    return text_show(font, size, x, y, text);
  };
  // Two paragraphs of 18.4 pt lines, 32.4 pt apart, with the line-end spaces of their own.
  const auto two = read_text_page(line(72, 300, "First line") + line(152.2, 300, " ") + line(72, 281.6, "second") +
                                  line(72, 263.2, "third") + line(72, 230.8, "Next one") + line(72, 212.4, "ends here"));
  CHECK(panel_names(two) == (PanelNames{"First line \nsecond\nthird", "Next one\nends here"}));
  CHECK(two.text_layers == 2);
  if (two.document.layers().size() == 2) {
    const auto& layer = two.document.layers()[1];
    const auto& metadata = layer.metadata();
    CHECK(layer.name() == "First line  second third");
    CHECK(metadata.at(patchy::kLayerMetadataTextFlow) == "point");
    CHECK(metadata.at(patchy::kLayerMetadataTextLayoutMode) == patchy::kTextLayoutModePhotoshop);
    const auto runs = patchy::psd::text_style_runs_from_layer(layer);
    CHECK(!runs.empty());
    int covered = 0;
    for (const auto& run : runs) {
      CHECK(run.start == covered);
      covered += run.length;
      CHECK(run.leading.has_value() && std::abs(*run.leading - 18.4) < 1e-6);
    }
    CHECK(covered == 24);
    const auto paragraphs = patchy::psd::text_paragraph_runs_from_layer(layer);
    CHECK(paragraphs.size() == 3);
    if (paragraphs.size() == 3) {
      CHECK(paragraphs[0].length == 12 && paragraphs[1].start == 12 && paragraphs[1].length == 7);
      CHECK(paragraphs[2].start == 19 && paragraphs[2].length == 5);
    }
    // Each line counts from its own left edge, and a break stands where its line ends.
    const auto starts = listed_numbers(metadata.at(patchy::kLayerMetadataPdfTextCharacterStarts));
    CHECK(starts.size() == 24);
    if (starts.size() == 24) {
      CHECK(std::abs(starts[9] - 72.0) < 1e-6);    // "e" of "line"
      CHECK(std::abs(starts[10] - 80.2) < 1e-6);   // the space of its own
      CHECK(std::abs(starts[11] - 88.2) < 1e-6);   // the break
      CHECK(std::abs(starts[12]) < 1e-6 && std::abs(starts[13] - 8.0) < 1e-6);
      CHECK(std::abs(starts[18] - 48.0) < 1e-6 && std::abs(starts[19]) < 1e-6);
    }
    CHECK(std::abs(std::stod(metadata.at(patchy::kLayerMetadataPdfTextIntendedWidth)) - 40.0) < 1e-6);
  }

  // A bold word inside a line does not break the paragraph; a bold line of its own does.
  CHECK(names(line(72, 300, "First line") + line(72, 281.6, "a ") + line(88, 281.6, "bold", "F2") +
              line(120, 281.6, " word here") + line(72, 263.2, "third")) ==
        PanelNames{"First line\na bold word here\nthird"});
  CHECK(names(line(72, 300, "Name", "F2") + line(72, 281.6, "his title")) == (PanelNames{"Name", "his title"}));
  // A line that begins in a smaller size: every run keeps its own, and its place.
  const auto sizes = read_text_page(line(72, 300, "First line") + line(72, 281.6, "two ", "F1", 12) +
                                    line(96, 281.6, "words here"));
  CHECK(panel_names(sizes) == PanelNames{"First line\ntwo words here"});
  if (sizes.document.layers().size() == 1) {
    const auto& layer = sizes.document.layers()[0];
    const auto runs = patchy::psd::text_style_runs_from_layer(layer);
    CHECK(runs.size() == 3 && std::abs(runs[0].size - 16.0) < 1e-6 && std::abs(runs[1].size - 12.0) < 1e-6 &&
          std::abs(runs[2].size - 16.0) < 1e-6);
    const auto starts = listed_numbers(layer.metadata().at(patchy::kLayerMetadataPdfTextCharacterStarts));
    CHECK(starts.size() == 25);
    if (starts.size() == 25) {
      CHECK(std::abs(starts[12] - 6.0) < 1e-6 && std::abs(starts[15] - 24.0) < 1e-6 &&
            std::abs(starts[16] - 32.0) < 1e-6);
    }
  }
  // Another size, another left edge (an indent), and a line of one character.
  CHECK(names(line(72, 300, "First") + line(72, 284, "second", "F1", 14)).size() == 2);
  CHECK(names(line(72, 300, "First") + line(90, 281.6, "second")).size() == 2);
  CHECK(names(line(72, 300, "1") + line(72, 281.6, "2") + line(72, 263.2, "3")) == (PanelNames{"1", "2", "3"}));
  // Paragraphs of one line each, spaced closer than the limit, before one of two lines: only
  // the smallest step joins.
  CHECK(names(line(72, 300, "Alone") + line(72, 275, "Again") + line(72, 250, "First") + line(72, 231.6, "second")) ==
        (PanelNames{"Alone", "Again", "First\nsecond"}));
  // Uneven steps: the line out of step starts a layer of its own.
  CHECK(names(line(72, 300, "First") + line(72, 281.6, "second") + line(72, 262.6, "third")) ==
        (PanelNames{"First\nsecond", "third"}));
  // A line of spaces, which a word processor writes for an empty paragraph, is no layer.
  CHECK(names(line(72, 300, "First") + line(72, 281.6, "  ") + line(72, 263.2, "third")) ==
        (PanelNames{"First", "third"}));
  // Something painted between two lines keeps its place between them.
  CHECK(names(line(72, 300, "First") + "72 290 100 1 re f " + line(72, 281.6, "second")).size() == 3);

  // Text written from right to left is drawn in another order than it reads: it stays a layer
  // per run, where the same runs in Latin letters are one line, or one paragraph.
  const auto blocks_of = [](const std::string& text, double x, double y) {
    patchy::pdf::TextRun run;
    run.utf8 = text;
    run.font_size = 10.0;
    run.transform = {10.0, 0.0, 0.0, -10.0, 50.0, 100.0};
    run.width_is_known = true;
    run.intended_width = 10.0;
    run.character_starts = {0.0, 5.0};
    patchy::pdf::TextBlockBuilder builder;
    builder.add(run);
    run.transform.e += x;
    run.transform.f += y;
    builder.add(run);
    return builder.take().size();
  };
  CHECK(blocks_of("ab", 10.0, 0.0) == 1 && blocks_of("ab", 0.0, 12.0) == 1);
  CHECK(blocks_of("\xD7\x90\xD7\x91", 10.0, 0.0) == 2 && blocks_of("\xD7\x90\xD7\x91", 0.0, 12.0) == 2);
}

// Even lines that share their center, or else their right edge, are one layer with that
// alignment, which hangs from the shared point (the issue 859 follow-up).
void pdf_vector_import_joins_centered_and_right_aligned_lines() {
  const auto names = [](const std::string& content) { return panel_names(read_text_page(content)); };
  // Every character is half an em wide: 8 at 16 pt.
  const auto line = [](double x, double y, const std::string& text, const char* font = "F1", double size = 16) {
    return text_show(font, size, x, y, text);
  };
  const auto centered = [&line](double y, const std::string& text, double size = 16) {
    return line(300.0 - static_cast<double>(text.size()) * size / 4.0, y, text, "F1", size);
  };
  const auto right = [&line](double y, const std::string& text) {
    return line(500.0 - static_cast<double>(text.size()) * 8.0, y, text);
  };
  struct Aligned {
    std::string text;
    int justification;
    double anchor;
  };
  const auto check_layer = [](const patchy::pdf::VectorReadResult& result, const Aligned& expected) {
    CHECK(result.document.layers().size() == 1);
    if (result.document.layers().size() != 1) {
      return;
    }
    const auto& layer = result.document.layers()[0];
    const auto& metadata = layer.metadata();
    CHECK(metadata.at(patchy::kLayerMetadataText) == expected.text);
    CHECK(metadata.at(patchy::kLayerMetadataTextFlow) == "point");
    CHECK(metadata.at(patchy::kLayerMetadataTextLayoutMode) == patchy::kTextLayoutModePhotoshop);
    const auto matrix = listed_numbers(metadata.at(patchy::kLayerMetadataPdfTextXfrm));
    CHECK(matrix.size() == 6);
    if (matrix.size() == 6) {
      CHECK(std::abs(matrix[4] - expected.anchor) < 1e-6);
      CHECK(std::abs(matrix[5] - 100.0) < 1e-6);  // 300 pt up a page of 400
    }
    for (const auto& paragraph : patchy::psd::text_paragraph_runs_from_layer(layer)) {
      CHECK(paragraph.justification == expected.justification);
    }
    for (const auto& run : patchy::psd::text_style_runs_from_layer(layer)) {
      CHECK(run.leading.has_value() && std::abs(*run.leading - 18.4) < 1e-6);
    }
    // Each line still counts from its own left edge.
    const auto starts = listed_numbers(metadata.at(patchy::kLayerMetadataPdfTextCharacterStarts));
    CHECK(starts.size() == expected.text.size());
    for (std::size_t index = 0, column = 0; index < std::min(starts.size(), expected.text.size()); ++index) {
      CHECK(std::abs(starts[index] - static_cast<double>(column) * 8.0) < 1e-6);
      column = expected.text[index] == '\n' ? 0 : column + 1;
    }
  };
  check_layer(read_text_page(centered(300, "Centered") + centered(281.6, "on one") + centered(263.2, "middle line")),
              {"Centered\non one\nmiddle line", 2, 300.0});
  check_layer(read_text_page(right(300, "To the right") + right(281.6, "edge") + right(263.2, "of it all")),
              {"To the right\nedge\nof it all", 1, 500.0});
  // The spaces a word processor leaves at the end of a line are no part of it, whether they are
  // in the line's own text or painted after it.
  check_layer(read_text_page(centered(300, "Centered") + line(332, 300, " ") + line(276, 281.6, "on one  ") +
                             centered(263.2, "middle line")),
              {"Centered\non one\nmiddle line", 2, 300.0});

  // Lines with one left edge stay left aligned, also where they share their center too.
  const auto same = read_text_page(line(72, 300, "Equal") + line(72, 281.6, "lines"));
  CHECK(panel_names(same) == PanelNames{"Equal\nlines"});
  if (same.document.layers().size() == 1) {
    for (const auto& paragraph : patchy::psd::text_paragraph_runs_from_layer(same.document.layers()[0])) {
      CHECK(paragraph.justification == 0);
    }
  }
  // Justified text: the indented first line ends where the others do, and stays apart.
  CHECK(names(line(88, 300, "Indented first") + line(72, 281.6, "a full line here") + line(72, 263.2, "and the end")) ==
        (PanelNames{"Indented first", "a full line here\nand the end"}));
  // Another size, uneven steps, and the space between two centered paragraphs.
  CHECK(names(centered(300, "Centered") + centered(281.6, "on one", 14)) == (PanelNames{"Centered", "on one"}));
  CHECK(names(centered(300, "Centered") + centered(281.6, "on one") + centered(262.2, "middle line")) ==
        (PanelNames{"Centered\non one", "middle line"}));
  CHECK(names(centered(300, "Centered") + centered(281.6, "on one") + centered(255, "Another") +
              centered(236.6, "paragraph")) == (PanelNames{"Centered\non one", "Another\nparagraph"}));
  // A twentieth of an em off the center is no center.
  CHECK(names(centered(300, "Centered") + line(276.8, 281.6, "on one")) == (PanelNames{"Centered", "on one"}));
}

// A page of text lists its layers from the top of the page down, as far as nothing that
// overlaps changes places. A drawing keeps the order it was painted in.
void pdf_vector_import_lists_text_from_the_top_of_the_page() {
  const auto names = [](const std::string& content) { return panel_names(read_text_page(content)); };
  const std::string title = text_show("F2", 20, 72, 350, "The heading");
  const std::string left = text_show("F1", 12, 72, 300, "left side");
  const std::string right = text_show("F1", 12, 300, 300.4, "right side");
  const std::string body = text_show("F1", 12, 72, 200, "the body of the page");
  const std::string footer = text_show("F3", 10, 400, 40, "Page 1");
  // The footer painted first, as a word processor does; one row reads from left to right.
  CHECK(names(footer + title + right + left + body) ==
        (PanelNames{"The heading", "left side", "right side", "the body of the page", "Page 1"}));
  // A page painted from the bottom up is in order as it is.
  CHECK(names(footer + body + title) == (PanelNames{"The heading", "the body of the page", "Page 1"}));
  // A background stays below, and a rule drawn over its heading goes along above it.
  CHECK(names("0.9 g 0 0 600 400 re f 0 g " + title + "72 349 110 1 re f " + body + footer) ==
        (PanelNames{"Shape 2", "The heading", "the body of the page", "Page 1", "Shape 1"}));
  // A picture between paragraphs is passed; one that covers the heading is not.
  CHECK(names(title + "300 220 80 60 re f " + body) == (PanelNames{"The heading", "the body of the page", "Shape 1"}));
  CHECK(names(title + "60 340 80 60 re f " + body) == (PanelNames{"Shape 1", "The heading", "the body of the page"}));
  // Two colors over each other keep their order: the lower line here is painted first.
  const std::string low = "1 0 0 rg " + text_show("F1", 30, 72, 195, "RED WORDS");
  const std::string high = "0 0 1 rg " + text_show("F1", 30, 72, 205, "BLUE WORDS");
  CHECK(names(high + low) == (PanelNames{"RED WORDS", "BLUE WORDS"}));
  CHECK(names(high + low + "0 g " + title) == (PanelNames{"The heading", "RED WORDS", "BLUE WORDS"}));
  // Characters set one by one down the page (vertical writing) keep their reading order beside
  // another such column.
  std::string columns;
  for (const auto* column : {"ABC", "DEF"}) {
    for (int row = 0; row < 3; ++row) {
      columns += text_show("F1", 12, column[0] == 'A' ? 300 : 280, 200 - row * 30, std::string(1, column[row]));
    }
  }
  CHECK(names(columns + title) == (PanelNames{"The heading", "A", "B", "C", "D", "E", "F"}));
  // Artwork: a few words among many shapes.
  std::string drawing = title;
  for (int index = 0; index < 20; ++index) {
    drawing += std::to_string(20 + index * 25) + " 100 20 20 re f ";
  }
  drawing += body;
  const auto drawn = names(drawing);
  CHECK(drawn.size() == 22);
  CHECK(!drawn.empty() && drawn.front() == "the body of the page" && drawn.back() == "The heading");
}

// Issue 859's own file, a LibreOffice Writer document of three pages.
void pdf_local_writer_document_reads_as_paragraphs_if_available() {
  const auto path = patchy::test::local_format_fixture_path("pdf", "issue-859-scramble-doc.pdf");
  patchy::test::skip_unless_exists(path);
  std::ifstream stream(path, std::ios::binary);
  CHECK(stream.good());
  const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  // Lines per text layer, from the top of the page down; every page ends in its footer.
  const std::array<std::vector<int>, 3> expected{{{1, 1, 1, 1, 1, 2, 1, 3, 2, 4, 1, 5, 2, 1},
                                                  {2, 1, 1, 4, 3, 3, 1, 1, 2, 5, 2, 1, 1},
                                                  {2, 3, 3, 5, 2, 4, 1, 1, 1, 1, 1}}};
  for (int page = 0; page < 3; ++page) {
    patchy::pdf::VectorReadOptions options;
    options.page = page;
    options.pixels_per_point = 2.0;
    const auto result = patchy::pdf::read_page_as_vectors(bytes, options);
    std::vector<int> lines;
    double previous = 0.0;
    const auto& layers = result.document.layers();
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
      CHECK(layer->vector_mask() == nullptr);
      const auto& text = layer->metadata().at(patchy::kLayerMetadataText);
      lines.push_back(1 + static_cast<int>(std::count(text.begin(), text.end(), '\n')));
      const auto matrix = listed_numbers(layer->metadata().at(patchy::kLayerMetadataPdfTextXfrm));
      CHECK(matrix.size() == 6 && matrix[5] > previous);
      previous = matrix[5];
    }
    CHECK(lines == expected[static_cast<std::size_t>(page)]);
    CHECK(!layers.empty());
    if (!layers.empty()) {
      CHECK(layers.front().metadata().at(patchy::kLayerMetadataText) == "Page | " + std::to_string(page + 1) + " ");
    }
    if (page == 0 && layers.size() == 14) {
      const auto& heading = layers[10];
      CHECK(heading.metadata().at(patchy::kLayerMetadataText).ends_with("(2007\xE2\x80\x93" "2027)"));
      const auto runs = patchy::psd::text_style_runs_from_layer(heading);
      CHECK(runs.size() == 2 && runs[0].bold && !runs[1].bold && std::abs(runs[1].size - 12.0) < 1e-6);
      const auto body = patchy::psd::text_style_runs_from_layer(layers[8]);
      CHECK(!body.empty() && body[0].leading.has_value() && std::abs(*body[0].leading - 18.4) < 1e-3);
    }
  }
}

// A page exported by Word: two centered paragraphs, a right aligned one, a left aligned one and
// a justified one with an indented first line.
void pdf_local_word_paragraphs_keep_their_alignment_if_available() {
  const auto path = patchy::test::local_format_fixture_path("pdf", "issue-859-centered-paragraphs.pdf");
  patchy::test::skip_unless_exists(path);
  std::ifstream stream(path, std::ios::binary);
  CHECK(stream.good());
  const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  patchy::pdf::VectorReadOptions options;
  options.pixels_per_point = 2.0;
  const auto result = patchy::pdf::read_page_as_vectors(bytes, options);
  // Each text layer from the top of the page down: its lines and its justification.
  std::vector<std::pair<int, int>> found;
  std::vector<double> anchors;
  const auto& layers = result.document.layers();
  for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
    const auto& text = layer->metadata().at(patchy::kLayerMetadataText);
    const auto paragraphs = patchy::psd::text_paragraph_runs_from_layer(*layer);
    const int justification = paragraphs.empty() ? 0 : paragraphs.front().justification;
    found.emplace_back(1 + static_cast<int>(std::count(text.begin(), text.end(), '\n')), justification);
    const auto matrix = listed_numbers(layer->metadata().at(patchy::kLayerMetadataPdfTextXfrm));
    CHECK(matrix.size() == 6);
    anchors.push_back(matrix.size() == 6 ? matrix[4] : 0.0);
    std::cout << "[INFO] lines " << found.back().first << " justification " << justification << " anchor "
              << anchors.back() << " \"" << text.substr(0, 40) << "\"\n";
  }
  CHECK(found.size() == 6);
  if (found.size() != 6) {
    return;
  }
  CHECK(found[0] == std::make_pair(4, 2));
  CHECK(found[1].first >= 2 && found[1].second == 2);
  CHECK(found[2] == std::make_pair(4, 1));
  CHECK(found[3].first >= 2 && found[3].second == 0);
  CHECK(found[4] == std::make_pair(1, 0));
  CHECK(found[5].first >= 2 && found[5].second == 0);
  // One column: both centers in its middle, the right edge as far from it as the left one.
  CHECK(std::abs(anchors[0] - anchors[1]) < 1.0);
  CHECK(std::abs((anchors[2] + anchors[3]) / 2.0 - anchors[0]) < 1.0);
}

// Issue 778's follow-up: a form XObject with a transparency group is one object. The blend
// mode and alpha set before its Do belong to the group as a whole, and its content starts
// from Normal and full opacity, whatever the page set. A form without a group is plain
// content and keeps carrying the page's state.
void pdf_interpreter_announces_transparency_groups() {
  using Events = std::vector<std::string>;
  const std::string states =
      "/ExtGState<</GM<</BM/Multiply/ca 0.5/CA 0.5>>/GN<</BM/Normal/ca 1/CA 1>>/GS<</BM/Screen>>>>";
  const auto form = [](const std::string& extra, const std::string& content) {
    return "<</Type/XObject/Subtype/Form/BBox[0 0 200 100]" + extra + "/Length " + std::to_string(content.size()) +
           ">>\nstream\n" + content + "\nendstream";
  };
  const std::string group = "/Group<</S/Transparency/I false/K false>>";

  // Illustrator's form: the group's mode before Do, Normal as the form's first operator.
  const auto illustrator = interpret(
      "q /GM gs /Fm0 Do Q\n0 0 5 5 re f\n", form(group, "/GN gs 1 0 0 rg 0 0 20 20 re f"),
      "/Resources<</XObject<</Fm0 5 0 R>>" + states + ">>");
  CHECK(illustrator.events == (Events{"group+", "path", "group-", "path"}));
  CHECK(illustrator.groups.size() == 1);
  if (illustrator.groups.size() == 1 && illustrator.paths.size() == 2) {
    CHECK(illustrator.groups[0].blend == patchy::BlendMode::Multiply);
    CHECK(std::abs(illustrator.groups[0].alpha - 0.5) < 1e-9);
    CHECK(illustrator.paths[0].blend == patchy::BlendMode::Normal);
    CHECK(std::abs(illustrator.paths[0].fill.alpha - 1.0) < 1e-9);
    // Q put the page's own state back.
    CHECK(illustrator.paths[1].blend == patchy::BlendMode::Normal);
  }

  // A form that sets nothing itself still starts from Normal and full opacity, strokes
  // included, and an object's own mode inside the group stays that object's.
  const auto plain = interpret(
      "/GM gs /Fm0 Do\n0 0 5 5 re f\n", form(group, "0 0 20 20 re B /GS gs 30 0 20 20 re f"),
      "/Resources<</XObject<</Fm0 5 0 R>>" + states + ">>");
  CHECK(plain.events == (Events{"group+", "path", "path", "group-", "path"}));
  if (plain.paths.size() == 3) {
    CHECK(plain.paths[0].blend == patchy::BlendMode::Normal);
    CHECK(std::abs(plain.paths[0].fill.alpha - 1.0) < 1e-9);
    CHECK(std::abs(plain.paths[0].stroke.alpha - 1.0) < 1e-9);
    CHECK(plain.paths[1].blend == patchy::BlendMode::Screen);
    // After the form the page is back under its own state: this one is drawn Multiply.
    CHECK(plain.paths[2].blend == patchy::BlendMode::Multiply);
    CHECK(std::abs(plain.paths[2].fill.alpha - 0.5) < 1e-9);
  }

  // No /Group: nothing is announced and the page's mode reaches the form's objects.
  const auto no_group = interpret("/GM gs /Fm0 Do\n", form("", "0 0 20 20 re f"),
                                  "/Resources<</XObject<</Fm0 5 0 R>>" + states + ">>");
  CHECK(no_group.events == Events{"path"});
  if (no_group.paths.size() == 1) {
    CHECK(no_group.paths[0].blend == patchy::BlendMode::Multiply);
    CHECK(std::abs(no_group.paths[0].fill.alpha - 0.5) < 1e-9);
  }

  // A group drawn Normal at full opacity is plain content too.
  const auto normal = interpret("/GN gs /Fm0 Do\n", form(group, "0 0 20 20 re f"),
                                "/Resources<</XObject<</Fm0 5 0 R>>" + states + ">>");
  CHECK(normal.events == Events{"path"});

  // Groups nest, and a line of text never runs across a group's edge: the letter before
  // the form is emitted before the group opens, the form's letter inside it.
  const auto nested = interpret(
      "BT /F1 10 Tf 20 80 Td (A)Tj ET /GM gs /Fm0 Do BT /F1 10 Tf 32 80 Td (A)Tj ET\n",
      form(group, "BT /F1 10 Tf 26 80 Td (B)Tj ET /GS gs /Fm1 Do") + "\f" + form(group, "0 0 20 20 re f") + "\f" +
          kJoinFont,
      "/Resources<</XObject<</Fm0 5 0 R/Fm1 6 0 R>>/Font<</F1 7 0 R>>" + states + ">>");
  CHECK(nested.events == (Events{"text:A", "group+", "text:B", "group+", "path", "group-", "group-", "text:A"}));
  if (nested.groups.size() == 2) {
    CHECK(nested.groups[0].blend == patchy::BlendMode::Multiply);
    CHECK(nested.groups[1].blend == patchy::BlendMode::Screen);
    CHECK(std::abs(nested.groups[1].alpha - 1.0) < 1e-9);
  }
}

void pdf_interpreter_recurses_into_form_xobjects() {
  const auto sink = interpret(
      "q 1 0 0 1 100 0 cm /Fm0 Do Q\n0 0 5 5 re f\n",
      "<</Type/XObject/Subtype/Form/BBox[0 0 50 50]/Matrix[1 0 0 1 0 0]/Length 24>>\n"
      "stream\n1 0 0 rg 0 0 20 20 re f\nendstream",
      "/Resources<</XObject<</Fm0 5 0 R>>>>");

  CHECK(sink.paths.size() == 2);
  if (sink.paths.size() != 2) {
    return;
  }
  // The form's rectangle is drawn through the outer cm, so it sits 100 to the right.
  const auto inner = sink.paths[0].path.bounds();
  CHECK(inner.has_value());
  if (inner.has_value()) {
    CHECK(std::abs(inner->left - 100.0) < 1e-9);
    CHECK(std::abs(inner->right - 120.0) < 1e-9);
  }
  // The form's BBox clips its contents.
  CHECK(!sink.paths[0].clip.subpaths.empty());
  // State is restored afterwards: the outer fill is black and unclipped.
  CHECK(sink.paths[1].fill.color.red == 0);
  CHECK(sink.paths[1].clip.subpaths.empty());
}

void pdf_interpreter_reads_images_and_ext_gstate() {
  // A 2x2 RGB image placed by a cm that maps the unit square, plus alpha and a
  // blend mode from the graphics state.
  // Built from an initializer list, not a literal: a string literal would stop dead
  // at the first embedded NUL and the image would silently be one byte long.
  const std::string samples({'\xFF', '\x00', '\x00', '\x00', '\xFF', '\x00', '\x00', '\x00', '\xFF', '\xFF',
                             '\xFF', '\xFF'});
  const auto sink = interpret(
      "q /GS0 gs 40 0 0 20 10 30 cm /Im0 Do Q\n",
      "<</Type/XObject/Subtype/Image/Width 2/Height 2/ColorSpace/DeviceRGB"
      "/BitsPerComponent 8/Length 12>>\nstream\n" + samples + "\nendstream",
      "/Resources<</XObject<</Im0 5 0 R>>/ExtGState<</GS0<</ca 0.5/BM/Multiply>>>>>>");

  CHECK(sink.images.size() == 1);
  if (sink.images.empty()) {
    return;
  }
  const auto& image = sink.images[0];
  CHECK(image.width == 2 && image.height == 2);
  CHECK(image.codec == patchy::pdf::FilterKind::None);
  CHECK(image.rgba.size() == 16);
  // Row 0 is red then green; samples are read top-down as PDF stores them.
  CHECK(image.rgba[0] == 255 && image.rgba[1] == 0 && image.rgba[2] == 0 && image.rgba[3] == 255);
  CHECK(image.rgba[4] == 0 && image.rgba[5] == 255);
  // The CTM maps the unit square onto the placement, so it carries the size.
  CHECK(std::abs(image.transform.a - 40.0) < 1e-9);
  CHECK(std::abs(std::abs(image.transform.d) - 20.0) < 1e-9);
  // ExtGState reached the placement.
  CHECK(std::abs(image.alpha - 0.5) < 1e-9);
  CHECK(image.blend == patchy::BlendMode::Multiply);
}

void pdf_interpreter_survives_damaged_content() {
  // Operators with missing operands, an unknown operator, unbalanced Q, a huge
  // operand count, and an unterminated string. None may hang, throw, or lose the
  // operators that follow.
  const auto sink = interpret(
      "Q Q Q\n"
      "re f\n"
      "1 2 3 4 5 6 7 8 9 bogusoperator\n"
      "0 0 1 rg 10 10 20 20 re f\n"
      "BT /Missing 12 Tf (text) Tj ET\n");
  // The one well-formed fill still arrives.
  bool found_blue = false;
  for (const auto& path : sink.paths) {
    if (path.fill.color.blue == 255) {
      found_blue = true;
    }
  }
  CHECK(found_blue);
}

void pdf_local_brochure_interprets_to_shapes_and_text_if_available() {
  const auto path = patchy::test::local_format_fixture_path("pdf", "HoloVCS_C2_A4_Brochure.pdf");
  patchy::test::skip_unless_exists(path);
  std::ifstream stream(path, std::ios::binary);
  CHECK(stream.good());
  const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                                        std::istreambuf_iterator<char>());
  auto file = patchy::pdf::File::open(bytes, nullptr);
  CHECK(file.has_value());
  if (!file.has_value() || file->pages().empty()) {
    return;
  }

  RecordingSink sink;
  patchy::pdf::execute_page(*file, file->pages().front(), 1.0, sink);

  // The page is 525 rectangles, 44 text runs, a few strokes, and 2 images.
  CHECK(sink.paths.size() > 400);
  CHECK(sink.texts.size() >= 40);
  CHECK(sink.images.size() == 2);

  // Real authored strings come back as text, which is the whole point.
  const auto joined = sink.all_text();
  CHECK(joined.find("HoloVCS") != std::string::npos);
  CHECK(joined.find("OPEN SOURCE / LIVE DEMO") != std::string::npos);
  CHECK(joined.find("CLASSIC GAMES. REAL DEPTH.") != std::string::npos);

  // Every run carries a resolvable family with the subset tag stripped, a real
  // size, and a position inside the A4 page.
  for (const auto& run : sink.texts) {
    CHECK(!run.family.empty());
    CHECK(run.family.find('+') == std::string::npos);
    CHECK(run.font_size > 0.0 && run.font_size < 200.0);
    CHECK(run.transform.e >= -50.0 && run.transform.e <= 650.0);
    CHECK(run.transform.f >= -50.0 && run.transform.f <= 900.0);
  }

  // The images decode: one is a JPEG handed on still encoded, and the ones we
  // expand carry the SMask alpha the file supplies.
  for (const auto& image : sink.images) {
    CHECK(image.width > 0 && image.height > 0);
    CHECK(!image.rgba.empty() || !image.encoded.empty());
  }

  // Fills are real colours, not all black.
  bool saw_non_black = false;
  for (const auto& painted : sink.paths) {
    if (painted.has_fill && (painted.fill.color.red != 0 || painted.fill.color.green != 0 ||
                             painted.fill.color.blue != 0)) {
      saw_non_black = true;
      break;
    }
  }
  CHECK(saw_non_black);
}

patchy::pdf::VectorReadResult read_vectors(const std::vector<std::uint8_t>& bytes, int page = 0,
                                           double pixels_per_point = 1.0) {
  patchy::pdf::VectorReadOptions options;
  options.page = page;
  options.pixels_per_point = pixels_per_point;
  return patchy::pdf::read_page_as_vectors(bytes, options);
}

// The Import PDF dialog's Grayscale mode and white paper on the editable reader: every
// painted colour (fill, stroke, text, image samples) is the shared 30/59/11 gray, and the
// paper is an opaque white Background under everything.
void pdf_vector_import_grayscale_and_white_background() {
  const std::string content =
      "1 0 0 rg 10 20 30 40 re f\n"
      "0 0 1 RG 3 w 5 5 m 60 70 l S\n"
      "BT /F1 12 Tf 1 0 0 1 20 60 Tm 1 0 0 rg (Gray) Tj ET\n"
      "q 20 0 0 10 100 50 cm /Im1 Do Q\n";
  const std::string samples = std::string("\xFF\x00\x00\x00\xFF\x00", 6);  // red, green
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R"
      "/Resources<</Font<</F1 5 0 R>>/XObject<</Im1 6 0 R>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      "<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>",
      "<</Type/XObject/Subtype/Image/Width 2/Height 1/ColorSpace/DeviceRGB/BitsPerComponent 8/Length 6>>\nstream\n" +
          samples + "\nendstream",
  });
  patchy::pdf::VectorReadOptions options;
  options.grayscale = true;
  options.white_background = true;
  const auto result = patchy::pdf::read_page_as_vectors(bytes, options);
  const auto& layers = result.document.layers();
  CHECK(layers.size() == 5);
  if (layers.size() != 5) {
    return;
  }
  const auto& paper = layers[0];
  CHECK(paper.name() == "Background");
  CHECK(paper.pixels().width() == 200 && paper.pixels().height() == 100);
  CHECK(paper.pixels().format().channels == 3);
  const auto* corner = paper.pixels().pixel(199, 99);
  CHECK(corner[0] == 255 && corner[1] == 255 && corner[2] == 255);

  const auto red_gray = patchy::gray_from_rgb(255, 0, 0);
  const auto blue_gray = patchy::gray_from_rgb(0, 0, 255);
  CHECK(layers[1].vector_shape() != nullptr);
  if (layers[1].vector_shape() != nullptr) {
    const auto color = layers[1].vector_shape()->fill.color;
    CHECK(color.red == red_gray && color.green == red_gray && color.blue == red_gray);
  }
  CHECK(layers[2].vector_shape() != nullptr);
  if (layers[2].vector_shape() != nullptr) {
    const auto color = layers[2].vector_shape()->stroke.content.color;
    CHECK(color.red == blue_gray && color.green == blue_gray && color.blue == blue_gray);
  }
  CHECK(patchy::layer_is_text(layers[3]));
  CHECK(layers[3].metadata().at(patchy::kLayerMetadataTextColor) == "#4c4c4c");
  CHECK(red_gray == 0x4c);
  // The image is a smart object whose embedded source is the grayed samples as PNG.
  CHECK(patchy::layer_is_smart_object(layers[4]));
  const auto placement = patchy::smart_object_placement_from_layer(layers[4]);
  CHECK(placement.has_value());
  if (placement.has_value()) {
    const auto* source = result.document.metadata().smart_objects.find(placement->uuid);
    CHECK(source != nullptr);
    if (source != nullptr) {
      CHECK(source->filetype == "png ");
    }
  }

  // Off by default: the same page keeps its colours and has no paper.
  const auto plain = read_vectors(bytes);
  CHECK(plain.document.layers().size() == 4);
  if (!plain.document.layers().empty() && plain.document.layers()[0].vector_shape() != nullptr) {
    CHECK(plain.document.layers()[0].vector_shape()->fill.color.red == 255);
    CHECK(plain.document.layers()[0].vector_shape()->fill.color.green == 0);
  }
}

void pdf_vector_import_builds_shape_layers() {
  const std::string content =
      "1 0 0 rg 10 20 30 40 re f\n"
      "0 0 1 RG 3 w 5 5 m 60 70 l S\n";
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
  });

  const auto result = read_vectors(bytes);
  CHECK(result.shape_layers == 2);
  CHECK(result.text_layers == 0);
  CHECK(result.document.width() == 200);
  CHECK(result.document.height() == 100);
  CHECK(result.document.layers().size() == 2);
  if (result.document.layers().size() != 2) {
    return;
  }

  // Both are real vector shape layers, not baked pixels.
  const auto& filled = result.document.layers()[0];
  CHECK(patchy::layer_is_vector_shape(filled));
  CHECK(filled.vector_shape() != nullptr);
  if (filled.vector_shape() != nullptr) {
    CHECK(filled.vector_shape()->fill.kind == patchy::VectorFillKind::Solid);
    CHECK(filled.vector_shape()->fill.color.red == 255);
    CHECK(!filled.vector_shape()->stroke.enabled);
  }
  // The raster cache is baked so the layer composites without a re-render.
  CHECK(!filled.pixels().empty());

  const auto& stroked = result.document.layers()[1];
  CHECK(stroked.vector_shape() != nullptr);
  if (stroked.vector_shape() != nullptr) {
    CHECK(stroked.vector_shape()->stroke.enabled);
    CHECK(std::abs(stroked.vector_shape()->stroke.width - 3.0) < 1e-9);
    CHECK(stroked.vector_shape()->stroke.content.color.blue == 255);
    CHECK(stroked.vector_shape()->stroke.alignment == patchy::VectorStrokeAlignment::Center);
  }

  // The page's resolution rides on the document, so it prints at its authored size.
  CHECK(std::abs(result.document.print_settings().horizontal_ppi - 72.0) < 1e-9);

  // Doubling the scale doubles the canvas and the resolution together.
  const auto scaled = read_vectors(bytes, 0, 2.0);
  CHECK(scaled.document.width() == 400);
  CHECK(std::abs(scaled.document.print_settings().horizontal_ppi - 144.0) < 1e-9);
}

void pdf_vector_import_applies_nonzero_holes() {
  // A square with a reverse-wound square inside it: nonzero makes the inner one a
  // hole, and core expresses that as a Subtract shape group.
  const std::string content =
      "0 g 0 0 100 100 re 20 80 m 80 80 l 80 20 l 20 20 l h f\n";
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
  });
  const auto result = read_vectors(bytes);
  CHECK(result.document.layers().size() == 1);
  if (result.document.layers().empty()) {
    return;
  }
  const auto* shape = result.document.layers()[0].vector_shape();
  CHECK(shape != nullptr);
  if (shape == nullptr) {
    return;
  }
  CHECK(shape->path.subpaths.size() == 2);
  if (shape->path.subpaths.size() == 2) {
    // Separate groups, and the contained one subtracts.
    CHECK(shape->path.subpaths[0].shape_group != shape->path.subpaths[1].shape_group);
    CHECK(shape->path.subpaths[1].op == patchy::PathCombineOp::Subtract);
  }

  // The same geometry with f* keeps one group, which is core's even-odd rule.
  const std::string even_odd_content =
      "0 g 0 0 100 100 re 20 80 m 80 80 l 80 20 l 20 20 l h f*\n";
  const auto even_odd = read_vectors(build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R>>",
      "<</Length " + std::to_string(even_odd_content.size()) + ">>\nstream\n" + even_odd_content + "\nendstream",
  }));
  const auto* even_odd_shape = even_odd.document.layers()[0].vector_shape();
  CHECK(even_odd_shape != nullptr);
  if (even_odd_shape != nullptr && even_odd_shape->path.subpaths.size() == 2) {
    CHECK(even_odd_shape->path.subpaths[0].shape_group == even_odd_shape->path.subpaths[1].shape_group);
  }
}

// Issue 778: Illustrator outlines type with some counters written BEFORE the outline
// around them, and leaves subpaths unclosed where the last segment returns to the start.
// Such a glyph used to import as a page-sized layer (a shape that starts with a Subtract
// group covers the canvas), hiding everything under it.
void pdf_vector_import_fills_outlines_written_counter_first() {
  const auto read = [](const std::string& content) {
    return read_vectors(build_pdf({
        "<</Type/Catalog/Pages 2 0 R>>",
        "<</Type/Pages/Kids[3 0 R]/Count 1>>",
        "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]/Contents 4 0 R>>",
        "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
    }));
  };
  const auto alpha_at = [](const patchy::Layer& layer, std::int32_t x, std::int32_t y) -> int {
    const auto bounds = layer.bounds();
    if (x < bounds.x || y < bounds.y || x >= bounds.x + bounds.width || y >= bounds.y + bounds.height) {
      return 0;
    }
    return layer.pixels().pixel(x - bounds.x, y - bounds.y)[3];
  };

  // An "o" the way Illustrator writes it: the counter (clockwise), ending on its start
  // point with no h, then the outline, a white letter on a black box.
  const auto result = read(
      "0 g 0 0 200 200 re f\n"
      "1 g 40 160 m 160 160 l 160 40 l 40 40 l 40 160 l 20 20 m 180 20 l 180 180 l 20 180 l 20 20 l h f\n");
  CHECK(result.shape_layers == 2);
  if (result.document.layers().size() != 2) {
    return;
  }
  const auto& letter = std::as_const(result.document).layers()[1];
  const auto* shape = letter.vector_shape();
  CHECK(shape != nullptr);
  if (shape == nullptr) {
    return;
  }
  CHECK(shape->path.subpaths.size() == 2);
  if (shape->path.subpaths.size() == 2) {
    // The outline leads and the counter cuts it.
    CHECK(shape->path.subpaths[0].op == patchy::PathCombineOp::Add);
    CHECK(std::abs(shape->path.subpaths[0].anchors[0].anchor_x - 20.0) < 1e-9);
    CHECK(shape->path.subpaths[1].op == patchy::PathCombineOp::Subtract);
  }
  // The layer is the letter, not the page...
  CHECK(letter.bounds().x == 20 && letter.bounds().y == 20);
  CHECK(letter.bounds().width == 160 && letter.bounds().height == 160);
  // ...so the box shows around it and through its counter.
  CHECK(alpha_at(letter, 30, 100) == 255);
  CHECK(alpha_at(letter, 100, 100) == 0);
  CHECK(alpha_at(letter, 10, 10) == 0);

  // A registered mark: ring, hole, the R inside the hole and the R's counter, innermost
  // first. The R is filled again; it is not a second hole.
  const auto mark = read(
      "0 g 80 120 m 120 120 l 120 80 l 80 80 l h 60 60 80 80 re 40 160 m 160 160 l 160 40 l 40 40 l h "
      "20 20 160 160 re f\n");
  CHECK(mark.shape_layers == 1);
  if (mark.document.layers().size() == 1) {
    const auto& layer = std::as_const(mark.document).layers()[0];
    CHECK(alpha_at(layer, 30, 100) == 255);
    CHECK(alpha_at(layer, 50, 100) == 0);
    CHECK(alpha_at(layer, 70, 100) == 255);
    CHECK(alpha_at(layer, 100, 100) == 0);
  }
}

// The same in layers: a group of one object gives that layer the group's mode and its
// opacity times the layer's own; a group of several becomes a folder with the mode and
// opacity around layers that keep theirs.
void pdf_vector_import_puts_group_blend_modes_on_layers_and_folders() {
  const auto form = [](bool group, const std::string& content) {
    return std::string("<</Type/XObject/Subtype/Form/BBox[0 0 200 100]") +
           (group ? "/Group<</S/Transparency>>" : "") + "/Length " + std::to_string(content.size()) +
           ">>\nstream\n" + content + "\nendstream";
  };
  const std::string content =
      "/GM gs /FmA Do\n"   // Multiply over one shape
      "/GO gs /FmB Do\n"   // Overlay at 60% over two shapes
      "/GM gs /FmC Do\n"   // Multiply over one shape that is Screen itself
      "/GM gs /FmD Do\n"   // no group: two shapes, each Multiply
      "/GH gs /FmE Do\n"   // 50% over one shape that is 50% itself
      "/GN gs 0 0 5 5 re f\n";
  const auto result = read_vectors(build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<<"
      "/XObject<</FmA 5 0 R/FmB 6 0 R/FmC 7 0 R/FmD 8 0 R/FmE 9 0 R>>"
      "/ExtGState<</GM<</BM/Multiply/ca 1>>/GO<</BM/Overlay/ca 0.6>>/GS<</BM/Screen>>/GH<</BM/Normal/ca 0.5>>"
      "/GN<</BM/Normal/ca 1/CA 1>>>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      form(true, "/GN gs 1 0 0 rg 0 0 20 20 re f"),
      form(true, "/GN gs 0 1 0 rg 30 0 20 20 re f /GH gs 40 10 20 20 re f"),
      form(true, "/GS gs 0 0 1 rg 60 0 20 20 re f"),
      form(false, "90 0 20 20 re f 100 10 20 20 re f"),
      form(true, "/GH gs 130 0 20 20 re f"),
  }));
  const auto& layers = std::as_const(result.document).layers();
  CHECK(result.shape_layers == 8);
  CHECK(layers.size() == 7);
  if (layers.size() != 7) {
    return;
  }
  const auto is_near = [](float value, double expected) { return std::abs(static_cast<double>(value) - expected) < 1e-6; };

  // A: the one shape IS the group.
  CHECK(patchy::layer_is_vector_shape(layers[0]));
  CHECK(layers[0].blend_mode() == patchy::BlendMode::Multiply);
  CHECK(is_near(layers[0].opacity(), 1.0));

  // B: a folder, Overlay at 60%, over two plain layers that keep their own opacity.
  CHECK(layers[1].kind() == patchy::LayerKind::Group);
  CHECK(layers[1].blend_mode() == patchy::BlendMode::Overlay);
  CHECK(is_near(layers[1].opacity(), 0.6));
  CHECK(layers[1].children().size() == 2);
  if (layers[1].children().size() == 2) {
    const auto& children = layers[1].children();
    // Page order is bottom to top, inside the folder as outside it.
    CHECK(children[0].vector_shape() != nullptr && children[0].vector_shape()->fill.color.green == 255);
    CHECK(children[0].blend_mode() == patchy::BlendMode::Normal && is_near(children[0].opacity(), 1.0));
    CHECK(children[1].blend_mode() == patchy::BlendMode::Normal && is_near(children[1].opacity(), 0.5));
    CHECK(patchy::layer_is_vector_shape(children[0]) && !children[0].pixels().empty());
  }

  // C: both modes are kept, the object's on the layer and the group's on a folder.
  CHECK(layers[2].kind() == patchy::LayerKind::Group);
  CHECK(layers[2].blend_mode() == patchy::BlendMode::Multiply);
  CHECK(layers[2].children().size() == 1);
  if (layers[2].children().size() == 1) {
    CHECK(layers[2].children()[0].blend_mode() == patchy::BlendMode::Screen);
  }

  // D: a form without a group is plain content.
  CHECK(patchy::layer_is_vector_shape(layers[3]) && layers[3].blend_mode() == patchy::BlendMode::Multiply);
  CHECK(patchy::layer_is_vector_shape(layers[4]) && layers[4].blend_mode() == patchy::BlendMode::Multiply);

  // E: opacities multiply.
  CHECK(patchy::layer_is_vector_shape(layers[5]));
  CHECK(layers[5].blend_mode() == patchy::BlendMode::Normal);
  CHECK(is_near(layers[5].opacity(), 0.25));

  // The page after the groups is untouched.
  CHECK(layers[6].blend_mode() == patchy::BlendMode::Normal && is_near(layers[6].opacity(), 1.0));
}

// What the Illustrator battery found in the editable import (issue 778), each in a made-up
// file of the same shape.

// A dash pattern is lengths, like the stroke width, so it scales with the page: the layer
// stores dashes as multiples of the width, and those must not depend on the import
// resolution. At 144 ppi the dashes used to come out half as long.
void pdf_vector_import_scales_dashes_with_the_page() {
  const std::string content = "0 0 1 RG 4 w [10 5] 3 d 10 50 m 190 50 l S\n";
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
  });
  for (const double scale : {1.0, 2.0, 0.5}) {
    const auto result = read_vectors(bytes, 0, scale);
    CHECK(result.document.layers().size() == 1);
    if (result.document.layers().size() != 1) {
      continue;
    }
    const auto* shape = std::as_const(result.document).layers()[0].vector_shape();
    CHECK(shape != nullptr);
    if (shape == nullptr) {
      continue;
    }
    CHECK(std::abs(shape->stroke.width - 4.0 * scale) < 1e-9);
    CHECK(shape->stroke.dashes.size() == 2);
    if (shape->stroke.dashes.size() == 2) {
      CHECK(std::abs(shape->stroke.dashes[0] - 2.5) < 1e-9);   // 10 / 4
      CHECK(std::abs(shape->stroke.dashes[1] - 1.25) < 1e-9);  // 5 / 4
    }
    CHECK(std::abs(shape->stroke.dash_offset - 0.75) < 1e-9);  // 3 / 4
  }
}

// A shading blends its colours as they are written (halfway from red to blue is purple,
// not the bright magenta of a linear-light blend), and a radial shading keeps its radius
// on a page wider than tall.
void pdf_vector_import_gradients_blend_as_written_and_radials_keep_their_size() {
  const std::string content = "q 0 0 200 100 re W n q 40 0 0 40 100 50 cm /Sh0 sh Q Q\n";
  const auto result = read_vectors(build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<</Shading<</Sh0 5 0 R>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      "<</ShadingType 3/ColorSpace/DeviceRGB/Coords[0 0 0 0 0 1]/Domain[0 1]/Extend[true true]/Function 6 0 R>>",
      "<</FunctionType 2/Domain[0 1]/C0[1 0 0]/C1[0 0 1]/N 1>>",
  }));
  CHECK(result.document.layers().size() == 1);
  if (result.document.layers().size() != 1) {
    return;
  }
  const auto& layer = std::as_const(result.document).layers()[0];
  const auto* shape = layer.vector_shape();
  CHECK(shape != nullptr && shape->fill.kind == patchy::VectorFillKind::Gradient);
  if (shape == nullptr) {
    return;
  }
  const auto& gradient = shape->fill.gradient;
  CHECK(gradient.type == patchy::LayerStyleGradientType::Radial);
  CHECK(gradient.interpolation == patchy::GradientInterpolationMethod::Classic);
  CHECK(gradient.smoothness == 0);
  // A radius of 40 on a page 100 high: 80 percent of half the span at the default angle.
  CHECK(std::abs(gradient.scale - 0.8F) < 1e-4F);
  const auto bounds = layer.bounds();
  const auto pixel = [&](std::int32_t x, std::int32_t y) { return layer.pixels().pixel(x - bounds.x, y - bounds.y); };
  // The centre is red, 20 out is halfway (purple), and from 40 out it is blue.
  CHECK(pixel(100, 50)[0] > 240 && pixel(100, 50)[2] < 16);
  CHECK(std::abs(pixel(120, 50)[0] - 128) <= 10 && std::abs(pixel(120, 50)[2] - 128) <= 10);
  CHECK(pixel(120, 50)[1] < 8);
  CHECK(std::abs(pixel(100, 70)[0] - 128) <= 10 && std::abs(pixel(100, 70)[2] - 128) <= 10);
  CHECK(pixel(138, 50)[2] > 225 && pixel(138, 50)[0] < 30);
  CHECK(pixel(145, 50)[0] < 4 && pixel(145, 50)[2] > 251);
  CHECK(pixel(100, 95)[0] < 4 && pixel(100, 95)[2] > 251);
}

// CMYK numbers go through a profile where there is one: the profile an ICCBased space
// embeds, else Patchy's working CMYK space. Without a profile the working space is the ink
// formula, the conversion this reader always had.
void pdf_interpreter_converts_cmyk_through_profiles() {
  std::ifstream stream(PATCHY_SOURCE_DIR "/third_party/icc/basiccolor/ISOcoated_v2_bas.ICC", std::ios::binary);
  CHECK(stream.good());
  const std::vector<std::uint8_t> profile_bytes((std::istreambuf_iterator<char>(stream)),
                                                std::istreambuf_iterator<char>());
  const auto profile = patchy::CmykWorkingSpace::from_icc_profile(
      profile_bytes, patchy::RenderingIntent::RelativeColorimetric, true);
  CHECK(profile != nullptr);
  if (profile == nullptr) {
    return;
  }
  const auto cyan = profile->rgb_from_cmyk(patchy::CmykPercent{100.0, 0.0, 0.0, 0.0});
  // Printed cyan is nowhere near the screen's (0, 255, 255).
  CHECK(cyan.red < 60 && cyan.green > 120 && cyan.green < 215 && cyan.blue > 200);
  const auto same = [](patchy::RgbColor a, patchy::RgbColor b, int slack) {
    return std::abs(a.red - b.red) <= slack && std::abs(a.green - b.green) <= slack &&
           std::abs(a.blue - b.blue) <= slack;
  };

  // The formula while no profile is installed, as before.
  CHECK(!patchy::working_cmyk_space()->has_profile());
  const auto plain = interpret("1 0 0 0 k 0 0 5 5 re f\n");
  CHECK(plain.paths.size() == 1);
  if (plain.paths.size() == 1) {
    CHECK(same(plain.paths[0].fill.color, patchy::RgbColor{0, 255, 255}, 0));
  }

  // An ICCBased space with four components converts through its own profile. (Built
  // here rather than through interpret(), which splits its extra objects at form feeds: a
  // profile is full of them.)
  const std::string profile_object =
      "<</N 4/Length " + std::to_string(profile_bytes.size()) + ">>\nstream\n" +
      std::string(reinterpret_cast<const char*>(profile_bytes.data()), profile_bytes.size()) + "\nendstream";
  const std::string embedded_content = "/CS0 cs 1 0 0 0 sc 0 0 5 5 re f /CS0 CS 0 0 0 1 SC 4 w 0 0 m 9 9 l S\n";
  RecordingSink embedded;
  {
    auto file = patchy::pdf::File::open(
        build_pdf({
            "<</Type/Catalog/Pages 2 0 R>>",
            "<</Type/Pages/Kids[3 0 R]/Count 1>>",
            "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R"
            "/Resources<</ColorSpace<</CS0[/ICCBased 5 0 R]>>>>>>",
            "<</Length " + std::to_string(embedded_content.size()) + ">>\nstream\n" + embedded_content + "\nendstream",
            profile_object,
        }),
        nullptr);
    CHECK(file.has_value());
    if (file.has_value() && !file->pages().empty()) {
      patchy::pdf::execute_page(*file, file->pages().front(), 1.0, embedded);
    }
  }
  CHECK(embedded.paths.size() == 2);
  if (embedded.paths.size() == 2) {
    CHECK(same(embedded.paths[0].fill.color, cyan, 0));
    CHECK(same(embedded.paths[1].stroke.color, profile->rgb_from_cmyk(patchy::CmykPercent{0.0, 0.0, 0.0, 100.0}), 0));
  }
  // Bytes that are no profile leave the space on the working one.
  const auto broken = interpret("/CS0 cs 1 0 0 0 sc 0 0 5 5 re f\n", "<</N 4/Length 9>>\nstream\nnot a icc\nendstream",
                                "/Resources<</ColorSpace<</CS0[/ICCBased 5 0 R]>>>>");
  CHECK(broken.paths.size() == 1);
  if (broken.paths.size() == 1) {
    CHECK(same(broken.paths[0].fill.color, patchy::RgbColor{0, 255, 255}, 0));
  }

  // With a working profile installed, DeviceCMYK paints and image samples use it.
  const auto previous = patchy::working_cmyk_space();
  patchy::set_working_cmyk_space(profile);
  const std::string samples({'\xFF', '\x00', '\x00', '\x00', '\x00', '\x00', '\x00', '\xFF'});
  const auto working = interpret(
      "1 0 0 0 k 0 0 5 5 re f q 40 0 0 20 10 30 cm /Im0 Do Q\n",
      "<</Type/XObject/Subtype/Image/Width 2/Height 1/ColorSpace/DeviceCMYK/BitsPerComponent 8/Length 8>>\nstream\n" +
          samples + "\nendstream",
      "/Resources<</XObject<</Im0 5 0 R>>>>");
  patchy::set_working_cmyk_space(previous);
  CHECK(working.paths.size() == 1 && working.images.size() == 1);
  if (working.paths.size() == 1 && working.images.size() == 1) {
    CHECK(same(working.paths[0].fill.color, cyan, 0));
    const auto& rgba = working.images[0].rgba;
    CHECK(rgba.size() == 8);
    if (rgba.size() == 8) {
      // The row converter and the single-colour one agree to rounding.
      CHECK(same(patchy::RgbColor{rgba[0], rgba[1], rgba[2]}, cyan, 3));
      CHECK(same(patchy::RgbColor{rgba[4], rgba[5], rgba[6]},
                 profile->rgb_from_cmyk(patchy::CmykPercent{0.0, 0.0, 0.0, 100.0}), 3));
      CHECK(rgba[3] == 255 && rgba[7] == 255);
    }
  }
  CHECK(!patchy::working_cmyk_space()->has_profile());
}

// An isolated group (/I true) keeps its objects' blend modes to itself: a Difference shape
// inside one must not act on the page behind the group. It gets a folder even when the
// group itself is drawn Normal at full opacity; with nothing blending inside, no folder.
void pdf_vector_import_keeps_blend_modes_inside_isolated_groups() {
  const auto form = [](const std::string& group, const std::string& content) {
    return "<</Type/XObject/Subtype/Form/BBox[0 0 200 100]" + group + "/Length " + std::to_string(content.size()) +
           ">>\nstream\n" + content + "\nendstream";
  };
  const std::string content =
      "0.9 0.9 0.8 rg 0 0 200 100 re f\n"
      "/GN gs /FmA Do\n"   // isolated, a Difference shape inside
      "/GN gs /FmB Do\n"   // isolated, nothing blending inside
      "/GN gs /FmC Do\n"   // not isolated, a Difference shape inside
      "/GM gs /FmD Do\n";  // isolated and Multiply, one Difference shape inside
  const auto result = read_vectors(build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<<"
      "/XObject<</FmA 5 0 R/FmB 6 0 R/FmC 7 0 R/FmD 8 0 R>>"
      "/ExtGState<</GN<</BM/Normal/ca 1/CA 1>>/GD<</BM/Difference>>/GM<</BM/Multiply/ca 1>>>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      form("/Group<</S/Transparency/I true/K false>>", "/GD gs 0 0.8 0.8 rg 0 0 40 40 re f"),
      form("/Group<</S/Transparency/I true/K false>>", "1 0 0 rg 50 0 40 40 re f 0 1 0 rg 60 10 40 40 re f"),
      form("/Group<</S/Transparency/I false/K false>>", "/GD gs 0 0.8 0.8 rg 100 0 40 40 re f"),
      form("/Group<</S/Transparency/I true>>", "/GD gs 0 0.8 0.8 rg 150 0 40 40 re f"),
  }));
  const auto& layers = std::as_const(result.document).layers();
  CHECK(layers.size() == 6);
  if (layers.size() != 6) {
    return;
  }
  // A: a Normal folder around the Difference shape.
  CHECK(layers[1].kind() == patchy::LayerKind::Group);
  CHECK(layers[1].blend_mode() == patchy::BlendMode::Normal);
  CHECK(std::abs(layers[1].opacity() - 1.0F) < 1e-6F);
  CHECK(layers[1].children().size() == 1);
  if (layers[1].children().size() == 1) {
    CHECK(layers[1].children()[0].blend_mode() == patchy::BlendMode::Difference);
  }
  // B: two ordinary layers.
  CHECK(patchy::layer_is_vector_shape(layers[2]) && patchy::layer_is_vector_shape(layers[3]));
  // C: not isolated, so the shape blends with the page as PDF says.
  CHECK(patchy::layer_is_vector_shape(layers[4]) && layers[4].blend_mode() == patchy::BlendMode::Difference);
  // D: both the group's mode and the shape's are kept.
  CHECK(layers[5].kind() == patchy::LayerKind::Group && layers[5].blend_mode() == patchy::BlendMode::Multiply);
  CHECK(layers[5].children().size() == 1);

  // The interpreter says which groups are isolated.
  const auto sink = interpret("/GN gs /Fm0 Do\n",
                              form("/Group<</S/Transparency/I true>>", "0 0 20 20 re f"),
                              "/Resources<</XObject<</Fm0 5 0 R>>/ExtGState<</GN<</BM/Normal/ca 1>>>>>>");
  CHECK(sink.groups.size() == 1);
  if (sink.groups.size() == 1) {
    CHECK(sink.groups[0].isolated && sink.groups[0].blend == patchy::BlendMode::Normal);
  }
}

// Illustrator's own libraries and templates (brushes, swatches, symbols, graphic styles: 161
// files saved by a dozen versions from CS2 to 2026 on both platforms), copied from an
// installed Illustrator into local-test-fixtures/illustrator/presets and never committed.
// Real files of every age: each is told apart without a throw, and each PDF page reads as
// layers or is refused with a reason. Adobe saves its libraries without PDF content, so
// most of them (146 of the 161 in Illustrator 2027, the same 146 a byte search for the
// note's words finds) are the real thing the "saved without PDF content" check is for.
// Text whose font says nothing about its characters (a composite font of an Adobe character
// collection with no /ToUnicode, which is how Illustrator writes Kozuka Gothic and Adobe
// Song): the reader asks whoever can say, span by span, and learns from the answers.
void pdf_interpreter_asks_a_resolver_about_unmapped_text() {
  const auto font_objects = [](const std::string& encoding, const std::string& extra) {
    return std::vector<std::string>{
        "<</Type/Font/Subtype/Type0/BaseFont/ABCDEF+KozGoPr6N-Regular/Encoding/" + encoding +
            "/DescendantFonts[6 0 R]" + extra + ">>",
        "<</Type/Font/Subtype/CIDFontType0/BaseFont/ABCDEF+KozGoPr6N-Regular"
        "/CIDSystemInfo<</Registry(Adobe)/Ordering(Japan1)/Supplement 7>>/DW 1000/DW2[880 -1000]/W[34[600]]>>",
    };
  };
  struct Asked {
    std::vector<patchy::pdf::UnmappedTextSpan> spans;
    std::vector<std::string> answers;  // one per question, in order; empty past the end
  };
  const auto run = [&](const std::string& content, const std::vector<std::string>& fonts, Asked* asked) {
    std::vector<std::string> objects = {
        "<</Type/Catalog/Pages 2 0 R>>",
        "<</Type/Pages/Kids[3 0 R]/Count 1>>",
        "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<</Font<</F1 5 0 R>>>>>>",
        "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
    };
    objects.insert(objects.end(), fonts.begin(), fonts.end());
    RecordingSink sink;
    auto file = patchy::pdf::File::open(build_pdf(objects), nullptr);
    CHECK(file.has_value());
    if (!file.has_value() || file->pages().empty()) {
      return sink;
    }
    patchy::pdf::UnmappedTextResolver resolver;
    if (asked != nullptr) {
      resolver = [asked](const patchy::pdf::UnmappedTextSpan& span) {
        asked->spans.push_back(span);
        return asked->spans.size() <= asked->answers.size() ? asked->answers[asked->spans.size() - 1] : std::string();
      };
    }
    patchy::pdf::execute_page(*file, file->pages().front(), 1.0, sink, resolver);
    return sink;
  };
  const std::string day = "\xE6\x97\xA5";
  const std::string book = "\xE6\x9C\xAC";
  const std::string word = "\xE8\xAA\x9E";
  const auto near = [](double value, double expected) { return std::abs(value - expected) < 1e-6; };

  // Nobody to ask: the text is dropped and said so, naming the font without its subset
  // tag (issue 778).
  {
    const auto sink = run("BT /F1 10 Tf 1 0 0 1 20 50 Tm <0CD40E8A07A0> Tj ET", font_objects("Identity-H", ""), nullptr);
    CHECK(sink.texts.empty());
    CHECK(sink.notices.size() == 1);
    if (sink.notices.size() == 1) {
      CHECK(sink.notices[0] == patchy::pdf::unmapped_font_notice("KozGoPr6N-Regular"));
      CHECK(sink.notices[0].find("ABCDEF+") == std::string::npos);
    }
  }
  // One question for the run, between a point in its first glyph and one in the right half
  // of its last, in the page's own units. The same codes later need no question.
  {
    Asked asked;
    asked.answers = {day + book + word + "\r\n"};
    const auto sink = run("BT /F1 10 Tf 1 0 0 1 20 50 Tm <0CD40E8A07A0> Tj 1 0 0 1 20 20 Tm <07A00CD4> Tj ET",
                          font_objects("Identity-H", ""), &asked);
    CHECK(sink.notices.empty());
    CHECK(asked.spans.size() == 1);
    if (asked.spans.size() == 1) {
      CHECK(asked.spans[0].glyphs == 3);
      CHECK(near(asked.spans[0].first[0], 22.0) && near(asked.spans[0].first[1], 53.0));
      CHECK(near(asked.spans[0].last[0], 48.0) && near(asked.spans[0].last[1], 53.0));
    }
    CHECK(sink.texts.size() == 2);
    if (sink.texts.size() == 2) {
      CHECK(sink.texts[0].utf8 == day + book + word);
      CHECK(sink.texts[1].utf8 == word + day);
      CHECK(sink.texts[0].family == "KozGoPr6N");
      CHECK(near(sink.texts[0].intended_width, 30.0));
    }
  }
  // A lone glyph is asked about together with the glyph shown before it: the answer's last
  // character is the lone one.
  {
    Asked asked;
    asked.answers = {day + book, book + " " + word};
    const auto sink = run("BT /F1 10 Tf 1 0 0 1 20 50 Tm <0CD40E8A> Tj 1 0 0 1 100 20 Tm <07A0> Tj ET",
                          font_objects("Identity-H", ""), &asked);
    CHECK(asked.spans.size() == 2);
    if (asked.spans.size() == 2) {
      CHECK(asked.spans[1].glyphs == 2);
      // From the second glyph of the first run to the right half of the lone one.
      CHECK(near(asked.spans[1].first[0], 32.0) && near(asked.spans[1].first[1], 53.0));
      CHECK(near(asked.spans[1].last[0], 108.0) && near(asked.spans[1].last[1], 23.0));
    }
    CHECK(sink.texts.size() == 2);
    if (sink.texts.size() == 2) {
      CHECK(sink.texts[1].utf8 == word);
    }
  }
  // An answer with another count than the glyphs (a ligature, a space the reader inserted)
  // is the run's text as it stands, and teaches nothing.
  {
    Asked asked;
    asked.answers = {"sec " + day, "x" + book};
    const auto sink = run("BT /F1 10 Tf 1 0 0 1 20 50 Tm <1FFD0CD4> Tj 1 0 0 1 100 20 Tm <0CD40E8A> Tj ET",
                          font_objects("Identity-H", ""), &asked);
    CHECK(asked.spans.size() == 2);
    CHECK(sink.texts.size() == 2);
    if (sink.texts.size() == 2) {
      CHECK(sink.texts[0].utf8 == "sec " + day);
      CHECK(sink.texts[1].utf8 == "x" + book);
    }
  }
  // No answer: dropped, with the notice. Invisible text (a scan's text layer) is not asked.
  {
    Asked asked;
    const auto sink = run("BT /F1 10 Tf 1 0 0 1 20 50 Tm <0CD40E8A> Tj 3 Tr 1 0 0 1 20 20 Tm <07A00CD4> Tj ET",
                          font_objects("Identity-H", ""), &asked);
    CHECK(asked.spans.size() == 1);
    CHECK(sink.texts.empty());
    CHECK(sink.notices.size() == 1);
  }
  // /ToUnicode still decides where it speaks, and a predefined Unicode CMap needs nobody:
  // each two-byte code is the character.
  {
    Asked asked;
    asked.answers = {"X" + book};
    const std::string cmap = "1 beginbfchar\n<0CD4> <0058>\nendbfchar\n";
    auto fonts = font_objects("Identity-H", "/ToUnicode 7 0 R");
    fonts.push_back("<</Length " + std::to_string(cmap.size()) + ">>\nstream\n" + cmap + "\nendstream");
    const auto sink = run("BT /F1 10 Tf 1 0 0 1 20 50 Tm <0CD40E8A> Tj ET", fonts, &asked);
    CHECK(sink.texts.size() == 1);
    if (sink.texts.size() == 1) {
      CHECK(sink.texts[0].utf8 == "X" + book);
    }
    const auto unicode = run("BT /F1 10 Tf 1 0 0 1 20 50 Tm <65E5672C0041> Tj ET", font_objects("UniJIS-UCS2-H", ""),
                             nullptr);
    CHECK(unicode.texts.size() == 1);
    if (unicode.texts.size() == 1) {
      CHECK(unicode.texts[0].utf8 == day + book + "A");
    }
  }
  // Vertical writing asks once for the string, then places each character by itself.
  {
    Asked asked;
    asked.answers = {day + book + word};
    const auto sink = run("BT /F1 10 Tf 1 0 0 1 50 90 Tm <0CD40E8A07A0> Tj ET", font_objects("Identity-V", ""), &asked);
    CHECK(asked.spans.size() == 1);
    if (asked.spans.size() == 1) {
      CHECK(asked.spans[0].glyphs == 3);
      // The first glyph hangs from (50, 90): its box is 45..55 across, and the point sits
      // 0.3 em above its baseline at 81.2. The last one starts two em lower.
      CHECK(near(asked.spans[0].first[0], 47.0) && near(asked.spans[0].first[1], 84.2));
      CHECK(near(asked.spans[0].last[0], 53.0) && near(asked.spans[0].last[1], 64.2));
    }
    CHECK(sink.texts.size() == 3);
    if (sink.texts.size() == 3) {
      CHECK(sink.texts[0].utf8 == day && sink.texts[1].utf8 == book && sink.texts[2].utf8 == word);
    }
  }
}

// Vertical writing (Identity-V): the pen moves down after each glyph and the glyph hangs
// from it by its position vector, so each character is its own run, placed as written.
void pdf_interpreter_places_vertical_text_glyph_by_glyph() {
  const std::string cmap = "5 beginbfchar\n<0001> <0020>\n<0022> <0041>\n<0CD4> <65E5>\n<0E8A> <672C>\n"
                           "<07A0> <8A9E>\nendbfchar\n";
  const std::string fonts =
      "<</Type/Font/Subtype/Type0/BaseFont/ABCDEF+KozGoPr6N-Regular/Encoding/Identity-V/DescendantFonts[6 0 R]"
      "/ToUnicode 7 0 R>>"
      "\f<</Type/Font/Subtype/CIDFontType0/BaseFont/ABCDEF+KozGoPr6N-Regular"
      "/CIDSystemInfo<</Registry(Adobe)/Ordering(Japan1)/Supplement 7>>/DW 1000/DW2[880 -1000]"
      "/W[34[600]]/W2[34[-700 300 800]]>>"
      "\f<</Length " + std::to_string(cmap.size()) + ">>\nstream\n" + cmap + "\nendstream";
  const std::string resources = "/Resources<</Font<</F1 5 0 R>>>>";
  // Day, a space, book; then a number inside TJ, which moves the pen along y here.
  const auto sink = interpret("BT /F1 10 Tf 1 0 0 1 50 90 Tm <0CD400010E8A> Tj [500 <0022> <07A0>] TJ ET", fonts,
                              resources);
  CHECK(sink.texts.size() == 4);
  if (sink.texts.size() != 4) {
    return;
  }
  CHECK(sink.texts[0].utf8 == "\xE6\x97\xA5");
  CHECK(sink.texts[1].utf8 == "\xE6\x9C\xAC");
  CHECK(sink.texts[2].utf8 == "A");
  CHECK(sink.texts[3].utf8 == "\xE8\xAA\x9E");
  // The page is 100 pt tall at one pixel per point. A full-width glyph hangs half its width
  // to the left of the pen and 0.88 em below it: pen (50, 90) puts its origin at (45, 81.2),
  // which is 18.8 from the top.
  const auto near = [](double value, double expected) { return std::abs(value - expected) < 1e-6; };
  CHECK(near(sink.texts[0].transform.e, 45.0) && near(sink.texts[0].transform.f, 18.8));
  // The space moved the pen too: two em down by the next character.
  CHECK(near(sink.texts[1].transform.e, 45.0) && near(sink.texts[1].transform.f, 38.8));
  // 500 thousandths more, then "A" with its own /W2 entry: origin 0.3 em left, 0.8 em down.
  CHECK(near(sink.texts[2].transform.e, 47.0) && near(sink.texts[2].transform.f, 53.0));
  // "A" advances 0.7 em.
  CHECK(near(sink.texts[3].transform.e, 45.0) && near(sink.texts[3].transform.f, 60.8));
  CHECK(near(sink.texts[0].intended_width, 10.0) && near(sink.texts[2].intended_width, 6.0));
}

// Soft masks (/SMask in an ExtGState): the interpreter brackets what each one covers and
// hands over the group, its type, its backdrop and where it sits.
void pdf_interpreter_brackets_soft_masks() {
  const auto form = [](const std::string& extra, const std::string& content) {
    return "<</Type/XObject/Subtype/Form/BBox[0 0 100 100]" + extra + "/Length " + std::to_string(content.size()) +
           ">>\nstream\n" + content + "\nendstream";
  };
  const std::string objects =
      form("/Group<</S/Transparency/CS/DeviceGray>>", "1 g 0 0 50 100 re f") + "\f" +
      form("/Group<</S/Transparency>>", "0 0 20 20 re f 30 0 20 20 re f");
  const std::string resources =
      "/Resources<</XObject<</Fm0 6 0 R>>/ExtGState<<"
      "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R/BC[0.5]>>>>"
      "/GA<</SMask<</Type/Mask/S/Alpha/G 5 0 R/TR 7 0 R>>>>"
      "/GN<</SMask/None>>>>>>";
  const auto sink = interpret("2 0 0 2 10 0 cm /GM gs 0.5 0 0 0.5 0 0 cm\n"
                              "0 0 20 20 re f 30 0 20 20 re f\n"  // two objects, one mask
                              "/GN gs 60 0 20 20 re f\n"          // none
                              "/GM gs /Fm0 Do\n"                  // a whole group
                              "/GA gs 0 0 5 5 re f\n",            // another mask right after
                              objects + "\f<</FunctionType 2/Domain[0 1]/N 2>>", resources);
  // The group under a mask is announced, so a sink can composite it as one picture.
  const std::vector<std::string> expected = {"mask+", "path",   "path",  "mask-", "path",  "mask+", "group+",
                                             "path",  "path",   "group-", "mask-", "mask+", "path",  "mask-"};
  CHECK(sink.events == expected);
  CHECK(sink.masks.size() == 3);
  if (sink.masks.size() != 3) {
    return;
  }
  CHECK(sink.masks[0].luminosity && !sink.masks[0].has_transfer);
  CHECK(std::abs(sink.masks[0].backdrop - 0.5) < 0.01);
  // Where the mask sits is fixed when the graphics state is set: twice the page scale and
  // 10 px in, whatever the CTM became afterwards. The page is 100 px tall, y down.
  CHECK(std::abs(sink.masks[0].transform.a - 2.0) < 1e-9 && std::abs(sink.masks[0].transform.d + 2.0) < 1e-9);
  CHECK(std::abs(sink.masks[0].transform.e - 10.0) < 1e-9 && std::abs(sink.masks[0].transform.f - 100.0) < 1e-9);
  // The second use is set under another CTM, so it is another mask.
  CHECK(std::abs(sink.masks[1].transform.a - 1.0) < 1e-9);
  CHECK(!sink.masks[2].luminosity && sink.masks[2].has_transfer);
}

// The editable import draws each soft mask as a layer mask: on the layer it covers, or on a
// folder around several.
void pdf_vector_import_turns_soft_masks_into_layer_masks() {
  const auto form = [](const std::string& extra, const std::string& content) {
    return "<</Type/XObject/Subtype/Form/BBox[0 0 100 100]" + extra + "/Length " + std::to_string(content.size()) +
           ">>\nstream\n" + content + "\nendstream";
  };
  const auto document_with = [&](const std::string& content, const std::string& gstates,
                                 const std::vector<std::string>& more, const std::string& xobjects = {}) {
    std::vector<std::string> objects = {
        "<</Type/Catalog/Pages 2 0 R>>",
        "<</Type/Pages/Kids[3 0 R]/Count 1>>",
        "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<</ExtGState<<" + gstates +
            "/GN<</SMask/None>>>>/XObject<<" + xobjects + ">>>>>>",
        "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
    };
    objects.insert(objects.end(), more.begin(), more.end());
    return read_vectors(build_pdf(objects));
  };
  // The mask's value at a document pixel.
  const auto mask_at = [](const patchy::Layer& layer, int x, int y) -> int {
    const auto& mask = layer.mask();
    if (!mask.has_value()) {
      return -1;
    }
    if (!mask->bounds.contains(x, y)) {
      return mask->default_color;
    }
    return mask->pixels.pixel(x - mask->bounds.x, y - mask->bounds.y)[0];
  };
  const auto no_mask_notice = [](const patchy::pdf::VectorReadResult& result) {
    return std::none_of(result.notices.begin(), result.notices.end(),
                        [](const std::string& text) { return text.find("soft mask") != std::string::npos; });
  };
  const std::string luminosity_group = "/Group<</S/Transparency/CS/DeviceGray>>";
  const std::string two_tone = "1 g 0 0 50 100 re f 0.5 g 50 0 50 100 re f";

  // Luminosity, one object: white shows it, mid gray shows half, outside the group nothing.
  {
    const auto result = document_with("0.9 g 0 0 200 100 re f /GM gs 1 0 0 rg 0 0 200 50 re f /GN gs "
                                      "0 0 1 rg 150 60 50 40 re f",
                                      "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R>>>>",
                                      {form(luminosity_group, two_tone)});
    const auto& layers = std::as_const(result.document).layers();
    CHECK(layers.size() == 3);
    CHECK(no_mask_notice(result));
    if (layers.size() == 3) {
      CHECK(patchy::layer_is_vector_shape(layers[1]));
      CHECK(mask_at(layers[1], 10, 80) == 255);
      CHECK(std::abs(mask_at(layers[1], 70, 80) - 128) <= 1);
      CHECK(mask_at(layers[1], 150, 80) == 0);
      const auto& mask = layers[1].mask();
      CHECK(mask.has_value() && mask->default_color == 0);
      if (mask.has_value()) {
        CHECK((mask->bounds == patchy::Rect{0, 0, 100, 100}));
      }
      CHECK(!layers[0].mask().has_value() && !layers[2].mask().has_value());

      // The picture: full red, red at half over the 0.9 gray page, the page alone.
      const patchy::Compositor compositor;
      const auto flat = compositor.flatten_rgb8(result.document);
      const auto pixel = [&](int x, int y, int channel) {
        return static_cast<int>(flat.pixel(x, y)[channel]);
      };
      CHECK(pixel(10, 80, 0) == 255 && pixel(10, 80, 1) == 0);
      CHECK(std::abs(pixel(70, 80, 1) - 115) <= 3);
      CHECK(std::abs(pixel(120, 80, 1) - 230) <= 1);

      // A layer mask is plain PSD: it is there again after a save and an open.
      const auto reread = patchy::psd::DocumentIo::read(patchy::psd::DocumentIo::write_layered_rgb8(result.document));
      const auto& again = std::as_const(reread).layers();
      CHECK(again.size() == 3);
      if (again.size() == 3) {
        CHECK(mask_at(again[1], 10, 80) == 255);
        CHECK(std::abs(mask_at(again[1], 70, 80) - 128) <= 1);
        CHECK(mask_at(again[1], 150, 80) == 0);
      }
    }
  }
  // Alpha: the group's coverage counts, whatever its colour.
  {
    const auto result = document_with("/GM gs 1 0 0 rg 0 0 200 100 re f",
                                      "/GM<</SMask<</Type/Mask/S/Alpha/G 5 0 R>>>>",
                                      {form("/Group<</S/Transparency>>/Resources<</ExtGState<</H<</ca 0.5>>>>>>",
                                            "/H gs 0 g 0 0 50 100 re f")});
    const auto& layers = std::as_const(result.document).layers();
    CHECK(layers.size() == 1);
    if (layers.size() == 1) {
      CHECK(std::abs(mask_at(layers[0], 10, 50) - 128) <= 1);
      CHECK(mask_at(layers[0], 70, 50) == 0);
    }
  }
  // Two objects under one mask: a Pass Through folder carries it.
  {
    const auto result = document_with("/GM gs 1 0 0 rg 0 0 40 40 re f 0 1 0 rg 20 20 40 40 re f /GN gs",
                                      "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R>>>>",
                                      {form(luminosity_group, two_tone)});
    const auto& layers = std::as_const(result.document).layers();
    CHECK(layers.size() == 1);
    if (layers.size() == 1) {
      CHECK(layers[0].kind() == patchy::LayerKind::Group);
      CHECK(layers[0].blend_mode() == patchy::BlendMode::PassThrough);
      CHECK(layers[0].children().size() == 2);
      CHECK(mask_at(layers[0], 10, 80) == 255);
      for (const auto& child : layers[0].children()) {
        CHECK(!child.mask().has_value());
      }
    }
  }
  // A whole group under a mask and a blend mode: the group's folder takes both.
  {
    const auto result = document_with(
        "0.9 g 0 0 200 100 re f /GM gs /Fm0 Do",
        "/GM<</BM/Multiply/SMask<</Type/Mask/S/Luminosity/G 5 0 R>>>>",
        {form(luminosity_group, two_tone),
         form("/Group<</S/Transparency>>", "1 0 0 rg 0 0 40 40 re f 0 1 0 rg 20 20 40 40 re f")},
        "/Fm0 6 0 R");
    const auto& layers = std::as_const(result.document).layers();
    CHECK(layers.size() == 2);
    if (layers.size() == 2) {
      CHECK(layers[1].kind() == patchy::LayerKind::Group);
      CHECK(layers[1].blend_mode() == patchy::BlendMode::Multiply);
      CHECK(layers[1].children().size() == 2);
      CHECK(mask_at(layers[1], 10, 80) == 255);
    }
  }
  // A plain group under a mask: a Normal folder, so its objects are one picture to the mask
  // (a Pass Through folder would fade each one separately).
  {
    const auto result = document_with(
        "0.9 g 0 0 200 100 re f /GM gs /Fm0 Do", "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R>>>>",
        {form(luminosity_group, "0.5 g 0 0 100 100 re f"),
         form("/Group<</S/Transparency>>", "1 0 0 rg 0 0 60 60 re f 0 0 1 rg 20 20 60 60 re f")},
        "/Fm0 6 0 R");
    const auto& layers = std::as_const(result.document).layers();
    CHECK(layers.size() == 2);
    if (layers.size() == 2) {
      CHECK(layers[1].kind() == patchy::LayerKind::Group);
      CHECK(layers[1].blend_mode() == patchy::BlendMode::Normal);
      CHECK(layers[1].children().size() == 2);
      CHECK(std::abs(mask_at(layers[1], 40, 60) - 128) <= 1);
      // Where blue covers red, half of blue over the page: no red shows through.
      const patchy::Compositor compositor;
      const auto flat = compositor.flatten_rgb8(result.document);
      CHECK(std::abs(static_cast<int>(flat.pixel(40, 60)[0]) - 115) <= 3);
      CHECK(std::abs(static_cast<int>(flat.pixel(40, 60)[2]) - 242) <= 3);
    }
  }
  // The backdrop colour is the mask outside what the group paints.
  {
    const auto result = document_with("/GM gs 1 0 0 rg 0 0 200 100 re f",
                                      "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R/BC[1]>>>>",
                                      {form(luminosity_group, "0 g 0 0 10 10 re f")});
    const auto& layers = std::as_const(result.document).layers();
    CHECK(layers.size() == 1);
    if (layers.size() == 1) {
      CHECK(mask_at(layers[0], 5, 95) == 0);
      CHECK(mask_at(layers[0], 50, 50) == 255);
      CHECK(mask_at(layers[0], 150, 50) == 255);
    }
  }
  // A gradient painted by `sh`: how Illustrator writes an opacity stop and a gradient mask.
  {
    const auto result = document_with(
        "/GM gs 1 0 0 rg 0 0 200 100 re f", "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R>>>>",
        {form(luminosity_group + "/Resources<</Shading<</Sh0<</ShadingType 2/ColorSpace/DeviceGray/Coords[0 0 100 0]"
                                 "/Function<</FunctionType 2/Domain[0 1]/C0[0]/C1[1]/N 1>>/Extend[true true]>>>>>>",
              "/Sh0 sh")});
    const auto& layers = std::as_const(result.document).layers();
    CHECK(layers.size() == 1);
    CHECK(no_mask_notice(result));
    if (layers.size() == 1) {
      CHECK(std::abs(mask_at(layers[0], 25, 50) - 64) <= 6);
      CHECK(std::abs(mask_at(layers[0], 50, 50) - 128) <= 6);
      CHECK(std::abs(mask_at(layers[0], 75, 50) - 191) <= 6);
    }
  }
  // An image in the mask group (a rasterized effect's mask): sampled under its transform.
  {
    const std::string image = "<</Type/XObject/Subtype/Image/Width 2/Height 1/BitsPerComponent 8"
                              "/ColorSpace/DeviceGray/Length 2>>\nstream\n" +
                              std::string("\xFF\x00", 2) + "\nendstream";
    const auto result = document_with(
        "/GM gs 1 0 0 rg 0 0 200 100 re f", "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R>>>>",
        {form(luminosity_group + "/Resources<</XObject<</Im0 6 0 R>>>>", "100 0 0 100 0 0 cm /Im0 Do"), image});
    const auto& layers = std::as_const(result.document).layers();
    CHECK(layers.size() == 1);
    if (layers.size() == 1) {
      CHECK(mask_at(layers[0], 10, 50) == 255);
      CHECK(mask_at(layers[0], 90, 50) == 0);
      CHECK(std::abs(mask_at(layers[0], 50, 50) - 128) <= 4);
    }
  }
  // An image with a soft-mask image of its own is masked by that alone (clause 11.6.5.2):
  // the graphics state's mask does not apply to it.
  {
    const auto image = [](const std::string& extra, char sample) {
      return "<</Type/XObject/Subtype/Image/Width 1/Height 1/BitsPerComponent 8/ColorSpace/DeviceGray" + extra +
             "/Length 1>>\nstream\n" + std::string(1, sample) + "\nendstream";
    };
    const auto result = document_with("/GM gs 100 0 0 100 0 0 cm /Im0 Do",
                                      "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R>>>>",
                                      {form(luminosity_group, two_tone), image("/SMask 7 0 R", '\x40'),
                                       image("", '\x7F')},
                                      "/Im0 6 0 R");
    const auto& layers = std::as_const(result.document).layers();
    CHECK(layers.size() == 1);
    if (layers.size() == 1) {
      CHECK(!layers[0].mask().has_value());
    }
    CHECK(no_mask_notice(result));
  }
  // The mask keeps the place it had when the graphics state was set.
  {
    const auto result = document_with("0.5 0 0 0.5 0 0 cm /GM gs 2 0 0 2 0 0 cm 1 0 0 rg 0 0 200 100 re f",
                                      "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R>>>>",
                                      {form(luminosity_group, two_tone)});
    const auto& layers = std::as_const(result.document).layers();
    CHECK(layers.size() == 1);
    if (layers.size() == 1) {
      CHECK(mask_at(layers[0], 10, 90) == 255);
      CHECK(std::abs(mask_at(layers[0], 35, 90) - 128) <= 1);
      CHECK(mask_at(layers[0], 60, 90) == 0);
    }
  }
  // What cannot be drawn faithfully is left alone, with the notice: text in the mask, and a
  // transfer function.
  {
    const auto with_text = document_with(
        "/GM gs 1 0 0 rg 0 0 200 100 re f", "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R>>>>",
        {form(luminosity_group + "/Resources<</Font<</F1 6 0 R>>>>", "BT /F1 40 Tf 10 30 Td (Hi) Tj ET"),
         "<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>"});
    CHECK(std::as_const(with_text.document).layers().size() == 1);
    if (std::as_const(with_text.document).layers().size() == 1) {
      CHECK(!std::as_const(with_text.document).layers()[0].mask().has_value());
    }
    CHECK(!no_mask_notice(with_text));
    CHECK(with_text.has_unmodelled_content);

    const auto with_transfer = document_with(
        "/GM gs 1 0 0 rg 0 0 200 100 re f", "/GM<</SMask<</Type/Mask/S/Luminosity/G 5 0 R/TR 6 0 R>>>>",
        {form(luminosity_group, two_tone), "<</FunctionType 2/Domain[0 1]/N 2>>"});
    CHECK(!no_mask_notice(with_transfer));
  }
}

// A stroke's own alpha counts once: the layer carries the object's opacity and the stroke's
// is relative to it (a 50% stroke used to come in at 25%).
void pdf_vector_import_applies_stroke_opacity_once() {
  const std::string content = "/S5 gs 0 0 1 RG 4 w 10 10 40 40 re S\n"              // stroke only, 50%
                              "/B5 gs 1 0 0 rg 0 0 1 RG 70 10 40 40 re B\n"          // fill and stroke, both 50%
                              "/M gs 1 0 0 rg 0 0 1 RG 130 10 40 40 re B\n";         // fill 100%, stroke 40%
  const auto result = read_vectors(build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<</ExtGState<<"
      "/S5<</CA 0.5/ca 1>>/B5<</CA 0.5/ca 0.5>>/M<</CA 0.4/ca 1>>>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
  }));
  const auto& layers = std::as_const(result.document).layers();
  CHECK(layers.size() == 3);
  if (layers.size() != 3) {
    return;
  }
  const auto stroke_opacity = [](const patchy::Layer& layer) {
    return layer.vector_shape() != nullptr ? layer.vector_shape()->stroke.opacity : -1.0;
  };
  CHECK(std::abs(layers[0].opacity() - 0.5F) < 1e-6F && std::abs(stroke_opacity(layers[0]) - 1.0) < 1e-9);
  CHECK(std::abs(layers[1].opacity() - 0.5F) < 1e-6F && std::abs(stroke_opacity(layers[1]) - 1.0) < 1e-9);
  CHECK(std::abs(layers[2].opacity() - 1.0F) < 1e-6F && std::abs(stroke_opacity(layers[2]) - 0.4) < 1e-9);
}

void illustrator_local_presets_classify_and_read_if_available() {
  using patchy::formats::IllustratorFileKind;
  const auto dir = patchy::test::local_fixtures_root() / "illustrator" / "presets";
  patchy::test::skip_unless_exists(dir);
  std::filesystem::create_directories("test-artifacts");
  std::ofstream report("test-artifacts/illustrator-presets.tsv", std::ios::binary | std::ios::trunc);
  report << "file\tkind\tlayers (shape/text/image)\tnotices or refusal\n";
  int total = 0;
  int read = 0;
  int refused = 0;
  int without_content = 0;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(dir)) {
    auto extension = entry.path().extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!entry.is_regular_file() || extension != ".ai") {
      continue;
    }
    ++total;
    std::ifstream stream(entry.path(), std::ios::binary);
    CHECK(stream.good());
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    const auto kind = patchy::formats::classify_illustrator_file(bytes);
    // Every one of these is a PDF: Illustrator 9 was a long time ago.
    CHECK(kind == IllustratorFileKind::Pdf || kind == IllustratorFileKind::PdfWithoutContent);
    report << entry.path().filename().string() << '\t';
    if (kind == IllustratorFileKind::PdfWithoutContent) {
      ++without_content;
      report << "no PDF content\t-\t-\n";
      continue;
    }
    try {
      const auto result = read_vectors(bytes);
      ++read;
      CHECK(!result.document.layers().empty());
      report << "PDF\t" << result.shape_layers << '/' << result.text_layers << '/' << result.image_layers << '\t';
      for (const auto& notice : result.notices) {
        report << notice << " | ";
      }
      report << '\n';
    } catch (const std::exception& error) {
      // A page with nothing the editable reader can turn into layers: the import then
      // falls back to the flattened page.
      ++refused;
      report << "PDF\trefused\t" << error.what() << '\n';
    }
  }
  report << "total " << total << ", read " << read << ", refused " << refused << ", no PDF content " << without_content
         << '\n';
  CHECK(total >= 100);
  CHECK(read + refused + without_content == total);
  CHECK(without_content >= 100);
  CHECK(read >= 1);
}

void pdf_vector_import_builds_editable_text_layers() {
  const std::string content = "BT /F1 18 Tf 1 0 0 1 20 60 Tm 0 0 1 rg (Hello PDF) Tj ET\n";
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R"
      "/Resources<</Font<</F1 5 0 R>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      "<</Type/Font/Subtype/TrueType/BaseFont/ABCDEF+SegoeUI-Bold/Encoding/WinAnsiEncoding"
      "/FirstChar 32/LastChar 122/Widths[500]>>",
  });

  const auto result = read_vectors(bytes);
  CHECK(result.text_layers == 1);
  CHECK(result.document.layers().size() == 1);
  if (result.document.layers().empty()) {
    return;
  }

  const auto& layer = result.document.layers()[0];
  // A real, editable text layer: the predicate the whole text pipeline keys off.
  CHECK(patchy::layer_is_text(layer));
  const auto& metadata = layer.metadata();
  CHECK(metadata.at(patchy::kLayerMetadataText) == "Hello PDF");
  // The layer is named after its own words, not "Layer 1".
  CHECK(layer.name() == "Hello PDF");
  // Subset tag stripped, style split, bold detected from the name.
  CHECK(metadata.at(patchy::kLayerMetadataTextFont) == "SegoeUI");
  CHECK(metadata.at(patchy::kLayerMetadataTextBold) == "true");
  CHECK(metadata.at(patchy::kLayerMetadataTextColor) == "#0000ff");
  CHECK(metadata.at(patchy::kLayerMetadataTextSize) == "18");
  // Style runs carry the fractional size and the family the missing-font warning reads.
  CHECK(metadata.contains(patchy::kLayerMetadataTextRuns));
  // The Qt side is told to finish the job, and given the matrix and target width.
  CHECK(metadata.at(patchy::kLayerMetadataPdfPendingText) == "1");
  CHECK(metadata.contains(patchy::kLayerMetadataPdfTextXfrm));
  CHECK(metadata.contains(patchy::kLayerMetadataPdfTextIntendedWidth));
  // The matrix must place the baseline 40 pixels down a 100-point page (100 - 60).
  const auto transform = metadata.at(patchy::kLayerMetadataPdfTextXfrm);
  CHECK(transform.find("20 ") != std::string::npos);
  CHECK(transform.find(" 40") != std::string::npos);
}

// The export post-pass for what Qt's PDF engine cannot write: a page painted for a
// transparency group becomes that group's form XObject, the marker left on the page it
// belongs to becomes its Do under an ExtGState with the blend mode, the opacity and the
// soft mask, and the group's page leaves the page tree. The file is laid out the way
// QPdfWriter writes one (Flate content with an indirect /Length, indirect page resources,
// the page matrix before `q q`, a classic xref table); the importer reads the result back
// as the layers the export started from.
void pdf_transparency_groups_turn_group_pages_into_forms() {
  const auto marker = [](std::uint32_t id) {
    const auto color = patchy::pdf::transparency_marker_color(id);
    char text[96];
    // Qt writes a colour component as a real with nine decimals.
    std::snprintf(text, sizeof(text), "%.9f %.9f %.9f scn", color.red / 65535.0, color.green / 65535.0,
                  color.blue / 65535.0);
    return std::string(text);
  };
  const std::string resources = "<<\n/ColorSpace <<\n/CSp /DeviceRGB\n>>\n/ExtGState <<\n/GSa 4 0 R\n>>\n"
                                "/Pattern <<\n>>\n/Font <<\n>>\n/XObject <<\n>>\n>>";
  // Page 1: a gray sheet, then group 1's marker under a scaled matrix, then a blue bar.
  const std::string page_content =
      "/GSa gs /CSp cs /CSp CS\n1 0 0 -1 0 100 cm\nq q\nQ\nQ q\nq\n/CSp cs\n0.9 0.9 0.9 scn\n/GSa gs\n"
      "0 0 m\n200 0 l\n200 100 l\n0 100 l\nh\nf*\nQ\nq\n2 0 0 2 7 9 cm\n/CSp cs\n" +
      marker(1) + "\n/GSa gs\n0 0 1 1 re\nf\nQ\nq\n/CSp cs\n0 0 1 scn\n/GSa gs\n150 60 m\n200 60 l\n200 100 l\n"
                  "150 100 l\nh\nf*\nQ Q\n";
  // Group 1's page: two overlapping shapes, and group 2's marker between them.
  const std::string group_content =
      "/GSa gs /CSp cs /CSp CS\n1 0 0 -1 0 100 cm\nq q\n/CSp cs\n1 0 0 scn\n/GSa gs\n20 20 m\n120 20 l\n"
      "120 80 l\n20 80 l\nh\nf*\n/CSp cs\n" +
      marker(2) + "\n/GSa gs\n0 0 1 1 re\nf\n/CSp cs\n0 1 0 scn\n60 40 m\n140 40 l\n140 90 l\n60 90 l\nh\nf*\nQ Q\n";
  // Group 2's page: one shape.
  const std::string inner_content =
      "/GSa gs /CSp cs /CSp CS\n1 0 0 -1 0 100 cm\nq q\n/CSp cs\n1 1 0 scn\n/GSa gs\n30 30 m\n50 30 l\n"
      "50 50 l\n30 50 l\nh\nf*\nQ Q\n";
  const auto stream = [](const std::string& content, int length_object) {
    return std::pair<std::string, std::string>{
        "<<\n/Length " + std::to_string(length_object) + " 0 R\n/Filter /FlateDecode\n>>\nstream\n" +
            as_text(zlib_compress(content)) + "\nendstream",
        std::to_string(zlib_compress(content).size())};
  };
  const auto page = [](int contents, int page_resources) {
    return "<<\n/Type /Page\n/Parent 2 0 R\n/Contents " + std::to_string(contents) + " 0 R\n/Resources " +
           std::to_string(page_resources) + " 0 R\n/MediaBox [0 0 200.000000 100.000000]\n>>";
  };
  const auto [page_stream, page_length] = stream(page_content, 7);
  const auto [group_stream, group_length] = stream(group_content, 11);
  const auto [inner_stream, inner_length] = stream(inner_content, 15);
  const auto bytes = build_pdf({
      "<<\n/Type /Catalog\n/Pages 2 0 R\n>>",
      "<<\n/Type /Pages\n/Kids \n[\n5 0 R\n9 0 R\n13 0 R\n]\n/Count 3\n>>",
      "(unused)",
      "<<\n/Type /ExtGState\n/SA true\n/ca 1.0\n/CA 1.0\n/AIS false\n/SMask /None>>",
      page(6, 8),
      page_stream,
      page_length,
      resources,
      page(10, 12),
      group_stream,
      group_length,
      resources,
      page(14, 16),
      inner_stream,
      inner_length,
      resources,
  });

  patchy::pdf::TransparencyPlan plan;
  plan.pages = {std::nullopt, 1U, 2U};
  patchy::pdf::TransparencyGroup outer;
  outer.id = 1;
  outer.blend_mode = "Multiply";
  outer.opacity = 0.5;
  // A 2 x 1 mask over device x 20..140, y 20..90: white on the left, black on the right.
  patchy::pdf::TransparencyGroupMask mask;
  mask.width = 2;
  mask.height = 1;
  mask.gray = {255, 0};
  mask.device_matrix = {120.0, 0.0, 0.0, -70.0, 20.0, 90.0};
  mask.outside = 0;
  outer.mask = mask;
  patchy::pdf::TransparencyGroup inner;
  inner.id = 2;
  inner.blend_mode = "Screen";
  inner.opacity = 1.0;
  plan.groups = {outer, inner};

  auto grouped = bytes;
  CHECK(patchy::pdf::apply_transparency_groups(grouped, plan));
  CHECK(grouped != bytes);

  // One page is left, the file opens through its own table, and the markers are gone.
  std::vector<std::string> notices;
  const auto file = patchy::pdf::File::open(grouped, &notices);
  CHECK(file.has_value());
  CHECK(notices.empty());
  if (!file.has_value()) {
    return;
  }
  CHECK(file->pages().size() == 1);
  const auto& page_dict = file->pages().front().dict;
  CHECK(file->get(file->get(page_dict, "Group"), "S").name() == "Transparency");
  const auto decoded = file->stream_data(file->get(page_dict, "Contents"));
  CHECK(decoded.error.empty());
  const auto text = as_text(decoded.data);
  CHECK(text.find(marker(1)) != text.npos);  // the colour stays; the path it filled is gone
  CHECK(text.find("0 0 1 1 re") == text.npos);
  // The Do undoes the matrix in force at the marker (2 0 0 2 7 9 over the page matrix
  // 1 0 0 -1 0 100, which is 2 0 0 -2 7 91) so the group starts from the page's own space.
  CHECK(text.find("q 0.5 0 0 -0.5 -3.5 45.5 cm /PGS1 gs /PFm1 Do Q") != text.npos);
  const auto& form = file->get(file->get(file->pages().front().resources, "XObject"), "PFm1");
  CHECK(form.stream() != nullptr);
  CHECK(file->get(form, "Subtype").name() == "Form");
  CHECK(file->get(file->get(form, "Group"), "I").boolean() == true);
  const auto form_text = as_text(file->stream_data(form).data);
  CHECK(form_text.find("/PGS2 gs /PFm2 Do Q") != form_text.npos);
  const auto& state = file->get(file->get(file->pages().front().resources, "ExtGState"), "PGS1");
  CHECK(file->get(state, "BM").name() == "Multiply");
  CHECK(std::abs(file->get(state, "ca").number() - 0.5) < 1e-9);
  CHECK(file->get(file->get(state, "SMask"), "S").name() == "Luminosity");

  // The importer: the sheet, a Multiply folder at 50% with the mask, holding a shape, the
  // Screen shape and another shape, then the bar.
  const auto result = read_vectors(grouped);
  const auto& layers = std::as_const(result.document).layers();
  CHECK(result.image_layers == 0);
  CHECK(layers.size() == 3);
  if (layers.size() != 3) {
    return;
  }
  const auto& folder = layers[1];
  CHECK(folder.kind() == patchy::LayerKind::Group);
  CHECK(folder.blend_mode() == patchy::BlendMode::Multiply);
  CHECK(std::abs(folder.opacity() - 0.5F) < 0.001F);
  CHECK(folder.children().size() == 3);
  if (folder.children().size() == 3) {
    CHECK(patchy::layer_is_vector_shape(folder.children()[0]));
    CHECK(folder.children()[1].blend_mode() == patchy::BlendMode::Screen);
    CHECK(folder.children()[0].blend_mode() == patchy::BlendMode::Normal);
    CHECK(folder.children()[2].blend_mode() == patchy::BlendMode::Normal);
  }
  const auto& folder_mask = folder.mask();
  CHECK(folder_mask.has_value());
  if (folder_mask.has_value()) {
    CHECK(folder_mask->default_color == 0);
    const auto value_at = [&](int x, int y) -> int {
      if (!folder_mask->bounds.contains(x, y)) {
        return folder_mask->default_color;
      }
      return folder_mask->pixels.pixel(x - folder_mask->bounds.x, y - folder_mask->bounds.y)[0];
    };
    CHECK(value_at(30, 50) > 240);   // the white texel
    CHECK(value_at(130, 50) < 15);   // the black one
    CHECK(value_at(10, 50) == 0);    // left of the mask image
    CHECK(value_at(30, 95) == 0);    // below it
  }

  // Refusals leave the bytes alone: a plan for another page count, a marker no group of
  // the plan has, and a group without a page.
  {
    auto untouched = bytes;
    auto wrong = plan;
    wrong.pages.pop_back();
    CHECK(!patchy::pdf::apply_transparency_groups(untouched, wrong));
    CHECK(untouched == bytes);
    wrong = plan;
    wrong.groups.pop_back();
    wrong.pages[2] = std::nullopt;
    CHECK(!patchy::pdf::apply_transparency_groups(untouched, wrong));
    CHECK(untouched == bytes);
    wrong = plan;
    wrong.pages[2] = std::nullopt;
    CHECK(!patchy::pdf::apply_transparency_groups(untouched, wrong));
    CHECK(untouched == bytes);
  }
  // A plan with no groups has nothing to do.
  {
    auto untouched = bytes;
    patchy::pdf::TransparencyPlan none;
    none.pages = {std::nullopt, std::nullopt, std::nullopt};
    CHECK(patchy::pdf::apply_transparency_groups(untouched, none));
    CHECK(untouched == bytes);
  }
  // A group whose marker Qt never wrote (everything it drew was clipped away) simply
  // leaves the file: its page is gone and nothing draws it.
  {
    patchy::pdf::TransparencyPlan lonely;
    lonely.pages = {std::nullopt, 1U, std::nullopt};
    patchy::pdf::TransparencyGroup unused;
    unused.id = 1;
    lonely.groups = {unused};
    const std::string plain_page = "/GSa gs /CSp cs /CSp CS\n1 0 0 -1 0 100 cm\nq q\n/CSp cs\n0 0 1 scn\n/GSa gs\n"
                                   "150 60 m\n200 60 l\n200 100 l\n150 100 l\nh\nf*\nQ Q\n";
    const auto [first_stream, first_length] = stream(plain_page, 7);
    const auto [second_stream, second_length] = stream(inner_content, 11);
    auto dropped = build_pdf({
        "<<\n/Type /Catalog\n/Pages 2 0 R\n>>",
        "<<\n/Type /Pages\n/Kids \n[\n5 0 R\n9 0 R\n13 0 R\n]\n/Count 3\n>>",
        "(unused)",
        "<<\n/Type /ExtGState\n/SA true\n/ca 1.0\n/CA 1.0\n/AIS false\n/SMask /None>>",
        page(6, 8),
        first_stream,
        first_length,
        resources,
        page(10, 12),
        second_stream,
        second_length,
        resources,
        page(14, 16),
        first_stream,
        first_length,
        resources,
    });
    CHECK(patchy::pdf::apply_transparency_groups(dropped, lonely));
    std::vector<std::string> dropped_notices;
    const auto dropped_file = patchy::pdf::File::open(dropped, &dropped_notices);
    CHECK(dropped_file.has_value() && dropped_notices.empty());
    if (dropped_file.has_value()) {
      CHECK(dropped_file->pages().size() == 2);
    }
    CHECK(read_vectors(dropped).document.layers().size() == 1);
  }
}

// The export post-pass: Qt's one-Tj-per-glyph text, laid out the way QPdfWriter
// writes it (Flate content with an indirect /Length, a Type0 font with /W widths,
// a classic xref table), folds into one TJ run per baseline whose kerning numbers
// reproduce Qt's positions exactly, with the xref shifted to match.
void pdf_text_merge_folds_qt_glyph_runs_into_tj() {
  // Glyph 1 is 500 wide, 3 is 700, 4 (the space glyph) is 250: at size 10 that is 5,
  // 7 and 2.5 units. Qt placed the first line's glyphs at x = 0, 5, 12.5: the gap
  // after the space is 5 units wider than its advance (tracking), so the TJ must
  // carry -500 there. The second line sits on another baseline and stays its own
  // run; the lone glyph after a colour change stays a Tj. The ToUnicode map sends
  // the space glyph to U+0009 the way Qt's subset writer does.
  const std::string content =
      "q\nBT\n/F7 10 Tf 1 0 0 -1 0 0 Tm\n0 -8 Td <0001> Tj\n5 0 Td <0004> Tj\n7.5 0 Td <0003> Tj\n"
      "-12.5 -12 Td <0003> Tj\n7 0 Td <0001> Tj\n0 0 1 rg\n20 0 Td <0002> Tj\nET\nQ\n";
  const auto compressed = zlib_compress(content);
  const std::string to_unicode =
      "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n/CMapName /Adobe-Identity-UCS def\n"
      "1 begincodespacerange\n<0000> <FFFF>\nendcodespacerange\n3 beginbfrange\n<0001> <0001> <0061>\n"
      "<0002> <0003> [<0062> <0063> ]\n<0004> <0004> <0009>\nendbfrange\nendcmap\n"
      "CMapName currentdict /CMap defineresource pop\nend end\n";
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R"
      "/Resources<</Font<</F7 6 0 R>>>>>>",
      "<< /Length 5 0 R /Filter /FlateDecode >>\nstream\n" + as_text(compressed) + "\nendstream",
      std::to_string(compressed.size()),
      "<</Type/Font/Subtype/Type0/BaseFont/QSAAAA+Test/Encoding/Identity-H/DescendantFonts[7 0 R]"
      "/ToUnicode 8 0 R>>",
      "<</Type/Font/Subtype/CIDFontType2/BaseFont/Test/CIDSystemInfo<</Registry(Adobe)/Ordering(Identity)"
      "/Supplement 0>>/CIDToGIDMap/Identity/W [0 [750 500 600 700 250]]>>",
      "<</Length " + std::to_string(to_unicode.size()) + ">>\nstream\n" + to_unicode + "\nendstream",
  });

  auto merged = bytes;
  CHECK(patchy::pdf::merge_glyph_runs_in_qt_pdf(merged));
  CHECK(merged != bytes);

  // The rewritten file opens through the real offset path (no xref rebuild notice).
  std::vector<std::string> notices;
  auto file = patchy::pdf::File::open(merged, &notices);
  CHECK(file.has_value());
  CHECK(notices.empty());
  if (!file.has_value()) {
    return;
  }
  CHECK(file->pages().size() == 1);
  const auto& contents = file->get(file->pages().front().dict, "Contents");
  const auto decoded = file->stream_data(contents);
  CHECK(decoded.error.empty());
  const auto text = as_text(decoded.data);
  CHECK(text.find("0 -8 Td [<00010004> -500 <0003>] TJ") != text.npos);
  // Zero kerns concatenate into one string; the Td is relative to the previous RUN's
  // start (the line matrix stays there after a TJ), not to Qt's last glyph.
  CHECK(text.find("0 -12 Td [<00030001>] TJ") != text.npos);
  CHECK(text.find("27 0 Td <0002> Tj") != text.npos);
  CHECK(text.find("0 0 1 rg") != text.npos);
  CHECK(text.find("q\nBT\n/F7 10 Tf 1 0 0 -1 0 0 Tm\n") == 0);
  // The new stream replaced Qt's old bytes entirely: /Length covers the data and
  // "endstream" follows it directly, with no stale tail in between.
  {
    const auto merged_text = as_text(merged);
    const auto header_at = merged_text.find("<< /Length ");
    CHECK(header_at != std::string::npos);
    const std::size_t declared = static_cast<std::size_t>(std::atoi(merged_text.c_str() + header_at + 11));
    const auto stream_at = merged_text.find("stream\n", header_at) + 7;
    CHECK(merged_text.compare(stream_at + declared, 10, "\nendstream") == 0);
  }

  // The importer sees words instead of six letters, the first two being lines of one
  // paragraph, and the space glyph reads as a space: the pass rewrote the U+0009 destination
  // to U+0020 in place (same length, so no offset moved).
  const auto result = read_vectors(merged);
  // This page's text stands upside down, so the second line is the higher one.
  CHECK(panel_names(result) == (PanelNames{"b", "a c\nca"}));
  CHECK(as_text(merged).find("<0004> <0004> <0009>") == std::string::npos);
  CHECK(as_text(merged).find("<0004> <0004> <0020>") != std::string::npos);
  // Unfolded, the interpreter gathers the letters that touch (issue 778) and the layer
  // builder the rest of the line (issue 859), so both files read alike.
  const auto before = read_vectors(bytes);
  CHECK(panel_names(before) == panel_names(result));

  // A second pass finds nothing left to fold and leaves the bytes alone.
  auto again = merged;
  CHECK(!patchy::pdf::merge_glyph_runs_in_qt_pdf(again));
  CHECK(again == merged);
}

void pdf_vector_import_places_images_as_smart_objects() {
  const std::string samples({'\xFF', '\x00', '\x00', '\x00', '\xFF', '\x00', '\x00', '\x00', '\xFF', '\xFF',
                             '\xFF', '\xFF'});
  // A rotated placement, which is exactly what a plain pixel layer would lose.
  const std::string content = "q 0 40 -40 0 60 20 cm /Im0 Do Q\n";
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R"
      "/Resources<</XObject<</Im0 5 0 R>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      "<</Type/XObject/Subtype/Image/Width 2/Height 2/ColorSpace/DeviceRGB"
      "/BitsPerComponent 8/Length 12>>\nstream\n" + samples + "\nendstream",
  });

  const auto result = read_vectors(bytes);
  CHECK(result.image_layers == 1);
  CHECK(result.document.layers().size() == 1);
  if (result.document.layers().empty()) {
    return;
  }

  const auto& layer = result.document.layers()[0];
  CHECK(patchy::layer_is_smart_object(layer));
  CHECK(layer.metadata().at(patchy::kLayerMetadataPdfPendingImage) == "1");

  const auto placement = patchy::smart_object_placement_from_layer(layer);
  CHECK(placement.has_value());
  if (placement.has_value()) {
    CHECK(std::abs(placement->width - 2.0) < 1e-9);
    CHECK(std::abs(placement->height - 2.0) < 1e-9);
    // A rotated quad: the four corners are NOT an axis-aligned rectangle, which is
    // the whole reason images go in as smart objects.
    const bool axis_aligned = std::abs(placement->transform[0] - placement->transform[6]) < 1e-6 &&
                              std::abs(placement->transform[1] - placement->transform[3]) < 1e-6;
    CHECK(!axis_aligned);
  }

  // The bytes really are in the store, as a decodable PNG.
  const auto uuid = patchy::smart_object_source_uuid(layer);
  CHECK(!uuid.empty());
  const auto* source = result.document.metadata().smart_objects.find(uuid);
  CHECK(source != nullptr);
  if (source != nullptr && source->file_bytes != nullptr) {
    CHECK(source->filetype == "png ");
    const auto& png = *source->file_bytes;
    CHECK(png.size() > 8);
    // The PNG signature, so this is a real file and not a raw sample dump.
    CHECK(png[0] == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G');
  }

  // GitHub #828: the layer has the placed-layer record a PSD needs, so a save keeps the
  // smart object. Without it the file held the image's bytes with no layer using them,
  // which Photoshop refuses to open ("program error"), and the layer came back as pixels.
  const auto has_placed_block = [](const patchy::Layer& candidate) {
    const auto& blocks = candidate.unknown_psd_blocks();
    return std::any_of(blocks.begin(), blocks.end(),
                       [](const patchy::UnknownPsdBlock& block) { return block.key == "SoLd"; });
  };
  CHECK(has_placed_block(layer));
  const auto link_blocks = [](const std::vector<std::uint8_t>& psd) {
    const std::array<std::uint8_t, 8> key{'8', 'B', 'I', 'M', 'l', 'n', 'k', '2'};
    return std::search(psd.begin(), psd.end(), key.begin(), key.end()) != psd.end();
  };
  auto rendered = result.document;
  {
    // What the window's render pass leaves: pixels for the layer, the marker gone.
    auto* target = rendered.find_layer(layer.id());
    CHECK(target != nullptr);
    target->metadata().erase(patchy::kLayerMetadataPdfPendingImage);
    patchy::PixelBuffer pixels(40, 40, patchy::PixelFormat::rgba8());
    pixels.clear(180);
    target->set_pixels(std::move(pixels));
    target->set_bounds(patchy::Rect{20, 40, 40, 40});
  }
  const auto saved = patchy::psd::DocumentIo::write_layered_rgb8(rendered);
  CHECK(link_blocks(saved));
  const auto reopened = patchy::psd::DocumentIo::read(saved);
  CHECK(std::as_const(reopened).layers().size() == 1);
  if (std::as_const(reopened).layers().size() == 1) {
    const auto& again = std::as_const(reopened).layers()[0];
    CHECK(patchy::layer_is_smart_object(again));
    CHECK(patchy::smart_object_source_uuid(again) == uuid);
    CHECK(std::as_const(reopened).metadata().smart_objects.find(uuid) != nullptr);
    const auto placement_again = patchy::smart_object_placement_from_layer(again);
    CHECK(placement_again.has_value() && placement.has_value());
    if (placement_again.has_value() && placement.has_value()) {
      for (std::size_t corner = 0; corner < 8; ++corner) {
        CHECK(std::abs(placement_again->transform[corner] - placement->transform[corner]) < 1e-6);
      }
    }
  }
  // A smart object layer that has no placed record (as files this import made before
  // had) saves without the bytes nothing would point at, so the file still opens.
  auto bare = rendered;
  bare.find_layer(layer.id())->unknown_psd_blocks().clear();
  CHECK(!link_blocks(patchy::psd::DocumentIo::write_layered_rgb8(bare)));
}

void pdf_vector_import_keeps_jpeg_bytes_untranscoded() {
  // A DCTDecode image must reach the smart object as the file's own JPEG bytes.
  const std::string jpeg({'\xFF', '\xD8', '\xFF', '\xE0', '\x00', '\x10', 'J', 'F', 'I', 'F', '\x00', '\xFF',
                          '\xD9'});
  const std::string content = "q 40 0 0 20 10 30 cm /Im0 Do Q\n";
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R"
      "/Resources<</XObject<</Im0 5 0 R>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      "<</Type/XObject/Subtype/Image/Width 8/Height 8/ColorSpace/DeviceRGB/Filter/DCTDecode"
      "/BitsPerComponent 8/Length " + std::to_string(jpeg.size()) + ">>\nstream\n" + jpeg + "\nendstream",
  });

  const auto result = read_vectors(bytes);
  CHECK(result.image_layers == 1);
  if (result.document.layers().empty()) {
    return;
  }
  const auto uuid = patchy::smart_object_source_uuid(result.document.layers()[0]);
  const auto* source = result.document.metadata().smart_objects.find(uuid);
  CHECK(source != nullptr);
  if (source != nullptr && source->file_bytes != nullptr) {
    CHECK(source->filetype == "JPEG");
    // Byte-for-byte the PDF's own stream: nothing was decoded and re-encoded. The
    // comparison casts because char is signed here, so '\xFF' would otherwise never
    // equal the stored 255.
    const auto& stored = *source->file_bytes;
    CHECK(stored.size() == jpeg.size());
    CHECK(std::equal(stored.begin(), stored.end(), jpeg.begin(),
                     [](std::uint8_t left, char right) { return left == static_cast<std::uint8_t>(right); }));
  }
}

std::string to_hex(std::span<const std::uint8_t> bytes) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string text;
  for (const auto byte : bytes) {
    text.push_back(kDigits[(byte >> 4) & 0xF]);
    text.push_back(kDigits[byte & 0xF]);
  }
  return text;
}

void pdf_crypto_primitives_match_known_answers() {
  // Standard NIST/RFC test vectors, so a toolchain difference in the primitives is
  // caught here rather than surfacing as a decryption failure.
  CHECK(to_hex(patchy::pdf::md5(as_bytes("abc"))) == "900150983cd24fb0d6963f7d28e17f72");
  CHECK(to_hex(patchy::pdf::md5(as_bytes(""))) == "d41d8cd98f00b204e9800998ecf8427e");
  CHECK(to_hex(patchy::pdf::sha256(as_bytes("abc"))) ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(to_hex(patchy::pdf::sha384(as_bytes("abc"))) ==
        "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed"
        "8086072ba1e7cc2358baeca134c825a7");
  CHECK(to_hex(patchy::pdf::sha512(as_bytes("abc"))) ==
        "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
        "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");

  // RC4 vector from the historical test set: key "Key", plaintext "Plaintext".
  const std::string rc4_key = "Key";
  const auto rc4_out = patchy::pdf::rc4(
      std::span(reinterpret_cast<const std::uint8_t*>(rc4_key.data()), rc4_key.size()), as_bytes("Plaintext"));
  CHECK(to_hex(rc4_out) == "bbf316e8d940af0ad3");

  // AES-128-CBC round trip through the decryptor: FIPS-197 key with a known IV.
  const std::vector<std::uint8_t> aes_key = {0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
                                             0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c};
  // Ciphertext of one all-zero block under that key with an all-zero IV, then the
  // decrypt must return the zero block (verified against a reference implementation).
  const std::vector<std::uint8_t> iv_and_cipher = {
      // IV (16 zero bytes)
      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
      // AES-128(zero block) under the FIPS key
      0x7d, 0xf7, 0x6b, 0x0c, 0x1a, 0xb8, 0x99, 0xb3, 0x3e, 0x42, 0xf0, 0x47, 0xb9, 0x1b, 0x54, 0x6f};
  const auto decrypted = patchy::pdf::aes_cbc_decrypt(aes_key, iv_and_cipher, true, false);
  CHECK(decrypted.size() == 16);
  bool all_zero = decrypted.size() == 16;
  for (const auto byte : decrypted) {
    all_zero = all_zero && byte == 0;
  }
  CHECK(all_zero);
  // The same all-zero plaintext is not valid PKCS#7, so the padding path must
  // reject it instead of handing corrupted bytes to the content interpreter.
  CHECK(patchy::pdf::aes_cbc_decrypt(aes_key, iv_and_cipher).empty());
}

void pdf_decrypts_an_rc4_encrypted_document() {
  const auto bytes = encrypted_rc4_pdf_bytes();

  // Opened with the empty user password (the default), the file unlocks and its
  // content decrypts to real operators.
  auto file = patchy::pdf::File::open(bytes, nullptr, "");
  CHECK(file.has_value());
  if (!file.has_value()) {
    return;
  }
  CHECK(file->is_encrypted());
  CHECK(file->decryption_ok());
  CHECK(file->pages().size() == 1);
  if (file->pages().empty()) {
    return;
  }
  const auto content = file->stream_data(file->get(file->pages().front().dict, "Contents"));
  CHECK(content.error.empty());
  CHECK(as_text(content.data) == "0 0 1 rg 10 10 80 80 re f");

  // The editable importer builds the blue rectangle from the decrypted stream.
  patchy::pdf::VectorReadOptions options;
  const auto result = patchy::pdf::read_page_as_vectors(bytes, options);
  CHECK(result.document.layers().size() == 1);
  if (!result.document.layers().empty()) {
    const auto* shape = result.document.layers()[0].vector_shape();
    CHECK(shape != nullptr);
    if (shape != nullptr) {
      CHECK(shape->fill.color.blue == 255);
    }
  }
}

void verify_aes_encrypted_document(const std::vector<std::uint8_t>& bytes, std::string_view label) {
  auto locked = patchy::pdf::File::open(bytes, nullptr, "wrong-password");
  CHECK(locked.has_value());
  if (locked.has_value()) {
    CHECK(locked->is_encrypted());
    CHECK(!locked->decryption_ok());
  }

  const auto verify_password = [&](std::string_view password) {
    auto file = patchy::pdf::File::open(bytes, nullptr, password);
    CHECK(file.has_value());
    if (!file.has_value()) {
      return;
    }
    CHECK(file->is_encrypted());
    CHECK(file->decryption_ok());
    const std::string expected_catalog_label = std::string(label) + "-catalog";
    CHECK(file->get(file->catalog(), "FixtureLabel").string() == expected_catalog_label);
    CHECK(file->pages().size() == 1);
    if (file->pages().empty()) {
      return;
    }
    const auto& content_object = file->get(file->pages().front().dict, "Contents");
    CHECK(file->get(content_object, "FixtureLabel").string() == label);
    const auto content = file->stream_data(content_object);
    CHECK(content.error.empty());
    CHECK(as_text(content.data) == "0 0 1 rg 10 10 80 80 re f");
  };

  // Both password paths have distinct derivations in the standard security
  // handler, and real owner-locked PDFs commonly rely on the second one.
  verify_password("aes-user");
  verify_password("aes-owner");

  // A bad startxref forces full-file recovery. Recovery reads the catalog before
  // the encryption dictionary, so reopening its encrypted string proves cached
  // objects are reparsed once decryption is ready.
  auto rebuilt_bytes = bytes;
  auto rebuilt_text = std::string_view(reinterpret_cast<const char*>(rebuilt_bytes.data()), rebuilt_bytes.size());
  const auto marker = rebuilt_text.rfind("startxref\n");
  CHECK(marker != std::string_view::npos);
  if (marker != std::string_view::npos) {
    std::size_t digit = marker + std::string_view("startxref\n").size();
    while (digit < rebuilt_bytes.size() && rebuilt_bytes[digit] >= '0' && rebuilt_bytes[digit] <= '9') {
      rebuilt_bytes[digit++] = '9';
    }
    auto rebuilt = patchy::pdf::File::open(std::move(rebuilt_bytes), nullptr, "aes-user");
    CHECK(rebuilt.has_value());
    if (rebuilt.has_value()) {
      CHECK(rebuilt->decryption_ok());
      const std::string expected_catalog_label = std::string(label) + "-catalog";
      CHECK(rebuilt->get(rebuilt->catalog(), "FixtureLabel").string() == expected_catalog_label);
    }
  }

  patchy::pdf::VectorReadOptions options;
  options.password = "aes-user";
  const auto result = patchy::pdf::read_page_as_vectors(bytes, options);
  CHECK(result.document.layers().size() == 1);
  if (!result.document.layers().empty()) {
    const auto* shape = result.document.layers()[0].vector_shape();
    CHECK(shape != nullptr);
    if (shape != nullptr) {
      CHECK(shape->fill.color.blue == 255);
    }
  }

  options.password = "wrong-password";
  bool rejected_wrong_password = false;
  try {
    (void)patchy::pdf::read_page_as_vectors(bytes, options);
  } catch (const std::runtime_error& error) {
    rejected_wrong_password = std::string_view(error.what()) == "This PDF is password protected.";
  }
  CHECK(rejected_wrong_password);
}

void pdf_decrypts_an_aesv2_encrypted_document() {
  verify_aes_encrypted_document(encrypted_aesv2_pdf_bytes(), "aesv2");
}

void pdf_decrypts_an_aes256_encrypted_document() {
  verify_aes_encrypted_document(encrypted_aes256_pdf_bytes(), "aes256");
}

void pdf_rejects_an_unknown_crypt_filter() {
  auto bytes = encrypted_aesv2_pdf_bytes();
  auto text = std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  const auto method = text.find("AESV2");
  CHECK(method != std::string_view::npos);
  if (method == std::string_view::npos) {
    return;
  }
  constexpr std::string_view kUnknown = "Bogus2";
  for (std::size_t index = 0; index < kUnknown.size(); ++index) {
    bytes[method + index] = static_cast<std::uint8_t>(kUnknown[index]);
  }
  auto file = patchy::pdf::File::open(std::move(bytes), nullptr, "aes-user");
  CHECK(file.has_value());
  if (file.has_value()) {
    CHECK(!file->decryption_ok());
  }
}

void pdf_functions_evaluate_all_four_types() {
  // The functions live as objects in a small document so indirect /Length and
  // stream decoding run the same path real files use.
  const std::string calculator = "{ 2 copy lt { exch } if pop 0.5 mul }";
  std::vector<std::uint8_t> sampled_data = {0, 128, 255};  // a 3-sample ramp
  const std::string sampled_body(reinterpret_cast<const char*>(sampled_data.data()), sampled_data.size());
  auto file = patchy::pdf::File::open(
      build_pdf({
          "<</Type/Catalog/Pages 2 0 R>>",
          "<</Type/Pages/Kids[3 0 R]/Count 1>>",
          "<</Type/Page/Parent 2 0 R/MediaBox[0 0 10 10]>>",
          // Type 2: 0.2 -> 0.8 linearly.
          "<</FunctionType 2/Domain[0 1]/C0[0.2]/C1[0.8]/N 1>>",
          // Type 3: two type-2 halves, the second reversed by /Encode.
          "<</FunctionType 3/Domain[0 1]/Functions[4 0 R 4 0 R]/Bounds[0.5]/Encode[0 1 1 0]>>",
          // Type 0: 3 samples 0, 128, 255 over one input.
          "<</FunctionType 0/Domain[0 1]/Range[0 1]/Size[3]/BitsPerSample 8/Length 3>>\nstream\n" +
              sampled_body + "\nendstream",
          // Type 4: max(a, b) * 0.5 via copy/lt/if.
          "<</FunctionType 4/Domain[0 1 0 1]/Range[0 1]/Length " + std::to_string(calculator.size()) +
              ">>\nstream\n" + calculator + "\nendstream",
      }),
      nullptr);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return;
  }

  const auto object_at = [&](std::uint32_t number) { return file->object(patchy::pdf::Reference{number, 0}); };
  std::vector<double> outputs;

  const auto exponential = patchy::pdf::load_function(*file, object_at(4));
  CHECK(exponential != nullptr);
  if (exponential != nullptr) {
    const double half[1] = {0.5};
    exponential->evaluate(half, outputs);
    CHECK(outputs.size() == 1);
    CHECK(std::abs(outputs[0] - 0.5) < 1e-9);
    // Inputs clamp to /Domain before evaluation.
    const double outside[1] = {5.0};
    exponential->evaluate(outside, outputs);
    CHECK(std::abs(outputs[0] - 0.8) < 1e-9);
  }

  const auto stitching = patchy::pdf::load_function(*file, object_at(5));
  CHECK(stitching != nullptr);
  if (stitching != nullptr) {
    // First half runs forward (0.25 -> sub-t 0.5 -> 0.5), second half reversed.
    const double quarter[1] = {0.25};
    stitching->evaluate(quarter, outputs);
    CHECK(std::abs(outputs[0] - 0.5) < 1e-9);
    const double late[1] = {1.0};
    stitching->evaluate(late, outputs);
    CHECK(std::abs(outputs[0] - 0.2) < 1e-9);  // encode reversed: t=1 -> sub-t 0 -> C0
  }

  const auto sampled = patchy::pdf::load_function(*file, object_at(6));
  CHECK(sampled != nullptr);
  if (sampled != nullptr) {
    const double half[1] = {0.5};
    sampled->evaluate(half, outputs);
    CHECK(std::abs(outputs[0] - 128.0 / 255.0) < 1e-6);
    // Between samples the value interpolates linearly.
    const double quarter[1] = {0.25};
    sampled->evaluate(quarter, outputs);
    CHECK(std::abs(outputs[0] - 0.5 * 128.0 / 255.0) < 1e-6);
  }

  const auto calculated = patchy::pdf::load_function(*file, object_at(7));
  CHECK(calculated != nullptr);
  if (calculated != nullptr) {
    const double pair[2] = {0.3, 0.8};
    calculated->evaluate(pair, outputs);
    CHECK(outputs.size() == 1);
    CHECK(std::abs(outputs[0] - 0.4) < 1e-9);  // max(0.3, 0.8) * 0.5
    const double swapped[2] = {0.8, 0.3};
    calculated->evaluate(swapped, outputs);
    CHECK(std::abs(outputs[0] - 0.4) < 1e-9);
  }
}

void pdf_vector_import_converts_shadings_to_gradient_fills() {
  // An axial red-to-blue shading pattern filling a rectangle, plus a `sh` paint
  // inside a clip.
  const std::string content =
      "/Pattern cs /P0 scn 10 10 80 30 re f\n"
      "q 20 50 60 40 re W n /Sh0 sh Q\n";
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R"
      "/Resources<</Pattern<</P0 5 0 R>>/Shading<</Sh0 7 0 R>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      "<</PatternType 2/Matrix[1 0 0 1 0 0]/Shading 7 0 R>>",
      "<</FunctionType 2/Domain[0 1]/C0[1 0 0]/C1[0 0 1]/N 1>>",
      "<</ShadingType 2/ColorSpace/DeviceRGB/Coords[10 0 90 0]/Function 6 0 R/Extend[true true]>>",
  });

  const auto result = read_vectors(bytes);
  CHECK(!result.has_unmodelled_content);
  CHECK(result.document.layers().size() == 2);
  if (result.document.layers().size() != 2) {
    return;
  }

  const auto* filled = result.document.layers()[0].vector_shape();
  CHECK(filled != nullptr);
  if (filled != nullptr) {
    CHECK(filled->fill.kind == patchy::VectorFillKind::Gradient);
    const auto& gradient = filled->fill.gradient;
    CHECK(gradient.type == patchy::LayerStyleGradientType::Linear);
    // A linear two-colour ramp prunes back to its two endpoint stops.
    CHECK(gradient.color_stops.size() == 2);
    if (gradient.color_stops.size() == 2) {
      CHECK(gradient.color_stops.front().color.red == 255);
      CHECK(gradient.color_stops.front().color.blue == 0);
      CHECK(gradient.color_stops.back().color.blue == 255);
    }
    // The ramp runs left to right: a horizontal gradient is angle 0.
    CHECK(std::abs(gradient.angle_degrees) < 1e-3);
    CHECK(!gradient.align_with_layer);
    CHECK(gradient.smoothness == 0);
  }

  // The `sh` layer covers exactly its clip region with the same gradient.
  const auto* painted = result.document.layers()[1].vector_shape();
  CHECK(painted != nullptr);
  if (painted != nullptr) {
    CHECK(painted->fill.kind == patchy::VectorFillKind::Gradient);
    const auto bounds = painted->path.bounds();
    CHECK(bounds.has_value());
    if (bounds.has_value()) {
      CHECK(std::abs(bounds->left - 20.0) < 1e-6);
      CHECK(std::abs(bounds->right - 80.0) < 1e-6);
      // y 50..90 in PDF space is 10..50 down from the top of a 100-point page.
      CHECK(std::abs(bounds->top - 10.0) < 1e-6);
      CHECK(std::abs(bounds->bottom - 50.0) < 1e-6);
    }
  }
}

void pdf_vector_import_resolves_separation_tints() {
  // A Separation "Spot" over DeviceRGB whose tint transform makes orange.
  const std::string content = "/CS0 cs 1 sc 0 0 50 50 re f\n0.5 sc 0 50 50 50 re f\n";
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R"
      "/Resources<</ColorSpace<</CS0[/Separation /Spot /DeviceRGB 5 0 R]>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      // Tint 0 = white paper, tint 1 = full orange.
      "<</FunctionType 2/Domain[0 1]/C0[1 1 1]/C1[1 0.5 0]/N 1>>",
  });

  const auto result = read_vectors(bytes);
  CHECK(result.document.layers().size() == 2);
  if (result.document.layers().size() != 2) {
    return;
  }
  const auto* full = result.document.layers()[0].vector_shape();
  CHECK(full != nullptr);
  if (full != nullptr) {
    // Full tint is the real spot colour, not a grey approximation.
    CHECK(full->fill.color.red == 255);
    CHECK(std::abs(static_cast<int>(full->fill.color.green) - 128) <= 1);
    CHECK(full->fill.color.blue == 0);
  }
  const auto* half = result.document.layers()[1].vector_shape();
  CHECK(half != nullptr);
  if (half != nullptr) {
    // Half tint interpolates toward paper white.
    CHECK(half->fill.color.red == 255);
    CHECK(std::abs(static_cast<int>(half->fill.color.green) - 191) <= 1);
    CHECK(std::abs(static_cast<int>(half->fill.color.blue) - 128) <= 1);
  }
  // No grey-approximation notice: the tint transform did its job.
  for (const auto& text : result.notices) {
    CHECK(text.find("shade of grey") == std::string::npos);
  }
}

void pdf_vector_import_reports_what_it_cannot_model() {
  // A shading pattern fill: imported as a flat colour, and said so.
  const std::string content = "/Pattern cs /P0 scn 0 0 100 100 re f\n";
  const auto bytes = build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R"
      "/Resources<</Pattern<</P0 5 0 R>>>>>>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + content + "\nendstream",
      "<</PatternType 2/Shading<</ShadingType 2/ColorSpace/DeviceRGB>>>>",
  });
  const auto result = read_vectors(bytes);
  CHECK(result.has_unmodelled_content);
  CHECK(!result.notices.empty());
  bool mentioned = false;
  for (const auto& text : result.notices) {
    if (text.find("gradient") != std::string::npos) {
      mentioned = true;
    }
  }
  CHECK(mentioned);
}

void pdf_vector_import_refuses_what_it_must() {
  // An empty page has nothing to make editable, and saying so lets the caller offer
  // the rasterizing importer instead of producing a blank document.
  bool threw = false;
  try {
    (void)read_vectors(build_pdf({
        "<</Type/Catalog/Pages 2 0 R>>",
        "<</Type/Pages/Kids[3 0 R]/Count 1>>",
        "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]>>",
    }));
  } catch (const std::exception&) {
    threw = true;
  }
  CHECK(threw);

  // An out-of-range page index.
  threw = false;
  try {
    (void)read_vectors(two_page_pdf(), 9);
  } catch (const std::exception&) {
    threw = true;
  }
  CHECK(threw);

  // Not a PDF at all.
  threw = false;
  try {
    (void)read_vectors(bytes_of("this is not a pdf"));
  } catch (const std::exception&) {
    threw = true;
  }
  CHECK(threw);

  CHECK(patchy::pdf::sniff(as_bytes("%PDF-1.7\n")));
  CHECK(!patchy::pdf::sniff(as_bytes("GIF89a")));
  CHECK(patchy::pdf::page_count(two_page_pdf()) == 2);
}

void pdf_local_brochure_imports_as_editable_layers_if_available() {
  const auto path = patchy::test::local_format_fixture_path("pdf", "HoloVCS_C2_A4_Brochure.pdf");
  patchy::test::skip_unless_exists(path);
  std::ifstream stream(path, std::ios::binary);
  CHECK(stream.good());
  const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                                        std::istreambuf_iterator<char>());

  // 150 ppi, a realistic import setting.
  const auto result = read_vectors(bytes, 0, 150.0 / 72.0);

  // A4 at 150 ppi is about 1240 x 1754 pixels.
  CHECK(std::abs(result.document.width() - 1240) <= 2);
  CHECK(std::abs(result.document.height() - 1754) <= 2);
  CHECK(std::abs(result.document.print_settings().horizontal_ppi - 150.0) < 0.01);

  CHECK(result.shape_layers > 400);
  // Wrapped sentences are one layer each.
  CHECK(result.text_layers >= 30 && result.text_layers < 40);
  CHECK(result.image_layers == 2);

  // Every layer is a real editable object of the right kind, and the text ones say
  // what they say.
  int vector_shapes = 0;
  int text_layers = 0;
  int smart_objects = 0;
  bool saw_headline = false;
  for (const auto& layer : result.document.layers()) {
    if (patchy::layer_is_text(layer)) {
      ++text_layers;
      const auto& text = layer.metadata().at(patchy::kLayerMetadataText);
      if (text.find("HoloVCS") != std::string::npos) {
        saw_headline = true;
      }
      // Each carries a resolvable family and the pending-render marker.
      CHECK(!layer.metadata().at(patchy::kLayerMetadataTextFont).empty());
      CHECK(layer.metadata().contains(patchy::kLayerMetadataPdfPendingText));
    } else if (patchy::layer_is_smart_object(layer)) {
      ++smart_objects;
    } else if (patchy::layer_is_vector_shape(layer)) {
      ++vector_shapes;
      CHECK(layer.vector_shape() != nullptr);
    }
  }
  CHECK(saw_headline);
  CHECK(vector_shapes == result.shape_layers);
  CHECK(text_layers == result.text_layers);
  CHECK(smart_objects == result.image_layers);

  // Both images made it into the store with real bytes.
  for (const auto& layer : result.document.layers()) {
    if (!patchy::layer_is_smart_object(layer)) {
      continue;
    }
    const auto* source = result.document.metadata().smart_objects.find(patchy::smart_object_source_uuid(layer));
    CHECK(source != nullptr);
    if (source != nullptr) {
      CHECK(source->file_bytes != nullptr && !source->file_bytes->empty());
    }
  }
}


// --- formats/pdf_image_writer -------------------------------------------------

template <typename Call>
bool writer_call_throws(Call&& call) {
  try {
    call();
  } catch (const std::exception&) {
    return true;
  }
  return false;
}

std::vector<std::uint8_t> read_whole_file(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

// An image stream the reader hands back byte for byte: a fake JPEG. The writer never
// looks inside the bytes, and the file layer stops at an image codec, so stream_data
// returns exactly what went in. 0x0A / 0x0D inside prove the stream is binary safe.
patchy::pdf::ImageStream fake_jpeg_stream(int width, int height, std::uint8_t seed) {
  patchy::pdf::ImageStream image;
  image.width = width;
  image.height = height;
  image.filter = "DCTDecode";
  image.color_space = "/DeviceGray";
  image.bytes = {0xFF, 0xD8, seed, 0x0A, 0x0D, 0x00, 0x25, 0xFF, 0xD9};
  return image;
}

void pdf_image_writer_formats_numbers_without_a_locale() {
  using patchy::pdf::format_pdf_number;
  CHECK(format_pdf_number(0.0) == "0");
  CHECK(format_pdf_number(-0.0) == "0");
  CHECK(format_pdf_number(-0.00001) == "0");
  CHECK(format_pdf_number(144.0) == "144");
  CHECK(format_pdf_number(838.32) == "838.32");
  CHECK(format_pdf_number(0.5) == "0.5");
  CHECK(format_pdf_number(-12.25) == "-12.25");
  CHECK(format_pdf_number(1.00004) == "1");
  CHECK(format_pdf_number(1.00005) == "1.0001");
  CHECK(format_pdf_number(14400.0) == "14400");
  CHECK(format_pdf_number(0.0625) == "0.0625");
}

// Pages, sizes, image dictionaries, and the stream bytes all come back through the
// reader, which shares no code with the writer.
void pdf_image_writer_round_trips_through_the_reader() {
  std::filesystem::create_directories("test-artifacts");
  const std::filesystem::path path = "test-artifacts/pdf_image_writer_round_trip.pdf";
  std::filesystem::remove(path);
  {
    patchy::pdf::ImageWriter writer(path);
    patchy::pdf::ImagePage first;
    first.width_points = 144.0;
    first.height_points = 72.5;
    first.image = fake_jpeg_stream(600, 300, 0x11);
    writer.add_page(first);

    patchy::pdf::ImagePage second;
    second.width_points = 72.0;
    second.height_points = 144.0;
    second.image = fake_jpeg_stream(300, 600, 0x22);
    second.image.color_space = "/DeviceRGB";
    second.image.decode = "[1 0 1 0 1 0]";
    patchy::pdf::ImageStream mask;
    mask.width = 300;
    mask.height = 600;
    mask.filter = "DCTDecode";
    mask.bytes = {0xFF, 0xD8, 0x33, 0xFF, 0xD9};
    second.soft_mask = mask;
    writer.add_page(second);
    CHECK(writer.page_count() == 2);
    writer.finish();
  }
  CHECK(std::filesystem::exists(path));

  std::vector<std::string> notices;
  auto file = patchy::pdf::File::open(read_whole_file(path), &notices);
  CHECK(file.has_value());
  if (!file.has_value()) {
    return;
  }
  // A clean file: nothing had to be repaired or rebuilt.
  CHECK(notices.empty());
  CHECK(file->version() == "1.7");
  CHECK(file->pages().size() == 2);
  if (file->pages().size() != 2) {
    return;
  }
  const auto& first = file->pages()[0];
  CHECK(std::abs(first.media_box[2] - 144.0) < 1e-9);
  CHECK(std::abs(first.media_box[3] - 72.5) < 1e-9);
  const auto& first_image = file->get(file->get(first.resources, "XObject"), "Im0");
  CHECK(first_image.is_stream());
  CHECK(file->get(first_image, "Width").integer() == 600);
  CHECK(file->get(first_image, "Height").integer() == 300);
  CHECK(file->get(first_image, "ColorSpace").name() == "DeviceGray");
  CHECK(file->get(first_image, "BitsPerComponent").integer() == 8);
  CHECK(file->get(first_image, "SMask").is_null());
  const auto first_data = file->stream_data(first_image);
  CHECK(first_data.image_codec == patchy::pdf::FilterKind::Dct);
  CHECK(first_data.data == fake_jpeg_stream(600, 300, 0x11).bytes);
  const auto content = file->stream_data(file->get(first.dict, "Contents"));
  CHECK(as_text(content.data) == "q 144 0 0 72.5 0 0 cm /Im0 Do Q\n");

  const auto& second = file->pages()[1];
  CHECK(std::abs(second.media_box[2] - 72.0) < 1e-9);
  CHECK(std::abs(second.media_box[3] - 144.0) < 1e-9);
  const auto& second_image = file->get(file->get(second.resources, "XObject"), "Im0");
  CHECK(file->get(second_image, "ColorSpace").name() == "DeviceRGB");
  CHECK(file->numbers(file->get(second_image, "Decode")).size() == 6);
  CHECK(file->stream_data(second_image).data == fake_jpeg_stream(300, 600, 0x22).bytes);
  const auto& soft_mask = file->get(second_image, "SMask");
  CHECK(soft_mask.is_stream());
  CHECK(file->get(soft_mask, "ColorSpace").name() == "DeviceGray");
  CHECK(file->get(soft_mask, "Width").integer() == 300);
  CHECK((file->stream_data(soft_mask).data == std::vector<std::uint8_t>{0xFF, 0xD8, 0x33, 0xFF, 0xD9}));

  // Deterministic: the same pages give the same bytes (no dates, no ids).
  const std::filesystem::path again = "test-artifacts/pdf_image_writer_round_trip_again.pdf";
  {
    patchy::pdf::ImageWriter writer(again);
    patchy::pdf::ImagePage page;
    page.width_points = 10.0;
    page.height_points = 10.0;
    page.image = fake_jpeg_stream(4, 4, 0x44);
    writer.add_page(page);
    writer.finish();
  }
  const auto once = read_whole_file(again);
  {
    patchy::pdf::ImageWriter writer(again);
    patchy::pdf::ImagePage page;
    page.width_points = 10.0;
    page.height_points = 10.0;
    page.image = fake_jpeg_stream(4, 4, 0x44);
    writer.add_page(page);
    writer.finish();
  }
  CHECK(once == read_whole_file(again));
}

// A Flate gray image with the PNG Up predictor, the form the exporter writes for
// lossless pages, imports through the editable reader as one image layer.
void pdf_image_writer_flate_page_imports_as_an_image() {
  std::filesystem::create_directories("test-artifacts");
  const std::filesystem::path path = "test-artifacts/pdf_image_writer_flate.pdf";
  constexpr int kWidth = 8;
  constexpr int kHeight = 4;
  // Rows of Up-filtered gray: the first row literal, every later row all zero deltas.
  std::vector<std::uint8_t> filtered;
  for (int y = 0; y < kHeight; ++y) {
    filtered.push_back(2);
    for (int x = 0; x < kWidth; ++x) {
      filtered.push_back(y == 0 ? static_cast<std::uint8_t>(x * 30) : 0);
    }
  }
  mz_ulong bound = mz_compressBound(static_cast<mz_ulong>(filtered.size()));
  std::vector<std::uint8_t> compressed(bound);
  CHECK(mz_compress(compressed.data(), &bound, filtered.data(), static_cast<mz_ulong>(filtered.size())) == MZ_OK);
  compressed.resize(bound);
  {
    patchy::pdf::ImageWriter writer(path);
    patchy::pdf::ImagePage page;
    page.width_points = 80.0;
    page.height_points = 40.0;
    page.image.width = kWidth;
    page.image.height = kHeight;
    page.image.filter = "FlateDecode";
    page.image.decode_parms = "<< /Predictor 12 /Colors 1 /BitsPerComponent 8 /Columns 8 >>";
    page.image.color_space = "/DeviceGray";
    page.image.bytes = compressed;
    writer.add_page(page);
    writer.finish();
  }
  const auto bytes = read_whole_file(path);
  auto file = patchy::pdf::File::open(bytes, nullptr);
  CHECK(file.has_value());
  if (file.has_value() && file->pages().size() == 1) {
    const auto& image = file->get(file->get(file->pages()[0].resources, "XObject"), "Im0");
    const auto data = file->stream_data(image);
    CHECK(data.error.empty());
    CHECK(data.data.size() == static_cast<std::size_t>(kWidth * kHeight));
    if (data.data.size() == static_cast<std::size_t>(kWidth * kHeight)) {
      CHECK(data.data[3] == 90);                // first row literal
      CHECK(data.data[kWidth * 3 + 3] == 90);   // and carried down by the predictor
    }
  }
  patchy::pdf::VectorReadOptions options;
  const auto result = patchy::pdf::read_page_as_vectors(bytes, options);
  CHECK(result.image_layers == 1);
  CHECK(result.document.width() == 80);
  CHECK(result.document.height() == 40);
}

// The number of entries in `dir`: a stray temporary shows up as one too many.
std::size_t directory_entry_count(const std::filesystem::path& dir) {
  return static_cast<std::size_t>(
      std::distance(std::filesystem::directory_iterator(dir), std::filesystem::directory_iterator()));
}

void pdf_image_writer_removes_unfinished_files_and_refuses_bad_pages() {
  const std::filesystem::path dir = "test-artifacts/pdf_image_writer_unfinished";
  patchy::test::remove_test_scratch_tree(dir);
  std::filesystem::create_directories(dir);
  const auto path = dir / "unfinished.pdf";
  {
    patchy::pdf::ImageWriter writer(path);
    patchy::pdf::ImagePage page;
    page.width_points = 10.0;
    page.height_points = 10.0;
    page.image = fake_jpeg_stream(4, 4, 0x55);
    writer.add_page(page);
    // The pages stream into a temporary beside the destination, never the destination.
    CHECK(!std::filesystem::exists(path));
    CHECK(directory_entry_count(dir) == 1U);
    // No finish(): a cancelled or failed export must not leave half a file behind.
  }
  CHECK(!std::filesystem::exists(path));
  CHECK(directory_entry_count(dir) == 0U);
  {
    patchy::pdf::ImageWriter writer(path);
    writer.abort();
    writer.abort();
    CHECK(!std::filesystem::exists(path));
  }
  {
    patchy::pdf::ImageWriter writer(path);
    patchy::pdf::ImagePage page;
    page.width_points = 10.0;
    page.height_points = 10.0;
    page.image = fake_jpeg_stream(4, 4, 0x66);
    page.image.color_space.clear();  // only JPXDecode may omit it
    CHECK(writer_call_throws([&] { writer.add_page(page); }));
    page.image.filter = "JPXDecode";
    writer.add_page(page);
    page.image.bytes.clear();
    CHECK(writer_call_throws([&] { writer.add_page(page); }));
    page = {};
    CHECK(writer_call_throws([&] { writer.add_page(page); }));
  }
  {
    patchy::pdf::ImageWriter writer(path);
    CHECK(writer_call_throws([&] { writer.finish(); }));  // no pages
  }
  CHECK(!std::filesystem::exists(path));
  CHECK(directory_entry_count(dir) == 0U);
  // A directory that does not exist cannot be opened.
  CHECK(writer_call_throws([&] { patchy::pdf::ImageWriter(std::filesystem::path("test-artifacts/no-such-dir/x.pdf")); }));
}

// AGENTS.md "Never truncate a user's file in place": an export that is abandoned,
// aborted, or fails on a bad page leaves the file already at the destination byte for
// byte, and a finished one replaces it with no temporary left behind.
void pdf_image_writer_keeps_existing_file_until_finished() {
  const std::filesystem::path dir = "test-artifacts/pdf_image_writer_keeps_existing";
  patchy::test::remove_test_scratch_tree(dir);
  std::filesystem::create_directories(dir);
  const auto path = dir / "existing.pdf";
  const auto write_one_page = [&](std::uint8_t seed) {
    patchy::pdf::ImageWriter writer(path);
    patchy::pdf::ImagePage page;
    page.width_points = 10.0;
    page.height_points = 10.0;
    page.image = fake_jpeg_stream(4, 4, seed);
    writer.add_page(page);
    writer.finish();
  };
  write_one_page(0x10);
  const auto original = read_whole_file(path);
  CHECK(!original.empty());
  {
    patchy::pdf::ImageWriter writer(path);
    patchy::pdf::ImagePage page;
    page.width_points = 10.0;
    page.height_points = 10.0;
    page.image = fake_jpeg_stream(4, 4, 0x20);
    writer.add_page(page);
    CHECK(read_whole_file(path) == original);
  }
  CHECK(read_whole_file(path) == original);
  {
    patchy::pdf::ImageWriter writer(path);
    writer.abort();
  }
  CHECK(read_whole_file(path) == original);
  {
    patchy::pdf::ImageWriter writer(path);
    patchy::pdf::ImagePage bad;  // no image: add_page throws, as a failed encode would
    CHECK(writer_call_throws([&] { writer.add_page(bad); }));
  }
  CHECK(read_whole_file(path) == original);
  CHECK(directory_entry_count(dir) == 1U);
  write_one_page(0x30);
  const auto replaced = read_whole_file(path);
  CHECK(replaced != original);
  CHECK(replaced.size() == original.size());
  CHECK(directory_entry_count(dir) == 1U);
}

// AGENTS.md: every file-writing entry point gets a Unicode-path test.
void pdf_image_writer_writes_unicode_paths() {
  const auto dir = patchy::test::unicode_artifact_dir(u8"pdf-image-writer");
  for (const auto stem : patchy::test::kUnicodePathStems) {
    auto path = dir / patchy::test::unicode_path_piece(stem);
    path += ".pdf";
    {
      patchy::pdf::ImageWriter writer(path);
      patchy::pdf::ImagePage page;
      page.width_points = 20.0;
      page.height_points = 30.0;
      page.image = fake_jpeg_stream(2, 3, 0x77);
      writer.add_page(page);
      writer.finish();
    }
    CHECK(std::filesystem::exists(path));
    auto file = patchy::pdf::File::open(read_whole_file(path), nullptr);
    CHECK(file.has_value() && file->pages().size() == 1);
  }
  // An unfinished file under a Unicode name is removed by the same path it was made by,
  // and a finished file already there keeps its bytes.
  auto abandoned = dir / patchy::test::unicode_path_piece(patchy::test::kUnicodeCombinedStem);
  abandoned += ".pdf";
  std::vector<std::filesystem::path> expected;
  for (const auto stem : patchy::test::kUnicodePathStems) {
    auto path = dir / patchy::test::unicode_path_piece(stem);
    path += ".pdf";
    expected.push_back(path);
  }
  {
    patchy::pdf::ImageWriter writer(abandoned);
    CHECK(!std::filesystem::exists(abandoned));
  }
  CHECK(!std::filesystem::exists(abandoned));
  const auto first_bytes = read_whole_file(expected.front());
  {
    patchy::pdf::ImageWriter writer(expected.front());
  }
  CHECK(read_whole_file(expected.front()) == first_bytes);
  CHECK(patchy::test::directory_holds_only(dir, expected));
}


// --- PageReader, the page probe, and pass-through capture -----------------------

// Stream bytes with an end-of-line pair and a NUL inside. The array's own size gives the
// length: a std::string built from the literal alone would stop at the NUL.
std::string fake_scan_text() {
  static constexpr char kBytes[] = "\xFF\xD8" "scan-bytes\n\r\x00with binary" "\xFF\xD9";
  return std::string(kBytes, sizeof(kBytes) - 1);
}

// A page that is one image. `image_dict_extra` adds entries to the image XObject,
// `content` is the page content, `page_extra` adds page entries (/Rotate, /Annots).
// The image bytes are a fake JPEG: nothing on this path decodes them.
std::vector<std::uint8_t> image_page_pdf(std::string_view filter, std::string_view color_space,
                                         std::string_view content, std::string_view page_extra = {},
                                         std::string_view image_dict_extra = {}) {
  const std::string image_data = fake_scan_text();
  std::string image = "<</Type/XObject/Subtype/Image/Width 300/Height 400/BitsPerComponent 8";
  if (!color_space.empty()) {
    image += "/ColorSpace" + std::string(color_space);
  }
  image += "/Filter/" + std::string(filter) + std::string(image_dict_extra) + "/Length " +
           std::to_string(image_data.size()) + ">>\nstream\n" + image_data + "\nendstream";
  return build_pdf({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 150 200]/Resources<</XObject<</Im0 5 0 R>>/Font<</F1 6 0 R>>>>"
      "/Contents 4 0 R" + std::string(page_extra) + ">>",
      "<</Length " + std::to_string(content.size()) + ">>\nstream\n" + std::string(content) + "\nendstream",
      image,
      "<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>",
      // A 1-component ICC "profile" and a soft mask, for the variants that point at them.
      "<</N 1/Length 12>>\nstream\nfake-profile\nendstream",
      "<</Type/XObject/Subtype/Image/Width 2/Height 2/ColorSpace/DeviceGray/BitsPerComponent 8/Length 4>>\n"
      "stream\nabcd\nendstream",
  });
}

std::vector<std::uint8_t> fake_scan_bytes() {
  return bytes_of(fake_scan_text());
}

void pdf_page_reader_matches_single_page_reads() {
  const auto bytes = two_page_pdf();
  const patchy::pdf::PageReader reader(bytes);
  CHECK(reader.page_count() == 2);
  for (int page = 0; page < 2; ++page) {
    patchy::pdf::VectorReadOptions options;
    options.page = page;
    options.pixels_per_point = 2.0;
    const auto once = patchy::pdf::read_page_as_vectors(bytes, options);
    const auto shared = reader.read_page(options);
    CHECK(once.document.width() == shared.document.width());
    CHECK(once.document.height() == shared.document.height());
    CHECK(once.document.layers().size() == shared.document.layers().size());
    CHECK(once.shape_layers == shared.shape_layers);
    CHECK(once.notices == shared.notices);
  }
  // Reading a page twice from one reader gives the same thing: the caches hold no state
  // a second read trips over.
  patchy::pdf::VectorReadOptions options;
  CHECK(reader.read_page(options).shape_layers == reader.read_page(options).shape_layers);
  options.page = 9;
  CHECK(writer_call_throws([&] { (void)reader.read_page(options); }));
  CHECK(reader.probe_page(9).images == 0);  // out of range probes as empty, never throws
  CHECK(writer_call_throws([] { patchy::pdf::PageReader not_a_pdf(bytes_of("plain text")); }));
}

// The shape of the reference scan: a rotated page, an image placed a little larger than
// the page, a background rectangle under it. The probe sees one image and hands back
// everything an export needs to repeat it byte for byte.
void pdf_probe_captures_a_full_page_scan() {
  const auto bytes =
      image_page_pdf("DCTDecode", "/DeviceGray", "1 1 1 rg 0 0 150 200 re f q 150.72 0 0 200.48 -0.36 -0.24 cm /Im0 Do Q",
                     "/Rotate 270");
  const patchy::pdf::PageReader reader(bytes);
  const auto probe = reader.probe_page(0);
  CHECK(probe.images == 1);
  CHECK(probe.painted_paths == 0);  // the rectangle is under the image: not content
  CHECK(probe.undecodable_images == 0);
  CHECK(!probe.only_undecodable_images());
  CHECK(probe.source_page != nullptr);
  if (probe.source_page == nullptr) {
    return;
  }
  const auto& source = *probe.source_page;
  CHECK(source.filter == "DCTDecode");
  CHECK(source.color_space == "/DeviceGray");
  CHECK(source.image_width == 300 && source.image_height == 400);
  CHECK(source.bits_per_component == 8);
  CHECK(source.rotate == 270);
  CHECK(std::abs(source.page_width_points - 150.0) < 1e-9);
  CHECK(std::abs(source.page_height_points - 200.0) < 1e-9);
  CHECK(std::abs(source.image_matrix[0] - 150.72) < 1e-6);
  CHECK(std::abs(source.image_matrix[1]) < 1e-6);
  CHECK(std::abs(source.image_matrix[2]) < 1e-6);
  CHECK(std::abs(source.image_matrix[3] - 200.48) < 1e-6);
  CHECK(std::abs(source.image_matrix[4] + 0.36) < 1e-6);
  CHECK(std::abs(source.image_matrix[5] + 0.24) < 1e-6);
  CHECK(source.image_bytes != nullptr && *source.image_bytes == fake_scan_bytes());
  CHECK(!source.composite_hash_valid);  // the importer owns the pixels and stamps the hash

  // A crop box moves the origin: the matrix is relative to the crop corner.
  const auto cropped = image_page_pdf("DCTDecode", "/DeviceRGB", "q 100 0 0 150 20 30 cm /Im0 Do Q",
                                      "/CropBox[20 30 120 180]");
  const auto cropped_probe = patchy::pdf::PageReader(cropped).probe_page(0);
  CHECK(cropped_probe.source_page != nullptr);
  if (cropped_probe.source_page != nullptr) {
    CHECK(cropped_probe.source_page->color_space == "/DeviceRGB");
    CHECK(std::abs(cropped_probe.source_page->page_width_points - 100.0) < 1e-9);
    CHECK(std::abs(cropped_probe.source_page->image_matrix[4]) < 1e-6);
    CHECK(std::abs(cropped_probe.source_page->image_matrix[5]) < 1e-6);
  }

  // An ICC-based image keeps its profile; JPEG 2000 may have no colour space at all.
  const auto icc = patchy::pdf::PageReader(image_page_pdf("DCTDecode", "[/ICCBased 7 0 R]",
                                                          "q 150 0 0 200 0 0 cm /Im0 Do Q"))
                       .probe_page(0);
  CHECK(icc.source_page != nullptr);
  if (icc.source_page != nullptr) {
    CHECK(icc.source_page->icc_components == 1);
    CHECK(icc.source_page->icc_profile != nullptr && as_text(*icc.source_page->icc_profile) == "fake-profile");
  }
  const auto jpx = patchy::pdf::PageReader(image_page_pdf("JPXDecode", "", "q 150 0 0 200 0 0 cm /Im0 Do Q"))
                       .probe_page(0);
  CHECK(jpx.source_page != nullptr && jpx.source_page->filter == "JPXDecode" &&
        jpx.source_page->color_space.empty());
  // A codec the editable reader cannot decode, covering the page: this is what sends a
  // scanned page to the flatten path instead of importing it "editable" and empty.
  CHECK(jpx.undecodable_images == 1);
  CHECK(jpx.only_undecodable_images());
  CHECK(jpx.undecodable_coverage > 0.99);
}

// Everything that must NOT pass through: the export would silently lose it.
void pdf_probe_refuses_pages_that_are_more_than_one_image() {
  const auto probe_of = [](const std::vector<std::uint8_t>& bytes) {
    return patchy::pdf::PageReader(bytes).probe_page(0);
  };
  const std::string cover = "q 150 0 0 200 0 0 cm /Im0 Do Q";
  // Something painted over the image.
  const auto with_rect = probe_of(image_page_pdf("DCTDecode", "/DeviceGray", cover + " 1 0 0 rg 10 10 20 20 re f"));
  CHECK(with_rect.source_page == nullptr && with_rect.painted_paths == 1);
  const auto with_text = probe_of(image_page_pdf("DCTDecode", "/DeviceGray", cover + " BT /F1 12 Tf 10 10 Td (Hi) Tj ET"));
  CHECK(with_text.source_page == nullptr && with_text.text_runs == 1);
  // Invisible text (an OCR layer, render mode 3) changes nothing anyone can see.
  const auto with_ocr =
      probe_of(image_page_pdf("DCTDecode", "/DeviceGray", cover + " BT 3 Tr /F1 12 Tf 10 10 Td (Hi) Tj ET"));
  CHECK(with_ocr.source_page != nullptr);
  // An image that does not cover the page, a transparent one, a masked one, a clipped one.
  CHECK(probe_of(image_page_pdf("DCTDecode", "/DeviceGray", "q 100 0 0 200 0 0 cm /Im0 Do Q")).source_page == nullptr);
  CHECK(probe_of(image_page_pdf("DCTDecode", "/DeviceGray", cover, "", "/SMask 8 0 R")).source_page == nullptr);
  CHECK(probe_of(image_page_pdf("JPXDecode", "", cover, "", "/SMaskInData 1")).source_page == nullptr);
  CHECK(probe_of(image_page_pdf("DCTDecode", "/DeviceGray", "10 10 50 50 re W n " + cover)).source_page == nullptr);
  // A clip that is the whole page is what most producers write, and hides nothing.
  CHECK(probe_of(image_page_pdf("DCTDecode", "/DeviceGray", "0 0 150 200 re W n " + cover)).source_page != nullptr);
  // Colour spaces the writer does not reproduce, and codecs it does not carry.
  CHECK(probe_of(image_page_pdf("DCTDecode", "/DeviceCMYK", cover)).source_page == nullptr);
  CHECK(probe_of(image_page_pdf("DCTDecode", "[/Indexed/DeviceRGB 1 <000000ffffff>]", cover)).source_page == nullptr);
  const auto ccitt = probe_of(image_page_pdf("CCITTFaxDecode", "/DeviceGray", cover));
  CHECK(ccitt.source_page == nullptr);
  CHECK(ccitt.only_undecodable_images());  // still a scan: it flattens
  // Annotations are reported so an importer that draws them can refuse.
  CHECK(probe_of(image_page_pdf("DCTDecode", "/DeviceGray", cover, "/Annots[6 0 R]")).has_annotations);
  CHECK(!probe_of(image_page_pdf("DCTDecode", "/DeviceGray", cover)).has_annotations);
  // Two images.
  CHECK(probe_of(image_page_pdf("DCTDecode", "/DeviceGray", cover + " q 10 0 0 10 5 5 cm /Im0 Do Q")).source_page ==
        nullptr);
}

// /Rotate, a carried placement matrix, and one shared ICC profile for every page.
// Scan a Book to PDF's Black and White pages: one bit per pixel, DeviceGray.
void pdf_image_writer_one_bit_pages() {
  std::filesystem::create_directories("test-artifacts");
  const std::filesystem::path path = "test-artifacts/pdf_image_writer_one_bit.pdf";
  {
    patchy::pdf::ImageWriter writer(path);
    for (int index = 0; index < 2; ++index) {
      patchy::pdf::ImagePage page;
      page.width_points = 432.0;  // 6 x 9 inches
      page.height_points = 648.0;
      page.image.width = 10;
      page.image.height = 3;
      page.image.bits_per_component = 1;
      page.image.color_space = "/DeviceGray";
      // Two bytes per row (10 bits, padded): white, then a black first pixel.
      page.image.bytes = {0xFF, 0xC0, 0x7F, 0xC0, 0xFF, 0xC0};
      writer.add_page(page);
    }
    writer.finish();
  }
  const auto bytes = read_whole_file(path);
  const std::string text = as_text(bytes);
  CHECK(text.find("/BitsPerComponent 1") != std::string::npos);
  CHECK(text.find("/ColorSpace /DeviceGray") != std::string::npos);
  CHECK(text.find("/MediaBox [0 0 432 648]") != std::string::npos);
  auto file = patchy::pdf::File::open(bytes, nullptr);
  CHECK(file.has_value() && file->pages().size() == 2);
}

void pdf_image_writer_repeats_rotation_placement_and_profile() {
  std::filesystem::create_directories("test-artifacts");
  const std::filesystem::path path = "test-artifacts/pdf_image_writer_source_page.pdf";
  const auto profile = std::make_shared<const std::vector<std::uint8_t>>(bytes_of("fake-profile"));
  {
    patchy::pdf::ImageWriter writer(path);
    for (int index = 0; index < 3; ++index) {
      patchy::pdf::ImagePage page;
      page.width_points = 150.0;
      page.height_points = 200.0;
      page.rotate = 270;
      page.image_matrix = std::array<double, 6>{150.72, 0.0, 0.0, 200.48, -0.36, -0.24};
      page.image = fake_jpeg_stream(300, 400, static_cast<std::uint8_t>(index));
      page.image.color_space.clear();
      page.image.icc_profile = profile;
      page.image.icc_components = 1;
      writer.add_page(page);
    }
    patchy::pdf::ImagePage bad;
    bad.width_points = 10.0;
    bad.height_points = 10.0;
    bad.image = fake_jpeg_stream(4, 4, 9);
    bad.rotate = 45;
    CHECK(writer_call_throws([&] { writer.add_page(bad); }));
    writer.finish();
  }
  const auto bytes = read_whole_file(path);
  // One profile object for three pages.
  const std::string text = as_text(bytes);
  std::size_t profiles = 0;
  for (std::size_t at = text.find("fake-profile"); at != std::string::npos; at = text.find("fake-profile", at + 1)) {
    ++profiles;
  }
  CHECK(profiles == 1);

  auto file = patchy::pdf::File::open(bytes, nullptr);
  CHECK(file.has_value() && file->pages().size() == 3);
  if (!file.has_value() || file->pages().size() != 3) {
    return;
  }
  const auto& page = file->pages()[2];
  CHECK(page.rotate == 270);
  const auto content = file->stream_data(file->get(page.dict, "Contents"));
  CHECK(as_text(content.data) == "q 150.72 0 0 200.48 -0.36 -0.24 cm /Im0 Do Q\n");
  // And the probe reads the written page back into the same description: a second
  // generation passes through as well as the first.
  const auto probe = patchy::pdf::PageReader(bytes).probe_page(2);
  CHECK(probe.source_page != nullptr);
  if (probe.source_page != nullptr) {
    CHECK(probe.source_page->rotate == 270);
    CHECK(probe.source_page->icc_components == 1);
    CHECK(std::abs(probe.source_page->image_matrix[4] + 0.36) < 1e-6);
    CHECK(*probe.source_page->image_bytes == fake_jpeg_stream(300, 400, 2).bytes);
  }
}

void pdf_pixel_hash_tells_changed_bytes_apart() {
  std::vector<std::uint8_t> bytes(1003);
  for (std::size_t index = 0; index < bytes.size(); ++index) {
    bytes[index] = static_cast<std::uint8_t>(index * 7U);
  }
  const auto base = patchy::hash_pixel_bytes(bytes);
  CHECK(base == patchy::hash_pixel_bytes(bytes));
  CHECK(base != patchy::hash_pixel_bytes(bytes, 1));
  for (const std::size_t at : {std::size_t{0}, std::size_t{500}, std::size_t{1000}, std::size_t{1002}}) {
    auto changed = bytes;
    changed[at] ^= 1U;
    CHECK(patchy::hash_pixel_bytes(changed) != base);
  }
  auto shorter = bytes;
  shorter.pop_back();
  CHECK(patchy::hash_pixel_bytes(shorter) != base);
  CHECK(patchy::hash_pixel_bytes({}) == patchy::hash_pixel_bytes({}));
}

}  // namespace

// Invisible text in the image writer (pdf_hidden_text_tests.cpp), gathered here so the
// suite's group list needs no new entry.
std::vector<patchy::test::TestCase> pdf_hidden_text_tests();
// A PDF's embedded images read on their own (pdf_images_tests.cpp), gathered the same way.
std::vector<patchy::test::TestCase> pdf_images_tests();

std::vector<patchy::test::TestCase> pdf_tests() {
  auto hidden_text = pdf_hidden_text_tests();
  auto images = pdf_images_tests();
  std::vector<patchy::test::TestCase> tests{
      {"pdf_lexer_reads_every_object_type", pdf_lexer_reads_every_object_type},
      {"pdf_lexer_survives_damaged_input", pdf_lexer_survives_damaged_input},
      {"pdf_filters_decode_every_supported_codec", pdf_filters_decode_every_supported_codec},
      {"pdf_png_predictor_undoes_row_filters", pdf_png_predictor_undoes_row_filters},
      {"pdf_png_predictor_rounds_sub_byte_pixels_up_and_keeps_a_partial_row",
       pdf_png_predictor_rounds_sub_byte_pixels_up_and_keeps_a_partial_row},
      {"illustrator_file_kinds_are_told_apart", illustrator_file_kinds_are_told_apart},
      {"pdf_file_reads_pages_and_inherited_attributes", pdf_file_reads_pages_and_inherited_attributes},
      {"pdf_file_rebuilds_a_damaged_cross_reference_table", pdf_file_rebuilds_a_damaged_cross_reference_table},
      {"pdf_file_recovers_a_wrong_stream_length", pdf_file_recovers_a_wrong_stream_length},
      {"pdf_file_recovers_pages_when_a_stale_offset_rebuilds_the_table",
       pdf_file_recovers_pages_when_a_stale_offset_rebuilds_the_table},
      {"pdf_file_resolves_object_streams", pdf_file_resolves_object_streams},
      {"pdf_font_names_split_subset_tags_and_styles", pdf_font_names_split_subset_tags_and_styles},
      {"pdf_font_names_drop_monotype_markers", pdf_font_names_drop_monotype_markers},
      {"pdf_glyph_names_map_to_unicode", pdf_glyph_names_map_to_unicode},
      {"pdf_to_unicode_cmap_reads_chars_and_ranges", pdf_to_unicode_cmap_reads_chars_and_ranges},
      {"pdf_simple_font_encodings_decode_text", pdf_simple_font_encodings_decode_text},
      {"pdf_composite_font_reads_two_byte_codes_and_w_widths", pdf_composite_font_reads_two_byte_codes_and_w_widths},
      {"pdf_local_real_documents_parse_if_available", pdf_local_real_documents_parse_if_available},
      {"pdf_local_real_document_fonts_decode_if_available", pdf_local_real_document_fonts_decode_if_available},
      {"pdf_page_transform_flips_and_rotates", pdf_page_transform_flips_and_rotates},
      {"pdf_interpreter_builds_paths_with_colors_and_winding", pdf_interpreter_builds_paths_with_colors_and_winding},
      {"pdf_interpreter_tracks_graphics_state_and_clipping", pdf_interpreter_tracks_graphics_state_and_clipping},
      {"pdf_interpreter_converts_color_spaces", pdf_interpreter_converts_color_spaces},
      {"pdf_interpreter_extracts_text_runs_with_position", pdf_interpreter_extracts_text_runs_with_position},
      {"pdf_interpreter_applies_kerning_and_spacing_to_text", pdf_interpreter_applies_kerning_and_spacing_to_text},
      {"pdf_interpreter_joins_letter_by_letter_text_into_one_run",
       pdf_interpreter_joins_letter_by_letter_text_into_one_run},
      {"pdf_interpreter_ignores_line_end_codes_in_simple_fonts", pdf_interpreter_ignores_line_end_codes_in_simple_fonts},
      {"pdf_unmapped_font_notices_merge_into_one", pdf_unmapped_font_notices_merge_into_one},
      {"pdf_interpreter_splits_text_runs_at_gaps_and_style_changes",
       pdf_interpreter_splits_text_runs_at_gaps_and_style_changes},
      {"pdf_interpreter_announces_transparency_groups", pdf_interpreter_announces_transparency_groups},
      {"pdf_interpreter_recurses_into_form_xobjects", pdf_interpreter_recurses_into_form_xobjects},
      {"pdf_interpreter_reads_images_and_ext_gstate", pdf_interpreter_reads_images_and_ext_gstate},
      {"pdf_interpreter_survives_damaged_content", pdf_interpreter_survives_damaged_content},
      {"pdf_interpreter_joins_letters_at_other_heights_as_steps",
       pdf_interpreter_joins_letters_at_other_heights_as_steps},
      {"pdf_vector_import_leaves_out_clips_that_cut_nothing", pdf_vector_import_leaves_out_clips_that_cut_nothing},
      {"pdf_vector_import_joins_a_line_across_fonts_and_clips", pdf_vector_import_joins_a_line_across_fonts_and_clips},
      {"pdf_vector_import_joins_even_lines_into_a_paragraph", pdf_vector_import_joins_even_lines_into_a_paragraph},
      {"pdf_vector_import_joins_centered_and_right_aligned_lines",
       pdf_vector_import_joins_centered_and_right_aligned_lines},
      {"pdf_vector_import_lists_text_from_the_top_of_the_page", pdf_vector_import_lists_text_from_the_top_of_the_page},
      {"pdf_local_writer_document_reads_as_paragraphs_if_available",
       pdf_local_writer_document_reads_as_paragraphs_if_available},
      {"pdf_local_word_paragraphs_keep_their_alignment_if_available",
       pdf_local_word_paragraphs_keep_their_alignment_if_available},
      {"pdf_local_stamp_text_keeps_the_files_baselines_if_available",
       pdf_local_stamp_text_keeps_the_files_baselines_if_available},
      {"pdf_local_brochure_interprets_to_shapes_and_text_if_available", pdf_local_brochure_interprets_to_shapes_and_text_if_available},
      {"pdf_vector_import_grayscale_and_white_background", pdf_vector_import_grayscale_and_white_background},
      {"pdf_vector_import_builds_shape_layers", pdf_vector_import_builds_shape_layers},
      {"pdf_vector_import_applies_nonzero_holes", pdf_vector_import_applies_nonzero_holes},
      {"pdf_vector_import_fills_outlines_written_counter_first",
       pdf_vector_import_fills_outlines_written_counter_first},
      {"pdf_vector_import_puts_group_blend_modes_on_layers_and_folders",
       pdf_vector_import_puts_group_blend_modes_on_layers_and_folders},
      {"pdf_vector_import_scales_dashes_with_the_page", pdf_vector_import_scales_dashes_with_the_page},
      {"pdf_vector_import_gradients_blend_as_written_and_radials_keep_their_size",
       pdf_vector_import_gradients_blend_as_written_and_radials_keep_their_size},
      {"pdf_interpreter_converts_cmyk_through_profiles", pdf_interpreter_converts_cmyk_through_profiles},
      {"pdf_vector_import_keeps_blend_modes_inside_isolated_groups",
       pdf_vector_import_keeps_blend_modes_inside_isolated_groups},
      {"pdf_interpreter_asks_a_resolver_about_unmapped_text", pdf_interpreter_asks_a_resolver_about_unmapped_text},
      {"pdf_interpreter_places_vertical_text_glyph_by_glyph", pdf_interpreter_places_vertical_text_glyph_by_glyph},
      {"pdf_interpreter_brackets_soft_masks", pdf_interpreter_brackets_soft_masks},
      {"pdf_vector_import_turns_soft_masks_into_layer_masks", pdf_vector_import_turns_soft_masks_into_layer_masks},
      {"pdf_vector_import_applies_stroke_opacity_once", pdf_vector_import_applies_stroke_opacity_once},
      {"illustrator_local_presets_classify_and_read_if_available",
       illustrator_local_presets_classify_and_read_if_available},
      {"pdf_vector_import_builds_editable_text_layers", pdf_vector_import_builds_editable_text_layers},
      {"pdf_text_merge_folds_qt_glyph_runs_into_tj", pdf_text_merge_folds_qt_glyph_runs_into_tj},
      {"pdf_transparency_groups_turn_group_pages_into_forms", pdf_transparency_groups_turn_group_pages_into_forms},
      {"pdf_vector_import_places_images_as_smart_objects", pdf_vector_import_places_images_as_smart_objects},
      {"pdf_vector_import_keeps_jpeg_bytes_untranscoded", pdf_vector_import_keeps_jpeg_bytes_untranscoded},
      {"pdf_crypto_primitives_match_known_answers", pdf_crypto_primitives_match_known_answers},
      {"pdf_decrypts_an_rc4_encrypted_document", pdf_decrypts_an_rc4_encrypted_document},
      {"pdf_decrypts_an_aesv2_encrypted_document", pdf_decrypts_an_aesv2_encrypted_document},
      {"pdf_decrypts_an_aes256_encrypted_document", pdf_decrypts_an_aes256_encrypted_document},
      {"pdf_rejects_an_unknown_crypt_filter", pdf_rejects_an_unknown_crypt_filter},
      {"pdf_functions_evaluate_all_four_types", pdf_functions_evaluate_all_four_types},
      {"pdf_vector_import_converts_shadings_to_gradient_fills", pdf_vector_import_converts_shadings_to_gradient_fills},
      {"pdf_vector_import_resolves_separation_tints", pdf_vector_import_resolves_separation_tints},
      {"pdf_vector_import_reports_what_it_cannot_model", pdf_vector_import_reports_what_it_cannot_model},
      {"pdf_vector_import_refuses_what_it_must", pdf_vector_import_refuses_what_it_must},
      {"pdf_local_brochure_imports_as_editable_layers_if_available", pdf_local_brochure_imports_as_editable_layers_if_available},
      {"pdf_image_writer_formats_numbers_without_a_locale", pdf_image_writer_formats_numbers_without_a_locale},
      {"pdf_image_writer_round_trips_through_the_reader", pdf_image_writer_round_trips_through_the_reader},
      {"pdf_image_writer_flate_page_imports_as_an_image", pdf_image_writer_flate_page_imports_as_an_image},
      {"pdf_image_writer_removes_unfinished_files_and_refuses_bad_pages", pdf_image_writer_removes_unfinished_files_and_refuses_bad_pages},
      {"pdf_image_writer_keeps_existing_file_until_finished", pdf_image_writer_keeps_existing_file_until_finished},
      {"pdf_image_writer_writes_unicode_paths", pdf_image_writer_writes_unicode_paths},
      {"pdf_page_reader_matches_single_page_reads", pdf_page_reader_matches_single_page_reads},
      {"pdf_probe_captures_a_full_page_scan", pdf_probe_captures_a_full_page_scan},
      {"pdf_probe_refuses_pages_that_are_more_than_one_image", pdf_probe_refuses_pages_that_are_more_than_one_image},
      {"pdf_image_writer_repeats_rotation_placement_and_profile", pdf_image_writer_repeats_rotation_placement_and_profile},
      {"pdf_image_writer_one_bit_pages", pdf_image_writer_one_bit_pages},
      {"pdf_pixel_hash_tells_changed_bytes_apart", pdf_pixel_hash_tells_changed_bytes_apart},
  };
  tests.insert(tests.end(), std::make_move_iterator(hidden_text.begin()), std::make_move_iterator(hidden_text.end()));
  tests.insert(tests.end(), std::make_move_iterator(images.begin()), std::make_move_iterator(images.end()));
  return tests;
}
