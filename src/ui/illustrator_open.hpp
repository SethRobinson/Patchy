#pragma once

#include <QString>

// Opening Illustrator .ai files (docs/pdf-import-illustrator.md, "Illustrator .ai files"). An .ai
// from Illustrator 9 or later is a PDF and opens through every PDF route
// (opens_as_pdf_extension, pdf_import.hpp); this is the check that turns the other two
// kinds away with a message of their own before the PDF viewer or Import PDF sees them.

namespace patchy::ui {

// Empty when `path` is not named .ai, or is an .ai Patchy opens as the PDF it is (or some
// other file altogether, which the open path sorts out by its content). Otherwise why it
// cannot be opened, translated: saved without PDF content, or PostScript from Illustrator
// 8 or older. Reads the file, so the last answer is kept: one open asks several times.
// Any thread.
[[nodiscard]] QString unreadable_illustrator_file_reason(const QString& path);

// True for a file named .ai that is neither a PDF nor PostScript (a PNG someone renamed):
// it stays off the PDF routes that open a dialog or the viewer first, and opens by its
// content like any other misnamed file. Shares the kept answer above.
[[nodiscard]] bool illustrator_name_on_other_content(const QString& path);

}  // namespace patchy::ui
