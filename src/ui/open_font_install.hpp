#pragma once

// Installs a downloaded open font family for the user's other programs (docs/open-fonts.md,
// "Install for all apps"). It runs only for the families of one click on Download Fonts with the
// window's "Also install for all apps" box ticked, and copies the files Patchy's own store holds,
// unchanged, into the current user's font folder. No administrator rights and nothing for other
// users of the computer. Limits: "Missing fonts and font downloads" in
// docs/legal-constraints-scanning.md.

#include "ui/open_font_catalog.hpp"

#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

namespace patchy::ui::open_fonts {

enum class InstallState {
  none,               // not asked for
  installed,          // at least one file was copied
  already_installed,  // every file was there already, byte for byte
  failed,
};

enum class InstallFailure {
  none,
  name_taken,      // a different file with the same name (or the same system entry) is there: never replaced
  disk,            // the copy could not be read or written
  not_registered,  // the file is in place, but the system did not take it
};

struct FontInstallResult {
  InstallState state{InstallState::none};
  InstallFailure failure{InstallFailure::none};
  QString error;  // English diagnostic
};

// Where a family is installed and what tells the system about it. Tests give a scratch folder and
// their own steps, so no test ever writes to the real font folder or the registry.
struct FontInstallTarget {
  QString folder;  // the current user's font folder
  // Called for every file of a family before anything is copied. `title` names the file's faces
  // ("Lobster Regular (TrueType)"). True when the system entry of that name already belongs to
  // another file, which is then left alone. May be empty.
  std::function<bool(const QString& path, const QString& title)> entry_taken;
  // Called for every file that is in place, also one that was there already: makes the system
  // list it (Windows: the per-user registry value and this session's font table). Returns an
  // English diagnostic, empty when it worked. May be empty.
  std::function<QString(const QString& path, const QString& title)> register_file;
  // Called once after a run that copied a file (Windows: a font change broadcast that never waits
  // for another program; Linux: fc-cache when there is one). May be empty.
  std::function<void()> announce;
};

// The target in use: the one a test set, else this computer's. Nullopt when Patchy cannot install
// here: the web version, a Snap sandbox, and the offscreen platform (the test suites and
// --headless), which must never reach the real font folder by itself.
[[nodiscard]] std::optional<FontInstallTarget> font_install_target();
void set_font_install_target_for_testing(std::optional<FontInstallTarget> target);

// Installs the family's font files from Patchy's own store. Nothing is copied when any of its
// files would replace a different one. A copy that fails takes this run's copies with it; a file
// the system refuses goes with those after it, and the ones it took before stay installed.
[[nodiscard]] FontInstallResult install_open_font_family(const CatalogFamily& family);

// Tells the system once that fonts were added (see FontInstallTarget::announce).
void announce_font_installs();

}  // namespace patchy::ui::open_fonts
