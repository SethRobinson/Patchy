// Install Script from URL / File: the plan, the comparison with what is installed, and
// the write (docs/scripting-packages.md).

#include "ui/script_install.hpp"

#include "formats/zip_entry_reader.hpp"
#include "support/atomic_file_write.hpp"
#include "support/random_uuid.hpp"
#include "ui/qt_paths.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLocale>
#include <QSet>
#include <QStringDecoder>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <stdexcept>
#include <system_error>

namespace patchy::ui {

namespace {

[[nodiscard]] QString tr_install(const char* text) { return QCoreApplication::translate("ScriptInstall", text); }

constexpr QLatin1StringView kStagingPrefix{".patchy-install-"};
constexpr QLatin1StringView kReplacedPrefix{".patchy-replaced-"};

[[nodiscard]] ScriptInstallInspection inspection_error(const QString& message) {
  ScriptInstallInspection result;
  result.error = message;
  return result;
}

// Strict UTF-8 without NUL bytes: a script is text. nullopt for anything else.
[[nodiscard]] std::optional<QString> script_text(const QByteArray& bytes) {
  if (bytes.contains('\0')) {
    return std::nullopt;
  }
  QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
  QString text = decoder(bytes);
  if (decoder.hasError()) {
    return std::nullopt;
  }
  if (text.startsWith(QChar(0xFEFF))) {
    text.remove(0, 1);
  }
  return text;
}

// A GitHub page or another HTML page where a script was expected.
[[nodiscard]] bool looks_like_html(const QString& text) {
  const auto start = text.left(512).trimmed().toLower();
  return start.startsWith(QStringLiteral("<!doctype html")) || start.startsWith(QStringLiteral("<html")) ||
         start.startsWith(QStringLiteral("<head")) || start.startsWith(QStringLiteral("<body"));
}

[[nodiscard]] bool is_js_path(const QString& path) {
  return path.endsWith(QStringLiteral(".js"), Qt::CaseInsensitive);
}

[[nodiscard]] QString base_name_of(const QString& file_name) {
  const auto name = file_name.section(QLatin1Char('/'), -1);
  const auto dot = name.lastIndexOf(QLatin1Char('.'));
  return dot > 0 ? name.left(dot) : name;
}

// Archive files a zip tool adds on its own: macOS's resource forks and Finder state.
[[nodiscard]] bool is_archive_clutter(const QString& path) {
  return path.startsWith(QStringLiteral("__MACOSX/")) || path == QStringLiteral(".DS_Store") ||
         path.endsWith(QStringLiteral("/.DS_Store"));
}

[[nodiscard]] ScriptInstallScript script_entry(const QString& path, const QString& text) {
  ScriptInstallScript script;
  script.path = path;
  script.meta = parse_script_metadata(text);
  script.display_name = script.meta.name.isEmpty() ? base_name_of(path) : script.meta.name;
  return script;
}

ScriptInstallInspection inspect_raw_script(const QByteArray& bytes, const QString& name_hint, const QString& source,
                                           const PackageArchiveLimits& limits) {
  if (bytes.size() > limits.max_entry_bytes) {
    return inspection_error(tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "The script is larger than 16 MB.")));
  }
  const auto text = script_text(bytes);
  if (!text) {
    return inspection_error(
        tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "This is not a script or a script package.")));
  }
  if (looks_like_html(*text)) {
    return inspection_error(tr_install(QT_TRANSLATE_NOOP(
        "ScriptInstall", "This address returned a web page, not a script. Use the raw link to the file.")));
  }
  if (text->trimmed().isEmpty()) {
    return inspection_error(tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "The script is empty.")));
  }
  ScriptInstallPlan plan;
  plan.kind = ScriptInstallKind::Script;
  plan.source = source;
  auto script = script_entry(QString(), *text);
  auto stem = sanitize_script_install_name(is_js_path(name_hint) ? base_name_of(name_hint) : QString());
  if (stem.isEmpty()) {
    stem = sanitize_script_install_name(script.meta.name);
  }
  if (stem.isEmpty()) {
    stem = QStringLiteral("script");
  }
  plan.install_name = stem + QStringLiteral(".js");
  plan.display_name = script.meta.name.isEmpty() ? stem : script.meta.name;
  plan.info.version = script.meta.version;
  plan.info.author = script.meta.author;
  plan.info.homepage = script.meta.homepage;
  plan.info.description = script.meta.description;
  plan.info.min_patchy_version = script.meta.min_patchy_version;
  plan.warnings = script.meta.warnings;
  plan.files.push_back({plan.install_name, bytes});
  plan.total_bytes = bytes.size();
  plan.scripts.push_back(std::move(script));
  return {std::move(plan), {}};
}

ScriptInstallInspection inspect_package(const QByteArray& zip, const QString& name_hint, const QString& source,
                                        const PackageArchiveLimits& limits) {
  if (zip.size() > limits.max_package_bytes) {
    return inspection_error(
        tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "The script package is larger than 64 MB.")));
  }
  static constexpr formats::ZipReaderMessages kMessages{
      QT_TRANSLATE_NOOP("ScriptInstall", "The script package is not a readable zip file."),
      QT_TRANSLATE_NOOP("ScriptInstall",
                        "The script package is past the package limits (64 MB in all, 16 MB a file, 2048 files)."),
      QT_TRANSLATE_NOOP("ScriptInstall", "The script package uses encryption or a compression method Patchy cannot read."),
      QT_TRANSLATE_NOOP("ScriptInstall", "A file in the script package is damaged."),
  };
  // Relative path (inside the package, before the top-folder rule) to bytes.
  std::map<QString, QByteArray> entries;
  try {
    formats::ZipEntryReader reader(
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(zip.constData()),
                                      static_cast<std::size_t>(zip.size())),
        kMessages,
        formats::ZipReaderLimits{static_cast<std::uint64_t>(limits.max_entry_bytes),
                                 static_cast<std::uint64_t>(limits.max_total_bytes),
                                 static_cast<std::size_t>(limits.max_entries)});
    const auto names = reader.entry_names();
    if (names.size() > static_cast<std::size_t>(limits.max_entries)) {
      throw std::runtime_error(kMessages.too_large);
    }
    // Every name is checked before anything is read: one path that climbs out refuses
    // the whole package.
    for (const auto& name : names) {
      if (!is_safe_package_zip_entry(name)) {
        return inspection_error(
            QCoreApplication::translate("ScriptInstall", "The script package holds a path outside the package: %1")
                .arg(QString::fromUtf8(name).left(200)));
      }
    }
    for (const auto& name : names) {
      const auto path = QString::fromUtf8(name);
      if (is_archive_clutter(path)) {
        continue;
      }
      const auto bytes = reader.extract(name, static_cast<std::uint64_t>(limits.max_entry_bytes));
      if (bytes) {
        entries[path] = QByteArray(reinterpret_cast<const char*>(bytes->data()), static_cast<qsizetype>(bytes->size()));
      }
    }
  } catch (const std::runtime_error& error) {
    return inspection_error(tr_install(error.what()));
  }
  if (entries.empty()) {
    return inspection_error(tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "The script package is empty.")));
  }

  // The one-top-folder rule: when every file sits inside the same folder (what zipping
  // a folder gives), that folder is the package; otherwise the zip root is.
  QString top_folder;
  {
    QSet<QString> firsts;
    bool any_at_root = false;
    for (const auto& [path, bytes] : entries) {
      const auto slash = path.indexOf(QLatin1Char('/'));
      if (slash < 0) {
        any_at_root = true;
        break;
      }
      firsts.insert(path.left(slash));
    }
    if (!any_at_root && firsts.size() == 1) {
      top_folder = *firsts.cbegin();
    }
  }
  const auto prefix = top_folder.isEmpty() ? QString() : top_folder + QLatin1Char('/');

  ScriptInstallPlan plan;
  plan.kind = ScriptInstallKind::Package;
  plan.source = source;
  QString manifest_name;
  bool theme_manifest = false;
  for (const auto& [path, bytes] : entries) {
    const auto relative = path.mid(prefix.size());
    if (relative == kScriptPackageManifest) {
      QJsonParseError parse_error{};
      const auto document = QJsonDocument::fromJson(bytes, &parse_error);
      if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
        return inspection_error(
            tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "The package's script.json is not a valid JSON object.")));
      }
      const auto object = document.object();
      parse_theme_info(object, plan.info, plan.warnings);
      if (const auto name = object.value(QStringLiteral("name")); name.isString()) {
        manifest_name = name.toString().simplified().left(100);
      } else if (!name.isUndefined()) {
        plan.warnings.push_back(QCoreApplication::translate("ThemeFile", "\"%1\" must be text (ignored).")
                                    .arg(QStringLiteral("name")));
      }
    } else if (relative == QStringLiteral("theme.json")) {
      theme_manifest = true;
    }
    if (is_js_path(relative)) {
      const auto text = script_text(bytes);
      if (!text) {
        return inspection_error(QCoreApplication::translate("ScriptInstall", "%1 in the package is not a text file.")
                                    .arg(relative));
      }
      auto script = script_entry(relative, *text);
      for (const auto& warning : script.meta.warnings) {
        plan.warnings.push_back(QStringLiteral("%1: %2").arg(relative, warning));
      }
      plan.scripts.push_back(std::move(script));
    }
    plan.total_bytes += bytes.size();
    plan.files.push_back({relative, bytes});
  }
  const bool has_manifest =
      std::any_of(plan.files.begin(), plan.files.end(),
                  [](const ScriptInstallFile& file) { return file.path == kScriptPackageManifest; });
  if (theme_manifest && !has_manifest) {
    return inspection_error(tr_install(
        QT_TRANSLATE_NOOP("ScriptInstall", "This is a theme package. Add it in Preferences > Themes instead.")));
  }
  if (plan.scripts.empty()) {
    return inspection_error(has_manifest ? tr_install(QT_TRANSLATE_NOOP(
                                               "ScriptInstall", "The script package holds no scripts (.js files)."))
                                         : tr_install(QT_TRANSLATE_NOOP(
                                               "ScriptInstall", "This zip file holds no script.json or .js files.")));
  }
  // The folder name: script.json's "name", else the one top folder, else the file's
  // own name. A versioned file name ("suite-1.3.patchyscript") therefore still lands
  // on the installed package when the package names itself.
  QString folder = sanitize_script_install_name(manifest_name);
  if (folder.isEmpty()) {
    folder = sanitize_script_install_name(top_folder);
  }
  if (folder.isEmpty()) {
    folder = sanitize_script_install_name(base_name_of(name_hint));
  }
  if (folder.isEmpty()) {
    folder = QStringLiteral("Script Package");
  }
  plan.install_name = folder;
  plan.display_name = manifest_name.isEmpty() ? folder : manifest_name;
  if (!has_manifest && plan.scripts.size() == 1) {
    // A package without script.json describes itself through its one script.
    const auto& meta = plan.scripts.front().meta;
    plan.info.version = meta.version;
    plan.info.author = meta.author;
    plan.info.homepage = meta.homepage;
    plan.info.description = meta.description;
    plan.info.min_patchy_version = meta.min_patchy_version;
  }
  return {std::move(plan), {}};
}

// The version and name of what is installed at `path`.
void read_installed(ScriptInstallTarget& target, ScriptInstallKind kind) {
  if (kind == ScriptInstallKind::Script) {
    const auto meta = read_script_metadata(target.path);
    target.installed_version = meta.version;
    target.installed_display_name = meta.name;
    return;
  }
  QFile manifest(QDir(target.path).filePath(QString(kScriptPackageManifest)));
  if (manifest.size() > PackageArchiveLimits{}.max_entry_bytes || !manifest.open(QIODevice::ReadOnly)) {
    return;
  }
  const auto object = QJsonDocument::fromJson(manifest.readAll()).object();
  ThemeInfo info;
  QStringList ignored;
  parse_theme_info(object, info, ignored);
  target.installed_version = info.version;
  target.installed_display_name = object.value(QStringLiteral("name")).toString().simplified().left(100);
}

// Deletes `dir` and everything below it without following a link: a symlink, a
// junction or any other reparse point inside is removed itself, never what it points
// at. The caller has checked that `dir` is an install's own folder.
void remove_tree_without_following(const std::filesystem::path& dir, std::error_code& error) {
  std::vector<std::filesystem::path> children;
  for (std::filesystem::directory_iterator it(dir, error), end; !error && it != end; it.increment(error)) {
    children.push_back(it->path());
  }
  if (error) {
    return;
  }
  for (const auto& child : children) {
    const auto status = std::filesystem::symlink_status(child, error);
    if (error) {
      return;
    }
    if (status.type() == std::filesystem::file_type::directory) {
      remove_tree_without_following(child, error);
    } else {
      std::filesystem::remove(child, error);
    }
    if (error) {
      return;
    }
  }
  std::filesystem::remove(dir, error);
}

[[nodiscard]] QString unique_child_name(const QString& user_root, QLatin1StringView prefix) {
  for (;;) {
    const auto name = QString(prefix) + QString::fromStdString(generate_random_uuid(RandomUuidShape::PlainHex)).left(13);
    if (!QFileInfo::exists(QDir(user_root).filePath(name))) {
      return name;
    }
  }
}

[[nodiscard]] QString write_error(const QString& path, const QString& detail) {
  return QCoreApplication::translate("ScriptInstall", "Could not write %1: %2").arg(QDir::toNativeSeparators(path), detail);
}

}  // namespace

bool is_script_package_file_name(const QString& file_name) {
  return file_name.endsWith(kScriptPackageExtension, Qt::CaseInsensitive);
}

ScriptUrlCheck script_install_url(const QString& text) {
  ScriptUrlCheck result;
  const auto trimmed = text.trimmed();
  if (trimmed.isEmpty()) {
    result.error = tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "Enter the address of a script or script package."));
    return result;
  }
  QUrl url(trimmed, QUrl::StrictMode);
  if (!url.isValid() || url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0 ||
      url.host().isEmpty()) {
    result.error = tr_install(
        QT_TRANSLATE_NOOP("ScriptInstall", "Patchy installs scripts only from https:// addresses."));
    return result;
  }
  url.setScheme(QStringLiteral("https"));
  url.setUserInfo({});
  const auto host = url.host().toLower();
  const auto segments = url.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
  if ((host == QStringLiteral("github.com") || host == QStringLiteral("www.github.com")) && segments.size() >= 5 &&
      (segments[2] == QStringLiteral("blob") || segments[2] == QStringLiteral("raw"))) {
    // github.com/<owner>/<repo>/blob/<ref>/<path...> -> raw.githubusercontent.com/<owner>/<repo>/<ref>/<path...>
    QStringList raw{segments[0], segments[1]};
    raw += segments.mid(3);
    QUrl rewritten;
    rewritten.setScheme(QStringLiteral("https"));
    rewritten.setHost(QStringLiteral("raw.githubusercontent.com"));
    rewritten.setPath(QLatin1Char('/') + raw.join(QLatin1Char('/')));
    result.url = rewritten;
    return result;
  }
  if (host == QStringLiteral("gist.github.com") && (segments.size() == 1 || segments.size() == 2)) {
    // A gist page: its /raw address redirects to the gist's first file.
    QUrl rewritten;
    rewritten.setScheme(QStringLiteral("https"));
    rewritten.setHost(QStringLiteral("gist.github.com"));
    rewritten.setPath(QLatin1Char('/') + segments.join(QLatin1Char('/')) + QStringLiteral("/raw"));
    result.url = rewritten;
    return result;
  }
  result.url = url;
  return result;
}

QString sanitize_script_install_name(const QString& name) {
  QString out;
  for (const auto character : name) {
    if (character.isLetterOrNumber() || character == QLatin1Char(' ') || character == QLatin1Char('-') ||
        character == QLatin1Char('_') || character == QLatin1Char('.') || character == QLatin1Char('(') ||
        character == QLatin1Char(')') || character == QLatin1Char('+')) {
      out += character;
    }
  }
  out = out.simplified().left(64);
  while (!out.isEmpty() && (out.startsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char('.')) ||
                            out.endsWith(QLatin1Char(' ')) || out.startsWith(QLatin1Char(' ')))) {
    out = out.startsWith(QLatin1Char('.')) || out.startsWith(QLatin1Char(' ')) ? out.mid(1) : out.chopped(1);
  }
  // Windows device names stay devices with any extension ("con.js").
  static const QSet<QString> devices{QStringLiteral("con"),  QStringLiteral("prn"),  QStringLiteral("aux"),
                                     QStringLiteral("nul"),  QStringLiteral("com1"), QStringLiteral("com2"),
                                     QStringLiteral("com3"), QStringLiteral("com4"), QStringLiteral("com5"),
                                     QStringLiteral("com6"), QStringLiteral("com7"), QStringLiteral("com8"),
                                     QStringLiteral("com9"), QStringLiteral("lpt1"), QStringLiteral("lpt2"),
                                     QStringLiteral("lpt3"), QStringLiteral("lpt4"), QStringLiteral("lpt5"),
                                     QStringLiteral("lpt6"), QStringLiteral("lpt7"), QStringLiteral("lpt8"),
                                     QStringLiteral("lpt9")};
  if (devices.contains(out.section(QLatin1Char('.'), 0, 0).trimmed().toLower())) {
    out.prepend(QLatin1Char('_'));
  }
  return out;
}

ScriptInstallInspection inspect_script_install(const QByteArray& bytes, const QString& name_hint,
                                               const QString& source, const PackageArchiveLimits& limits) {
  if (bytes.isEmpty()) {
    return inspection_error(tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "The file is empty.")));
  }
  return looks_like_zip(bytes) ? inspect_package(bytes, name_hint, source, limits)
                               : inspect_raw_script(bytes, name_hint, source, limits);
}

ScriptInstallTarget script_install_target(const ScriptInstallPlan& plan, const QString& user_root) {
  ScriptInstallTarget target;
  target.path = QDir(user_root).absoluteFilePath(plan.install_name);
  const QFileInfo info(target.path);
  target.exists = info.exists() || info.isSymLink();
  if (!target.exists) {
    return target;
  }
  const bool package = plan.kind == ScriptInstallKind::Package;
  target.wrong_kind = package ? !info.isDir() : !info.isFile();
  if (!target.wrong_kind) {
    read_installed(target, plan.kind);
  }
  target.order = compare_package_versions(target.installed_version, plan.info.version);
  return target;
}

QString script_install_name_conflict(const ScriptInstallPlan& plan, const QString& bundled_root) {
  if (plan.kind != ScriptInstallKind::Package || bundled_root.isEmpty()) {
    return {};
  }
  const auto folders = QDir(bundled_root).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
  for (const auto& folder : folders) {
    if (folder.compare(plan.install_name, Qt::CaseInsensitive) == 0) {
      return QCoreApplication::translate("ScriptInstall",
                                         "\"%1\" is the name of a bundled scripts folder, where your edited copies "
                                         "of bundled scripts are kept. Rename the package and try again.")
          .arg(plan.install_name);
    }
  }
  return {};
}

bool install_script_plan(const ScriptInstallPlan& plan, const QString& user_root, QString* error,
                         QString* installed_path) {
  const auto fail = [error](const QString& message) {
    if (error != nullptr) {
      *error = message;
    }
    return false;
  };
  const QDir root(user_root);
  if (user_root.isEmpty() || !root.exists() || plan.install_name.isEmpty() ||
      plan.install_name != sanitize_script_install_name(plan.install_name)) {
    return fail(tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "The scripts folder could not be found.")));
  }
  const auto target = root.absoluteFilePath(plan.install_name);
  const auto write = [](const QString& path, const QByteArray& bytes) {
    write_file_bytes_atomically(
        to_filesystem_path(path),
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                      static_cast<std::size_t>(bytes.size())),
        "could not create the file", "could not write the file");
  };

  if (plan.kind == ScriptInstallKind::Script) {
    if (plan.files.size() != 1 || QFileInfo(target).isDir()) {
      return fail(write_error(target, tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "a folder has that name"))));
    }
    try {
      write(target, plan.files.front().bytes);
    } catch (const std::exception& failure) {
      return fail(write_error(target, QString::fromUtf8(failure.what())));
    }
    if (installed_path != nullptr) {
      *installed_path = target;
    }
    return true;
  }

  if (QFileInfo(target).exists() && !QFileInfo(target).isDir()) {
    return fail(write_error(target, tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "a file has that name"))));
  }
  const auto staging = root.absoluteFilePath(unique_child_name(user_root, kStagingPrefix));
  if (!root.mkdir(QFileInfo(staging).fileName())) {
    return fail(write_error(staging, tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "the folder could not be made"))));
  }
  const auto discard_staging = [&user_root, &staging] { (void)remove_script_install_leftover(user_root, staging); };
  for (const auto& file : plan.files) {
    if (!is_safe_package_path(file.path)) {
      discard_staging();
      return fail(QCoreApplication::translate("ScriptInstall", "The script package holds a path outside the package: %1")
                      .arg(file.path));
    }
    const auto path = QDir(staging).absoluteFilePath(file.path);
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
      discard_staging();
      return fail(write_error(path, tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "the folder could not be made"))));
    }
    try {
      write(path, file.bytes);
    } catch (const std::exception& failure) {
      discard_staging();
      return fail(write_error(path, QString::fromUtf8(failure.what())));
    }
  }
  QString replaced;
  if (QFileInfo(target).isDir()) {
    replaced = root.absoluteFilePath(unique_child_name(user_root, kReplacedPrefix));
    if (!QDir().rename(target, replaced)) {
      discard_staging();
      return fail(QCoreApplication::translate(
                      "ScriptInstall", "Could not replace %1. Close any program that uses a file in it and try again.")
                      .arg(QDir::toNativeSeparators(target)));
    }
  }
  if (!QDir().rename(staging, target)) {
    if (!replaced.isEmpty()) {
      (void)QDir().rename(replaced, target);
    }
    discard_staging();
    return fail(write_error(target, tr_install(QT_TRANSLATE_NOOP("ScriptInstall", "the folder could not be renamed"))));
  }
  if (!replaced.isEmpty()) {
    // The scan never lists a ".patchy-" folder, so one a failed removal leaves is harmless.
    (void)remove_script_install_leftover(user_root, replaced);
  }
  if (installed_path != nullptr) {
    *installed_path = target;
  }
  return true;
}

bool remove_script_install_leftover(const QString& user_root, const QString& folder) {
  const QFileInfo info(folder);
  const auto name = info.fileName();
  if (user_root.isEmpty() || folder.isEmpty() ||
      (!name.startsWith(kStagingPrefix) && !name.startsWith(kReplacedPrefix))) {
    return false;
  }
  const auto root_canonical = QFileInfo(user_root).canonicalFilePath();
  const auto parent_canonical = QFileInfo(info.absolutePath()).canonicalFilePath();
  if (root_canonical.isEmpty() || parent_canonical != root_canonical || info.isSymLink() || !info.isDir()) {
    return false;
  }
  std::error_code error;
  const auto status = std::filesystem::symlink_status(to_filesystem_path(info.absoluteFilePath()), error);
  if (error || status.type() != std::filesystem::file_type::directory) {
    return false;
  }
  remove_tree_without_following(to_filesystem_path(info.absoluteFilePath()), error);
  return !error;
}

QString script_install_size_text(qint64 bytes) {
  return QLocale().formattedDataSize(bytes, 0, QLocale::DataSizeTraditionalFormat);
}

}  // namespace patchy::ui
