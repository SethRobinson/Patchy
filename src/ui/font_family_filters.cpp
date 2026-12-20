#include "ui/font_family_filters.hpp"

#include "ui/app_settings.hpp"
#include "ui/font_face_name_index.hpp"
#include "ui/localization.hpp"

#include <QCollator>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QMetaEnum>
#include <QRawFont>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTextStream>

#include <algorithm>
#include <array>
#include <utility>

namespace patchy::ui {

namespace {

constexpr std::array kStyleFilters{
    FontStyleFilter::all,        FontStyleFilter::serif,  FontStyleFilter::sans_serif,
    FontStyleFilter::slab_serif, FontStyleFilter::script, FontStyleFilter::decorative,
    FontStyleFilter::symbol,     FontStyleFilter::monospace, FontStyleFilter::variable,
    FontStyleFilter::other,
};

// Cache file format (one family per line after the header): category token, 0/1 variable,
// the style signature, the family name; tab separated. A new header version discards old files.
const QString kCacheHeader = QStringLiteral("patchy-font-style-cache 1");

[[nodiscard]] QString category_token(FontStyleCategory category) {
  switch (category) {
    case FontStyleCategory::serif:
      return QStringLiteral("serif");
    case FontStyleCategory::sans_serif:
      return QStringLiteral("sans-serif");
    case FontStyleCategory::slab_serif:
      return QStringLiteral("slab-serif");
    case FontStyleCategory::script:
      return QStringLiteral("script");
    case FontStyleCategory::decorative:
      return QStringLiteral("decorative");
    case FontStyleCategory::symbol:
      return QStringLiteral("symbol");
    case FontStyleCategory::unknown:
      break;
  }
  return QStringLiteral("unknown");
}

[[nodiscard]] FontStyleCategory category_from_token(const QString& token) {
  for (const auto category : {FontStyleCategory::serif, FontStyleCategory::sans_serif, FontStyleCategory::slab_serif,
                              FontStyleCategory::script, FontStyleCategory::decorative, FontStyleCategory::symbol}) {
    if (token == category_token(category)) {
      return category;
    }
  }
  return FontStyleCategory::unknown;
}

[[nodiscard]] QString style_signature(const QString& family) {
  return QFontDatabase::styles(family).join(QLatin1Char('|'));
}

[[nodiscard]] std::span<const std::uint8_t> table_bytes(const QByteArray& table) {
  return {reinterpret_cast<const std::uint8_t*>(table.constData()), static_cast<std::size_t>(table.size())};
}

}  // namespace

std::span<const FontStyleFilter> font_style_filters() noexcept { return kStyleFilters; }

QString font_style_filter_token(FontStyleFilter filter) {
  switch (filter) {
    case FontStyleFilter::all:
      return QStringLiteral("all");
    case FontStyleFilter::serif:
      return QStringLiteral("serif");
    case FontStyleFilter::sans_serif:
      return QStringLiteral("sans-serif");
    case FontStyleFilter::slab_serif:
      return QStringLiteral("slab-serif");
    case FontStyleFilter::script:
      return QStringLiteral("script");
    case FontStyleFilter::decorative:
      return QStringLiteral("decorative");
    case FontStyleFilter::symbol:
      return QStringLiteral("symbol");
    case FontStyleFilter::monospace:
      return QStringLiteral("monospace");
    case FontStyleFilter::variable:
      return QStringLiteral("variable");
    case FontStyleFilter::other:
      return QStringLiteral("other");
  }
  return QStringLiteral("all");
}

FontStyleFilter font_style_filter_from_token(const QString& token) {
  for (const auto filter : kStyleFilters) {
    if (token == font_style_filter_token(filter)) {
      return filter;
    }
  }
  return FontStyleFilter::all;
}

bool font_style_filter_reads_tables(FontStyleFilter filter) noexcept {
  return filter != FontStyleFilter::all && filter != FontStyleFilter::monospace;
}

QString writing_system_token(QFontDatabase::WritingSystem system) {
  if (system == QFontDatabase::Any) {
    return QStringLiteral("all");
  }
  const auto meta = QMetaEnum::fromType<QFontDatabase::WritingSystem>();
  const char* key = meta.valueToKey(static_cast<int>(system));
  return key != nullptr ? QString::fromLatin1(key) : QStringLiteral("all");
}

std::optional<QFontDatabase::WritingSystem> writing_system_from_token(const QString& token) {
  if (token.isEmpty() || token == QStringLiteral("all")) {
    return std::nullopt;
  }
  const auto meta = QMetaEnum::fromType<QFontDatabase::WritingSystem>();
  bool ok = false;
  const auto value = meta.keyToValue(token.toLatin1().constData(), &ok);
  if (!ok || value == QFontDatabase::Any) {
    return std::nullopt;
  }
  return static_cast<QFontDatabase::WritingSystem>(value);
}

bool is_language_sort_token(const QString& token) {
  return token == QLatin1String(kFontLanguageSortToken);
}

std::optional<QFontDatabase::WritingSystem> writing_system_for_locale(const QLocale& locale) {
  if (locale.language() == QLocale::C || locale.language() == QLocale::AnyLanguage) {
    return std::nullopt;
  }
  if (locale.language() == QLocale::Vietnamese) {
    return QFontDatabase::Vietnamese;
  }
  auto script = locale.script();
  if (script == QLocale::AnyScript) {
    script = QLocale(locale.language(), locale.territory()).script();
  }
  switch (script) {
    case QLocale::LatinScript:
      return QFontDatabase::Latin;
    case QLocale::GreekScript:
      return QFontDatabase::Greek;
    case QLocale::CyrillicScript:
      return QFontDatabase::Cyrillic;
    case QLocale::ArmenianScript:
      return QFontDatabase::Armenian;
    case QLocale::HebrewScript:
      return QFontDatabase::Hebrew;
    case QLocale::ArabicScript:
      return QFontDatabase::Arabic;
    case QLocale::SyriacScript:
      return QFontDatabase::Syriac;
    case QLocale::ThaanaScript:
      return QFontDatabase::Thaana;
    case QLocale::DevanagariScript:
      return QFontDatabase::Devanagari;
    case QLocale::BanglaScript:
      return QFontDatabase::Bengali;
    case QLocale::GurmukhiScript:
      return QFontDatabase::Gurmukhi;
    case QLocale::GujaratiScript:
      return QFontDatabase::Gujarati;
    case QLocale::OdiaScript:
      return QFontDatabase::Oriya;
    case QLocale::TamilScript:
      return QFontDatabase::Tamil;
    case QLocale::TeluguScript:
      return QFontDatabase::Telugu;
    case QLocale::KannadaScript:
      return QFontDatabase::Kannada;
    case QLocale::MalayalamScript:
      return QFontDatabase::Malayalam;
    case QLocale::SinhalaScript:
      return QFontDatabase::Sinhala;
    case QLocale::ThaiScript:
      return QFontDatabase::Thai;
    case QLocale::LaoScript:
      return QFontDatabase::Lao;
    case QLocale::TibetanScript:
      return QFontDatabase::Tibetan;
    case QLocale::MyanmarScript:
      return QFontDatabase::Myanmar;
    case QLocale::GeorgianScript:
      return QFontDatabase::Georgian;
    case QLocale::KhmerScript:
      return QFontDatabase::Khmer;
    case QLocale::SimplifiedHanScript:
      return QFontDatabase::SimplifiedChinese;
    case QLocale::TraditionalHanScript:
      return QFontDatabase::TraditionalChinese;
    case QLocale::JapaneseScript:
      return QFontDatabase::Japanese;
    case QLocale::KoreanScript:
    case QLocale::HangulScript:
      return QFontDatabase::Korean;
    case QLocale::NkoScript:
      return QFontDatabase::Nko;
    default:
      return std::nullopt;
  }
}

std::vector<QFontDatabase::WritingSystem> own_writing_systems(const QString& ui_language,
                                                              const QLocale& system_locale) {
  const auto ui = ui_language.isEmpty() ? std::nullopt : writing_system_for_locale(QLocale(ui_language));
  const auto local = writing_system_for_locale(system_locale);
  const auto non_latin = [](const std::optional<QFontDatabase::WritingSystem>& system) {
    return system.has_value() && *system != QFontDatabase::Latin;
  };
  std::vector<QFontDatabase::WritingSystem> own;
  if (non_latin(ui)) {
    own.push_back(*ui);
    if (non_latin(local) && *local != *ui) {
      own.push_back(*local);
    }
  } else if (local.has_value()) {
    own.push_back(*local);
  } else if (ui.has_value()) {
    own.push_back(*ui);
  }
  return own;
}

namespace {

struct OwnWritingSystemsOverride {
  QString ui_language;
  QString system_locale;
};
std::optional<OwnWritingSystemsOverride>& own_writing_systems_override() {
  static std::optional<OwnWritingSystemsOverride> value;
  return value;
}

// Scripts most wide Latin fonts also cover, so covering them says little about what a font is for.
[[nodiscard]] bool latin_companion(QFontDatabase::WritingSystem system) {
  switch (system) {
    case QFontDatabase::Greek:
    case QFontDatabase::Cyrillic:
    case QFontDatabase::Armenian:
    case QFontDatabase::Georgian:
    case QFontDatabase::Vietnamese:
    case QFontDatabase::Ogham:
    case QFontDatabase::Runic:
      return true;
    default:
      return false;
  }
}

// The system of `candidates` the fewest installed families cover; ties go to the lower enum value.
[[nodiscard]] QFontDatabase::WritingSystem rarest_writing_system(
    const std::vector<QFontDatabase::WritingSystem>& candidates, const QHash<int, int>& family_counts) {
  auto best = candidates.front();
  for (const auto system : candidates) {
    const int count = family_counts.value(static_cast<int>(system));
    const int best_count = family_counts.value(static_cast<int>(best));
    if (count < best_count || (count == best_count && system < best)) {
      best = system;
    }
  }
  return best;
}

}  // namespace

std::vector<QFontDatabase::WritingSystem> own_writing_systems() {
  if (const auto& forced = own_writing_systems_override(); forced.has_value()) {
    return own_writing_systems(forced->ui_language, QLocale(forced->system_locale));
  }
  return own_writing_systems(LocalizationManager::instance().current_language(), QLocale::system());
}

ScopedOwnWritingSystemsOverride::ScopedOwnWritingSystemsOverride(const QString& ui_language,
                                                                 const QString& system_locale) {
  own_writing_systems_override() = OwnWritingSystemsOverride{ui_language, system_locale};
}

ScopedOwnWritingSystemsOverride::~ScopedOwnWritingSystemsOverride() {
  own_writing_systems_override().reset();
}

QFontDatabase::WritingSystem primary_writing_system(const QList<QFontDatabase::WritingSystem>& systems,
                                                    std::span<const QFontDatabase::WritingSystem> own,
                                                    const QHash<int, int>& family_counts) {
  for (const auto system : own) {
    if (system != QFontDatabase::Latin && systems.contains(system)) {
      return system;
    }
  }
  std::vector<QFontDatabase::WritingSystem> scripts;     // beyond Latin and its companions
  std::vector<QFontDatabase::WritingSystem> companions;  // Greek, Cyrillic, ...
  for (const auto system : systems) {
    if (system == QFontDatabase::Any || system == QFontDatabase::Latin || system == QFontDatabase::Symbol) {
      continue;
    }
    auto& bucket = latin_companion(system) ? companions : scripts;
    if (std::ranges::find(bucket, system) == bucket.end()) {
      bucket.push_back(system);
    }
  }
  for (const auto cjk : {QFontDatabase::Japanese, QFontDatabase::Korean, QFontDatabase::SimplifiedChinese,
                         QFontDatabase::TraditionalChinese}) {
    if (std::ranges::find(scripts, cjk) != scripts.end()) {
      return cjk;
    }
  }
  const bool latin = systems.contains(QFontDatabase::Latin);
  // A Latin font that also covers Greek or Cyrillic is a wide Latin font, whatever else it claims
  // (Arial and Tahoma claim Hebrew, Arabic and Thai, Liberation Sans Hebrew).
  const bool wide_latin =
      latin && (systems.contains(QFontDatabase::Greek) || systems.contains(QFontDatabase::Cyrillic));
  if (!scripts.empty() && !wide_latin) {
    return scripts.size() == 1 ? scripts.front() : rarest_writing_system(scripts, family_counts);
  }
  if (latin) {
    return QFontDatabase::Latin;
  }
  if (!companions.empty()) {
    return rarest_writing_system(companions, family_counts);
  }
  return QFontDatabase::Symbol;
}

FontLanguageGroups group_families_by_language(
    const QStringList& families, std::span<const QFontDatabase::WritingSystem> own,
    const std::function<QList<QFontDatabase::WritingSystem>(const QString&)>& systems_of) {
  std::vector<QList<QFontDatabase::WritingSystem>> systems;
  systems.reserve(static_cast<std::size_t>(families.size()));
  QHash<int, int> counts;
  for (const auto& family : families) {
    auto covered = systems_of(family);
    std::ranges::sort(covered);
    covered.erase(std::unique(covered.begin(), covered.end()), covered.end());
    for (const auto system : covered) {
      ++counts[static_cast<int>(system)];
    }
    systems.push_back(std::move(covered));
  }
  FontLanguageGroups groups;
  QSet<int> used;
  for (qsizetype i = 0; i < families.size(); ++i) {
    const auto primary = primary_writing_system(systems[static_cast<std::size_t>(i)], own, counts);
    groups.primary.insert(families[i], primary);
    used.insert(static_cast<int>(primary));
  }
  for (const auto system : own) {
    if (used.remove(static_cast<int>(system))) {
      groups.order.push_back(system);
    }
  }
  const bool symbol = used.remove(static_cast<int>(QFontDatabase::Symbol));
  std::vector<std::pair<QString, QFontDatabase::WritingSystem>> rest;
  for (const int system : used) {
    const auto value = static_cast<QFontDatabase::WritingSystem>(system);
    rest.emplace_back(QFontDatabase::writingSystemName(value), value);
  }
  QCollator collator;
  collator.setCaseSensitivity(Qt::CaseInsensitive);
  std::ranges::sort(rest, [&collator](const auto& a, const auto& b) {
    const int order = collator.compare(a.first, b.first);
    return order != 0 ? order < 0 : a.second < b.second;
  });
  for (const auto& entry : rest) {
    groups.order.push_back(entry.second);
  }
  if (symbol) {
    groups.order.push_back(QFontDatabase::Symbol);
  }
  return groups;
}

// Recent and Favorites saved before GitHub issue 646 may hold Linux names with Qt's foundry
// suffix ("Arial [TMC ]"); they read back as the plain family the picker lists, once.
QStringList stored_recent_font_families() {
  const auto families = font_families_without_foundries(
      app_settings().value(QString::fromLatin1(kFontPickerRecentFamiliesKey)).toStringList());
  return families.mid(0, kMaxRecentFontFamilies);
}

void record_recent_font_family(const QString& stored_family) {
  const auto family = font_family_without_foundry(stored_family);
  if (family.trimmed().isEmpty()) {
    return;
  }
  auto families = stored_recent_font_families();
  families.removeAll(family);
  families.prepend(family);
  auto settings = app_settings();
  settings.setValue(QString::fromLatin1(kFontPickerRecentFamiliesKey), families.mid(0, kMaxRecentFontFamilies));
}

void remove_recent_font_family(const QString& stored_family) {
  const auto family = font_family_without_foundry(stored_family);
  auto families = stored_recent_font_families();
  if (families.removeAll(family) == 0) {
    return;
  }
  auto settings = app_settings();
  settings.setValue(QString::fromLatin1(kFontPickerRecentFamiliesKey), families);
}

QStringList stored_favorite_font_families() {
  return font_families_without_foundries(
      app_settings().value(QString::fromLatin1(kFontPickerFavoriteFamiliesKey)).toStringList());
}

bool set_favorite_font_family(const QString& stored_family, bool favorite) {
  const auto family = font_family_without_foundry(stored_family);
  if (family.trimmed().isEmpty()) {
    return false;
  }
  auto families = stored_favorite_font_families();
  const bool present = families.contains(family);
  if (present == favorite) {
    return favorite;
  }
  if (favorite) {
    families.append(family);
  } else {
    families.removeAll(family);
  }
  auto settings = app_settings();
  settings.setValue(QString::fromLatin1(kFontPickerFavoriteFamiliesKey), families);
  return favorite;
}

FontStyleIndex& FontStyleIndex::instance() {
  static FontStyleIndex index;
  return index;
}

QString FontStyleIndex::cache_path() {
  return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
      .filePath(QStringLiteral("font-style-cache.txt"));
}

void FontStyleIndex::load() {
  if (loaded_) {
    return;
  }
  loaded_ = true;
  QFile file(cache_path());
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return;
  }
  QTextStream in(&file);
  in.setEncoding(QStringConverter::Utf8);
  if (in.readLine() != kCacheHeader) {
    return;
  }
  while (!in.atEnd()) {
    const auto fields = in.readLine().split(QLatin1Char('\t'));
    if (fields.size() != 4 || fields[3].isEmpty()) {
      continue;
    }
    Entry entry;
    entry.traits.category = category_from_token(fields[0]);
    entry.traits.variable = fields[1] == QStringLiteral("1");
    entry.signature = fields[2];
    entries_.insert(fields[3], entry);
  }
}

std::optional<FontFamilyTraits> FontStyleIndex::cached(const QString& family) {
  load();
  const auto found = entries_.find(family);
  if (found == entries_.end()) {
    return std::nullopt;
  }
  if (!found->checked) {
    // A family reinstalled with other faces is read again.
    if (found->signature != style_signature(family)) {
      entries_.erase(found);
      return std::nullopt;
    }
    found->checked = true;
  }
  return found->traits;
}

FontFamilyTraits FontStyleIndex::classify(const QString& family) {
  load();
  QFont font(family);
  font.setStyleStrategy(QFont::NoFontMerging);
  const auto raw = QRawFont::fromFont(font);
  FontFamilyTraits traits;
  FontStyleCategory os2_category = FontStyleCategory::unknown;
  if (raw.isValid()) {
    os2_category = font_style_category_from_os2(table_bytes(raw.fontTable("OS/2")));
    traits.variable = !raw.fontTable("fvar").isEmpty();
  }
  const auto systems = QFontDatabase::writingSystems(family);
  const bool symbol_only = systems.contains(QFontDatabase::Symbol) && !systems.contains(QFontDatabase::Latin);
  const auto utf8 = family.toUtf8();
  const auto name_class = font_class_for_name(std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())));
  traits.category = resolve_font_style_category(os2_category, symbol_only, name_class);
  Entry entry;
  entry.traits = traits;
  entry.signature = style_signature(family);
  entry.checked = true;
  entries_.insert(family, entry);
  dirty_ = true;
  return traits;
}

bool FontStyleIndex::fixed_pitch(const QString& family) {
  const auto found = fixed_pitch_.constFind(family);
  if (found != fixed_pitch_.constEnd()) {
    return found.value();
  }
  return *fixed_pitch_.insert(family, QFontDatabase::isFixedPitch(family));
}

bool FontStyleIndex::matches(FontStyleFilter filter, const QString& family, const FontFamilyTraits& traits) {
  switch (filter) {
    case FontStyleFilter::all:
      return true;
    case FontStyleFilter::serif:
      return traits.category == FontStyleCategory::serif;
    case FontStyleFilter::sans_serif:
      return traits.category == FontStyleCategory::sans_serif;
    case FontStyleFilter::slab_serif:
      return traits.category == FontStyleCategory::slab_serif;
    case FontStyleFilter::script:
      return traits.category == FontStyleCategory::script;
    case FontStyleFilter::decorative:
      return traits.category == FontStyleCategory::decorative;
    case FontStyleFilter::symbol:
      return traits.category == FontStyleCategory::symbol;
    case FontStyleFilter::monospace:
      return fixed_pitch(family);
    case FontStyleFilter::variable:
      return traits.variable;
    case FontStyleFilter::other:
      return traits.category == FontStyleCategory::unknown;
  }
  return true;
}

void FontStyleIndex::save() {
  if (!dirty_) {
    return;
  }
  const auto path = cache_path();
  QDir().mkpath(QFileInfo(path).absolutePath());
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
    return;
  }
  QTextStream out(&file);
  out.setEncoding(QStringConverter::Utf8);
  out << kCacheHeader << '\n';
  for (auto it = entries_.cbegin(); it != entries_.cend(); ++it) {
    if (it.key().contains(QLatin1Char('\t')) || it.key().contains(QLatin1Char('\n'))) {
      continue;
    }
    out << category_token(it->traits.category) << '\t' << (it->traits.variable ? '1' : '0') << '\t'
        << it->signature << '\t' << it.key() << '\n';
  }
  out.flush();
  if (file.commit()) {
    dirty_ = false;
  }
}

void FontStyleIndex::clear() {
  entries_.clear();
  fixed_pitch_.clear();
  loaded_ = true;
  dirty_ = false;
  QFile::remove(cache_path());
}

}  // namespace patchy::ui
