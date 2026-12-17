#pragma once

// The Google Fonts letter index on the user's computer (GitHub issue 844, docs/open-fonts.md, "The
// index"): the optional download Find Matching Font searches for fonts that are not installed. It
// is fetched whole, only when the user asks, and never changed afterwards. Searching it sends
// nothing anywhere.
//
// Binding rules: "Font matching" and "Missing fonts and font downloads" in
// docs/legal-constraints-scanning.md. Only Find Matching Font and its script call use this.

#include "core/font_match_index.hpp"
#include "ui/font_matcher.hpp"
#include "ui/object_selection_model_download.hpp"

#include <QByteArray>
#include <QString>
#include <QUrl>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace patchy::ui {

// The index and its license texts, from the font-index-1 release of Patchy.
[[nodiscard]] const std::vector<DownloadableModelFile>& open_font_index_files();
[[nodiscard]] qint64 open_font_index_bytes();
// <app local data>/font-index; PATCHY_FONT_INDEX_DIR in the environment replaces it.
[[nodiscard]] QString open_font_index_folder();
// True when the index and its licenses are there with their sizes (the download checked the
// checksums). One without the other is an unfinished download, which the next one completes.
[[nodiscard]] bool open_font_index_present();
// The license texts saved with the index, else the address they are published at.
[[nodiscard]] QUrl open_font_index_license_url();
// Deletes exactly the index's files, then the folder when that empties it.
bool delete_open_font_index(QString* error);

class OpenFontIndex {
public:
  // Null with an English `error` when the file is absent or not a whole index.
  [[nodiscard]] static std::shared_ptr<const OpenFontIndex> load(QString* error = nullptr);
  [[nodiscard]] static std::shared_ptr<const OpenFontIndex> from_bytes(QByteArray bytes, QString* error = nullptr);

  [[nodiscard]] const patchy::FontIndexHeader& header() const noexcept { return header_; }

  // Ranks the index's styles for the request. The styles among the request's `faces` are left out:
  // those are installed and drawn exactly instead (run_font_match).
  // `progress` and `pump` as run_font_match. An outcome without candidates and without an error
  // when the text holds characters the index has no pictures of.
  [[nodiscard]] FontMatchOutcome match(const FontMatchRequest& request, const std::atomic<bool>& cancel,
                                       const std::function<void(int, int)>& progress = {},
                                       const std::function<void()>& pump = {}) const;
  // The typed text in each of match()'s candidates, `height` pixels high and cropped to its ink;
  // empty for an installed font among them.
  [[nodiscard]] std::vector<std::optional<patchy::FontMatchInk>> draw(const std::vector<FontMatchCandidate>& candidates,
                                                                      const QString& text, int height) const;

private:
  OpenFontIndex() = default;
  [[nodiscard]] std::vector<std::uint8_t> raw_block(std::size_t index) const;  // empty when damaged

  QByteArray bytes_;
  patchy::FontIndexHeader header_;
};

// Both rankings as one list, best first, at most `max_results`, of which the best `keep_installed`
// installed ones are never crowded out.
[[nodiscard]] FontMatchOutcome merge_font_matches(FontMatchOutcome installed, FontMatchOutcome open, int max_results,
                                                  int keep_installed = 0);

// Tests: other files to download (empty brings the real ones back).
void set_open_font_index_files_for_testing(std::vector<DownloadableModelFile> files);

}  // namespace patchy::ui
