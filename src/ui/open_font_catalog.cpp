#include "ui/open_font_catalog.hpp"

#include "core/font_substitutes.hpp"

#include <QFile>
#include <QHash>
#include <QList>
#include <QStringList>

#include <string>
#include <utility>

// Q_INIT_RESOURCE must run from outside any namespace; naming the initializer also keeps a static
// library's resource in every program. The web version embeds no list (CMakeLists.txt).
static void init_open_fonts_resource() {
#ifndef Q_OS_WASM
  Q_INIT_RESOURCE(open_fonts);
#endif
}

namespace patchy::ui::open_fonts {
namespace {

// The files as committed at the list's own commit: GitHub first, then jsDelivr's copy of the same
// commit. Both serve the bytes the checksums pin.
QUrl file_url(const char* host_prefix, const QString& commit, const QString& separator, const QString& path) {
  QUrl url;
  const QUrl prefix(QString::fromLatin1(host_prefix));
  url.setScheme(prefix.scheme());
  url.setHost(prefix.host());
  // A decoded path: QUrl encodes the brackets of "Inter[opsz,wght].ttf" itself.
  url.setPath(prefix.path() + separator + commit + QLatin1Char('/') + path, QUrl::DecodedMode);
  return url;
}

DownloadableModelFile listed_file(const QString& name, const QString& size, const QString& sha256,
                                  const QString& commit, const QString& folder) {
  DownloadableModelFile file;
  file.name = name;
  file.size = size.toLongLong();
  file.sha256_hex = sha256.toLatin1();
  const auto path = folder + QLatin1Char('/') + name;
  file.url = file_url("https://raw.githubusercontent.com/google/fonts", commit, QStringLiteral("/"), path);
  file.fallback_urls = {file_url("https://cdn.jsdelivr.net/gh/google/fonts", commit, QStringLiteral("@"), path)};
  return file;
}

// A plain file name: it becomes a path in Patchy's own folder.
bool safe_name(const QString& name) {
  return !name.isEmpty() && !name.startsWith(QLatin1Char('.')) && !name.contains(QLatin1Char('/')) &&
         !name.contains(QLatin1Char('\\')) && !name.contains(QLatin1Char(':'));
}

bool usable_file(const DownloadableModelFile& file) {
  return safe_name(file.name) && file.size > 0 && file.sha256_hex.size() == 64;
}

std::string name_key(const QString& name) { return font_substitute_key(name.trimmed().toStdString()); }

struct Loaded {
  std::vector<CatalogFamily> families;
  QHash<QByteArray, qsizetype> by_key;
};

Loaded indexed(std::vector<CatalogFamily> families) {
  Loaded loaded{std::move(families), {}};
  const auto add = [&loaded](const QString& name, std::size_t index) {
    const auto key = QByteArray::fromStdString(name_key(name));
    if (!key.isEmpty() && !loaded.by_key.contains(key)) {
      loaded.by_key.insert(key, static_cast<qsizetype>(index));
    }
  };
  for (std::size_t i = 0; i < loaded.families.size(); ++i) {
    add(loaded.families[i].family, i);
  }
  for (std::size_t i = 0; i < loaded.families.size(); ++i) {  // a family's own name wins over another's other name
    for (const auto& name : loaded.families[i].other_names) {
      add(name, i);
    }
  }
  return loaded;
}

std::optional<Loaded>& testing_catalog() {
  static std::optional<Loaded> replaced;
  return replaced;
}

const Loaded& current() {
  if (testing_catalog().has_value()) {
    return *testing_catalog();
  }
  static const Loaded built_in = [] {
    init_open_fonts_resource();
    QFile file(QStringLiteral(":/open-fonts/catalog.tsv"));
    return indexed(file.open(QIODevice::ReadOnly) ? parse_catalog(file.readAll()) : std::vector<CatalogFamily>{});
  }();
  return built_in;
}

using StandInTable = QHash<QByteArray, std::vector<StandIn>>;

StandInTable stand_in_table(const QByteArray& text) {
  StandInTable table;
  for (auto& [name, families] : parse_stand_ins(text)) {
    const auto key = QByteArray::fromStdString(name_key(name));
    if (!key.isEmpty() && !table.contains(key)) {
      table.insert(key, std::move(families));
    }
  }
  return table;
}

std::optional<StandInTable>& testing_stand_ins() {
  static std::optional<StandInTable> replaced;
  return replaced;
}

const StandInTable& current_stand_ins() {
  if (testing_stand_ins().has_value()) {
    return *testing_stand_ins();
  }
  static const StandInTable built_in = [] {
    init_open_fonts_resource();
    QFile file(QStringLiteral(":/open-fonts/stand-ins.tsv"));
    return file.open(QIODevice::ReadOnly) ? stand_in_table(file.readAll()) : StandInTable{};
  }();
  return built_in;
}

}  // namespace

QString license_id(License license) {
  switch (license) {
    case License::ofl:
      return QStringLiteral("ofl");
    case License::apache:
      return QStringLiteral("apache");
    case License::ufl:
      return QStringLiteral("ufl");
  }
  return {};
}

std::optional<License> license_from_id(const QString& id) {
  for (const auto license : {License::ofl, License::apache, License::ufl}) {
    if (id == license_id(license)) {
      return license;
    }
  }
  return std::nullopt;
}

QString license_tag(License license) {
  switch (license) {
    case License::ofl:
      return QStringLiteral("OFL");
    case License::apache:
      return QStringLiteral("Apache");
    case License::ufl:
      return QStringLiteral("UFL");
  }
  return {};
}

QString license_name(License license) {
  switch (license) {
    case License::ofl:
      return QStringLiteral("SIL Open Font License 1.1");
    case License::apache:
      return QStringLiteral("Apache License 2.0");
    case License::ufl:
      return QStringLiteral("Ubuntu Font License 1.0");
  }
  return {};
}

qint64 CatalogFamily::font_bytes() const {
  qint64 total = 0;
  for (const auto& font : fonts) {
    total += font.size;
  }
  return total;
}

std::vector<CatalogFamily> parse_catalog(const QByteArray& text) {
  std::vector<CatalogFamily> families;
  QString commit;
  QString folder_path;
  bool usable = false;
  const auto close_family = [&] {
    if (!families.empty() && (!usable || families.back().fonts.empty())) {
      families.pop_back();
    }
  };
  for (const auto& raw : text.split('\n')) {
    const auto fields = QString::fromUtf8(raw).split(QLatin1Char('\t'));
    if (fields.size() == 2 && fields[0] == QLatin1String("commit")) {
      commit = fields[1].trimmed();
    } else if (fields.size() == 9 && fields[0] == QLatin1String("F")) {
      close_family();
      CatalogFamily family;
      family.family = fields[1];
      folder_path = fields[3];
      family.folder = folder_path.section(QLatin1Char('/'), -1);
      family.license_file = listed_file(fields[4], fields[5], fields[6], commit, folder_path);
      if (!fields[7].isEmpty()) {
        family.license_file.url = QUrl(fields[7]);
        family.license_file.fallback_urls.clear();
      }
      family.other_names = fields[8].split(QLatin1Char(','), Qt::SkipEmptyParts);
      const auto license = license_from_id(fields[2]);
      usable = !commit.isEmpty() && license.has_value() && !family.family.isEmpty() && safe_name(family.folder) &&
               usable_file(family.license_file);
      family.license = license.value_or(License::ofl);
      families.push_back(std::move(family));
    } else if (fields.size() == 4 && fields[0] == QLatin1String("f") && !families.empty()) {
      auto file = listed_file(fields[1], fields[2], fields[3], commit, folder_path);
      usable = usable && usable_file(file);
      families.back().fonts.push_back(std::move(file));
    }
  }
  close_family();
  return families;
}

const std::vector<CatalogFamily>& catalog() { return current().families; }

const CatalogFamily* find_family(const QString& name) {
  const auto& loaded = current();
  const auto lookup = [&loaded](const std::string& key) -> const CatalogFamily* {
    const auto found = loaded.by_key.constFind(QByteArray::fromStdString(key));
    return key.empty() || found == loaded.by_key.constEnd() ? nullptr
                                                            : &loaded.families[static_cast<std::size_t>(*found)];
  };
  if (const auto* family = lookup(name_key(name)); family != nullptr) {
    return family;
  }
  return lookup(font_substitute_key(split_font_family_and_style(name.trimmed().toStdString()).family));
}

std::vector<std::pair<QString, std::vector<StandIn>>> parse_stand_ins(const QByteArray& text) {
  std::vector<std::pair<QString, std::vector<StandIn>>> entries;
  for (const auto& raw : text.split('\n')) {
    if (raw.isEmpty() || raw.startsWith('#')) {
      continue;
    }
    const auto fields = QString::fromUtf8(raw).split(QLatin1Char('\t'));
    std::vector<StandIn> families;
    for (qsizetype i = 1; i + 1 < fields.size(); i += 2) {
      bool ok = false;
      const int closeness = fields[i + 1].trimmed().toInt(&ok);
      if (ok && closeness >= 0 && !fields[i].isEmpty()) {
        families.push_back(StandIn{fields[i], closeness});
      }
    }
    // A name alone is one FontMatch knows with nothing close; a line whose pairs are all unusable is skipped.
    if (!fields[0].isEmpty() && (!families.empty() || fields.size() == 1)) {
      entries.emplace_back(fields[0], std::move(families));
    }
  }
  return entries;
}

namespace {

// The first entry with stand-ins in the order below; else the first known name with nothing close, so a
// name the list knows only that way never hides stand-ins listed for a shorter form of it.
const std::vector<StandIn>* stand_in_entry(const QString& name) {
  const auto& table = current_stand_ins();
  const std::vector<StandIn>* known = nullptr;
  const auto take = [&known](const std::vector<StandIn>& entry) {
    if (known == nullptr || known->empty()) {
      known = &entry;
    }
    return !entry.empty();
  };
  const auto utf8 = name.trimmed().toStdString();
  for (const auto& form : {utf8, split_font_family_and_style(utf8).family}) {
    auto key = QByteArray::fromStdString(font_substitute_key(form));
    if (const auto found = table.constFind(key); found != table.constEnd() && take(*found)) {
      return known;
    }
    // Marks a maker or a format adds to a family's name. Each is dropped only when the shorter name
    // is in the list, so a family whose own name ends that way is never cut to another one unseen.
    static constexpr const char* kMarks[] = {"std", "pro", "com", "otf", "ttf", "ot", "tt", "ps", "mt", "lt", "bt", "itc"};
    for (bool dropped = true; dropped;) {
      dropped = false;
      for (const auto* mark : kMarks) {
        if (key.size() > static_cast<qsizetype>(qstrlen(mark)) + 3 && key.endsWith(mark)) {
          key.chop(static_cast<qsizetype>(qstrlen(mark)));
          dropped = true;
          if (const auto found = table.constFind(key); found != table.constEnd() && take(*found)) {
            return known;
          }
          break;
        }
      }
    }
  }
  return known;
}

}  // namespace

std::vector<StandIn> stand_ins(const QString& name) {
  const auto* entry = stand_in_entry(name);
  return entry != nullptr ? *entry : std::vector<StandIn>{};
}

bool font_match_knows(const QString& name) { return stand_in_entry(name) != nullptr; }

void set_stand_ins_for_testing(const QByteArray& text) {
  if (text.isEmpty()) {
    testing_stand_ins().reset();
  } else {
    testing_stand_ins() = stand_in_table(text);
  }
}

void set_catalog_for_testing(std::vector<CatalogFamily> families) {
  if (families.empty()) {
    testing_catalog().reset();
  } else {
    testing_catalog() = indexed(std::move(families));
  }
}

}  // namespace patchy::ui::open_fonts
