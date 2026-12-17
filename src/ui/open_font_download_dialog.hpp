#pragma once

// The Download Fonts window (docs/open-fonts.md): what would be downloaded, with its size and
// license, the progress, and afterwards what was added, as one list. Nothing is fetched before its
// Download button is clicked.

#include "ui/open_font_catalog.hpp"
#include "ui/object_selection_model_download.hpp"

#include <QString>

#include <functional>
#include <vector>

class QWidget;

namespace patchy::ui {

struct OpenFontOffer {
  open_fonts::CatalogFamily family;
  QString reason;  // why it is offered, already translated; may be empty
};

// Runs the window and returns how many families were added to Patchy.
int run_open_font_download_dialog(QWidget* parent, const std::vector<OpenFontOffer>& offers);

// What to tell the user about a failed download, translated; empty for none.
[[nodiscard]] QString font_download_failure_text(ModelDownloadFailure failure);

// Opens a file, folder or web address with the system's program for it (QDesktopServices).
// Tests replace it; an empty function brings the real one back.
using OpenFontLinkOpener = std::function<bool(const class QUrl&)>;
void set_open_font_link_opener_for_testing(OpenFontLinkOpener opener);
// Opens it; returns what to tell the user when that failed, else empty.
[[nodiscard]] QString open_font_link_problem(const class QUrl& url);

}  // namespace patchy::ui
