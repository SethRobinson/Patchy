#pragma once

// Metadata shared by theme packages (theme.json) and script packages (script.json,
// a script's "// @" header lines): dotted version numbers, the comparison an install
// makes against what is installed, and the author's home page address
// (docs/scripting-packages.md, docs/theme-files.md).

#include <QString>
#include <QUrl>

#include <functional>

class QLabel;

namespace patchy::ui {

// "1", "1.2", "1.20.3": one to four groups of one to four digits.
[[nodiscard]] bool is_dotted_version(const QString& text);

// True when `minimum` (dotted digits) names a Patchy newer than this build; false for
// an empty or malformed value.
[[nodiscard]] bool patchy_older_than(const QString& minimum);

// How an incoming version relates to the installed one. Unknown when either is missing
// or not dotted digits: the install dialog then shows both as given and claims neither.
enum class PackageVersionOrder { Newer, Same, Older, Unknown };
[[nodiscard]] PackageVersionOrder compare_package_versions(const QString& installed, const QString& incoming);

// The author's home page from a header line or a "homepage" key: a valid http or https
// address with a host; an invalid QUrl for anything else (javascript:, file:, ftp:,
// relative text, spaces in the host).
[[nodiscard]] QUrl homepage_url(const QString& text);

// Shows `format` (a translated "by %1") in `label` with the author name as a link to
// `homepage` when it is valid, else as plain text. The name, the address and the format
// are escaped: nothing from a script or package reaches the label as markup. The link
// opens in the user's browser (QDesktopServices) and the label's tooltip is the address.
// An empty `author` clears and hides the label.
void set_author_link_label(QLabel& label, const QString& format, const QString& author, const QUrl& homepage);

// Test seam: when set, a clicked author link calls `opener` instead of the browser.
void set_author_link_opener_for_testing(std::function<void(const QUrl&)> opener);

}  // namespace patchy::ui
