#pragma once

// The open fonts Patchy can download (GitHub issue 844, docs/open-fonts.md): the Google Fonts
// families' names, file addresses, sizes, checksums and licenses, read from a list built into
// Patchy (src/ui/open-fonts/catalog.tsv, written by scripts/dev/make-open-font-catalog.py). The
// list itself never contacts a server.
//
// Binding rules: "Missing fonts and font downloads" in docs/legal-constraints-scanning.md. A font
// is found by its name only, a download is one whole unmodified file from this list's addresses,
// and nothing downloads without the user's click.

#include "ui/object_selection_model_download.hpp"

#include <QString>
#include <QUrl>

#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui::open_fonts {

// Persisted by its id ("ofl", "apache", "ufl") in a downloaded font's record.
enum class License { ofl, apache, ufl };

[[nodiscard]] QString license_id(License license);
[[nodiscard]] std::optional<License> license_from_id(const QString& id);
// The short tag a row shows ("OFL"), and the license's own name. Names, never translated.
[[nodiscard]] QString license_tag(License license);
[[nodiscard]] QString license_name(License license);

struct CatalogFamily {
  QString family;
  License license{License::ofl};
  QString folder;  // the family's folder name, also its folder in Patchy's font store ("inter")
  DownloadableModelFile license_file;
  std::vector<DownloadableModelFile> fonts;
  QStringList other_names;

  [[nodiscard]] qint64 font_bytes() const;
};

// Every family of the built-in list; empty in a build without it (the web version).
[[nodiscard]] const std::vector<CatalogFamily>& catalog();
// Reads the list's text; lines it does not understand are skipped with the family they belong to.
[[nodiscard]] std::vector<CatalogFamily> parse_catalog(const QByteArray& text);

// The family a document's font name asks for: by name or other name, compared the way the
// substitute table compares names (letters and digits only), then once more without the name's
// trailing face words ("Montserrat-SemiBold"). nullptr when the list has none.
[[nodiscard]] const CatalogFamily* find_family(const QString& name);

// Open families that can stand in for a font the list does not have (docs/open-fonts.md,
// "Stand-ins"), closest first. Read from a second built-in list (src/ui/open-fonts/stand-ins.tsv)
// by the font's name alone; it holds names and the closeness, never a width, a size or a spacing.
// The name is looked up as it is, then without its face words, then without the maker's and format
// marks at its end ("HelveticaNeueLTStd-Bd" finds "Helvetica Neue LT").
struct StandIn {
  QString family;    // a name of the catalog
  int closeness{0};  // 0: the same drawing; larger is further
};
[[nodiscard]] std::vector<StandIn> stand_ins(const QString& name);
// FontMatch (the user-facing name of this lookup) knows the font: the list has its name, with stand-ins
// or, for a name alone on its line, with nothing close enough to offer. Looked up like stand_ins.
[[nodiscard]] bool font_match_knows(const QString& name);
// Reads that list's text: a name, then pairs of a family and its closeness, tab separated; a name alone
// has no pairs (known, nothing close).
[[nodiscard]] std::vector<std::pair<QString, std::vector<StandIn>>> parse_stand_ins(const QByteArray& text);

// Tests: replaces the list (an empty vector brings the built-in one back).
void set_catalog_for_testing(std::vector<CatalogFamily> families);
// The same for the stand-ins, as the list's text (empty brings the built-in list back).
void set_stand_ins_for_testing(const QByteArray& text);

}  // namespace patchy::ui::open_fonts
