#pragma once

#include <cstdint>
#include <span>
#include <vector>

// What an .ai file holds (docs/pdf-import-illustrator.md, "Illustrator .ai files"). Qt-free.
//
// Illustrator 9 and later write .ai as a PDF file: the page is the artwork when "Create
// PDF Compatible File" was on at save time (the default), and a page of text that says so
// when it was off. Illustrator 8 and older wrote PostScript. Patchy reads only the first
// kind, as the PDF it is; Illustrator's own private data is never read.

namespace patchy::formats {

enum class IllustratorFileKind {
  // A PDF whose page is the artwork: opens like any PDF. Also what a PDF this could not
  // look into is called (encrypted, damaged), so the PDF reader gives its own verdict.
  Pdf,
  // A PDF whose page is only the note that the file was saved without PDF content.
  PdfWithoutContent,
  // "%!PS-Adobe": Illustrator 8 or older, or an EPS under the .ai name.
  PostScript,
  // Neither: some other file named .ai.
  Other,
};

// The verdict the first bytes of the file allow: PostScript, Other, or Pdf for anything
// with a PDF header (its page still unread). Enough to turn PostScript away without
// reading the whole file.
[[nodiscard]] IllustratorFileKind classify_illustrator_file_head(std::span<const std::uint8_t> head) noexcept;

// The whole verdict. For a PDF this looks at the first page: the shape Illustrator gives the
// page that stands in for artwork (one text-only form, drawn once or tiled, on a page with
// Illustrator's /PieceInfo entry), or failing that the words of its English note, "saved
// without PDF Content". Takes the bytes by value because the PDF parser owns its file.
[[nodiscard]] IllustratorFileKind classify_illustrator_file(std::vector<std::uint8_t> bytes);

}  // namespace patchy::formats
