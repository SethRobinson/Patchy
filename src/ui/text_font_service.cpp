#include "ui/text_font_service.hpp"
#include "ui/font_face_name_index.hpp"
#ifdef PATCHY_HAVE_FONTCONFIG_QUERY
#include "ui/fontconfig_font_class.hpp"
#endif
#include "ui/open_font_catalog.hpp"
#include "ui/psd_font_resolver.hpp"
#include "ui/user_fonts.hpp"
#include "ui/localization.hpp"
#include "ui/ui_font.hpp"
#include "core/font_substitutes.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "psd/psd_text_engine_block.hpp"
#include "psd/psd_text_runs.hpp"

#include <QMutex>
#include <mutex>
#include <QApplication>
#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontInfo>
#include <QGuiApplication>
#include <QHash>
#include <QObject>
#include <QRawFont>
#include <QSet>
#include <QSettings>
#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace patchy::ui {
QString preferred_latin_text_fallback_family() {
  const auto available = QFontDatabase::families();
  for (const auto& candidate : {QStringLiteral("Adobe Arabic"), QStringLiteral("Adobe Clean Serif"),
                                QStringLiteral("Minion Pro"), QStringLiteral("Times New Roman"),
                                QStringLiteral("Georgia"), QStringLiteral("Noto Serif"), QStringLiteral("Arial")}) {
    if (available.contains(candidate, Qt::CaseInsensitive)) {
      return candidate;
    }
  }
  return QApplication::font().family();
}

bool text_family_uses_photoshop_latin_fallback(const QString& family) {
  return family.simplified().compare(QStringLiteral("Noto Naskh Arabic"), Qt::CaseInsensitive) == 0;
}

// compact_text_family_key lives in ui/font_face_name_index.hpp (shared with the name-table index).

namespace {

// The installed families without foundries, looked up by case-folded name and by compact key.
// Rebuilt whenever QFontDatabase::families() lists anything else (a font added at run time).
// The Layers panel asks for every text row's fonts on each rebuild, and folding and keying the
// whole family list per question made that the main cost of a text commit (GitHub issue 686).
struct AvailableTextFamilyIndex {
  QStringList source;
  QStringList plain;
  QHash<QString, QString> by_folded;   // the first plain name with this case fold
  QHash<QString, QString> by_compact;  // the first plain name with this compact key
};

std::optional<QString> indexed_text_family_match(const QStringList& families, const QString& requested) {
  static QMutex mutex;
  static AvailableTextFamilyIndex index;
  const QMutexLocker locker(&mutex);
  if (index.plain.isEmpty() || index.source != families) {
    index = AvailableTextFamilyIndex{};
    index.source = families;
    index.plain = font_families_without_foundries(families);
    index.by_folded.reserve(index.plain.size());
    index.by_compact.reserve(index.plain.size());
    for (const auto& candidate : index.plain) {
      index.by_folded.insert(candidate.toCaseFolded(), candidate);  // names are unique per fold
      if (const auto key = compact_text_family_key(candidate); !key.isEmpty() && !index.by_compact.contains(key)) {
        index.by_compact.insert(key, candidate);
      }
    }
  }
  if (const auto found = index.by_folded.constFind(requested.toCaseFolded()); found != index.by_folded.cend()) {
    return *found;
  }
  const auto requested_key = compact_text_family_key(requested);
  if (requested_key.isEmpty()) {
    return std::nullopt;
  }
  if (const auto found = index.by_compact.constFind(requested_key); found != index.by_compact.cend()) {
    return *found;
  }
  return std::nullopt;
}

}  // namespace

std::optional<QString> available_text_family_match(const QString& family) {
  // Matched and answered without Qt's " [Foundry]" suffix (GitHub issue 646): the picker lists
  // plain names, and a layer or preset saved with "Arial [TMC ]" resolves to "Arial".
  const auto requested = font_family_without_foundry(family.trimmed()).trimmed();
  if (requested.isEmpty()) {
    return std::nullopt;
  }

  const auto families = QFontDatabase::families();
  if (auto match = indexed_text_family_match(families, requested); match.has_value()) {
    return match;
  }
  if (compact_text_family_key(requested).isEmpty()) {
    return std::nullopt;
  }
#ifdef Q_OS_WASM
  const auto requested_key = compact_text_family_key(requested);
  const auto available = font_families_without_foundries(families);
  // The browser has no system fonts, so common system families resolve to
  // their bundled metric-compatible stand-ins instead of raising the
  // missing-font prompt. Only offer an alias whose target family actually
  // exists (a build staged without third_party/fonts-web must not invent
  // families). Committing such a text layer stores the alias family.
  for (const auto& alias : user_fonts::kWasmFamilyAliases) {
    if (compact_text_family_key(QString::fromLatin1(alias.missing)) != requested_key) {
      continue;
    }
    const auto bundled = QString::fromLatin1(alias.bundled);
    for (const auto& candidate : available) {
      if (candidate.compare(bundled, Qt::CaseInsensitive) == 0) {
        return candidate;
      }
    }
  }
#endif
  return std::nullopt;
}

QString canonical_text_display_family(const QString& family) {
  const auto requested = family.trimmed();
  if (requested.isEmpty()) {
    return default_text_family();
  }
  return available_text_family_match(requested).value_or(requested);
}

// The listed family a name actually draws in. Qt's Linux database lists fontconfig's generic
// "Sans Serif" (the application font under a plain Qt theme, as in the Flatpak) as a family of
// its own, yet it draws in DejaVu Sans or Noto Sans; Windows does not list the name and draws a
// substitute. New type stored the generic name, and the first text layer of a session showed the
// missing-font badge (GitHub issue 442). `family` (trimmed) when it resolves to nothing listed.
// For seeding new type: a family a file names stays as named.
QString installed_text_family(const QString& family) {
  const auto requested = family.trimmed();
  if (requested.isEmpty()) {
    return requested;
  }
  QFont probe;
  probe.setFamilies(QStringList{requested});
  if (const auto resolved = available_text_family_match(QFontInfo(probe).family()); resolved.has_value()) {
    return *resolved;
  }
  return available_text_family_match(requested).value_or(requested);
}

// The family new type starts in when nothing else names one: the application font, as an
// installed family (see installed_text_family).
QString default_text_family() {
  return installed_text_family(QApplication::font().family());
}


// A GDI-style name such as "Arial Black" may exist on some platforms only as family "Arial" with
// style "Black" -- the OpenType typographic family/subfamily split the FreeType database uses
// (the Windows database exposes the legacy family directly, so this is a fallback).  Find the
// longest available family that prefixes the requested name and whose remaining words name one
// of that family's styles.
std::optional<AvailableTextFamilyStyle> font_database_family_style_split(const QString& requested) {
  std::optional<AvailableTextFamilyStyle> best;
  for (const auto& candidate : font_families_without_foundries(QFontDatabase::families())) {
    if (candidate.isEmpty() || requested.size() <= candidate.size() ||
        !requested.startsWith(candidate, Qt::CaseInsensitive)) {
      continue;
    }
    const auto separator = requested.at(candidate.size());
    if (separator != QLatin1Char(' ') && separator != QLatin1Char('-')) {
      continue;
    }
    if (best.has_value() && best->family.size() >= candidate.size()) {
      continue;
    }
    const auto style = requested.mid(candidate.size() + 1).trimmed();
    if (style.isEmpty()) {
      continue;
    }
    for (const auto& available_style : QFontDatabase::styles(candidate)) {
      if (available_style.compare(style, Qt::CaseInsensitive) == 0) {
        best = AvailableTextFamilyStyle{candidate, available_style};
        break;
      }
    }
  }
  return best;
}

// The face the platform knows under a name the font database lists neither as a family nor as
// family + face: a full name ("Futura Extra Black BT", which is also what an older PSD reader
// stored for that face), a PostScript name ("FuturaBT-ExtraBlack"), or DirectWrite's own family
// for a legacy face. The PSD reader's DirectWrite lookup answers in the GDI family + subfamily
// the database uses ("Futura XBlk BT" + "Extra Black"); that answer is mapped back onto the
// database, and a face it does not list falls back to the flag face the name implies. Cached
// per name: the lookup scans the system collection, and the options bar asks on every caret
// move. The database can grow after a miss (the headless registry rescue, a user font drop),
// so fontDatabaseChanged clears the cache. Off Windows the platform lookup answers nothing;
// the name-table index below reads only the faces Qt's database holds, so the offscreen
// suites stay hermetic.
std::optional<AvailableTextFamilyStyle> platform_installed_family_style_match(const QString& requested,
                                                                              bool consult_name_tables) {
  // Locked: PDF saves draw text on a worker thread (docs/file-formats-saving.md, "Save progress").
  static QHash<QString, std::optional<AvailableTextFamilyStyle>> cache;
  static QMutex cache_mutex;
  static std::once_flag invalidation_connected;
  if (qGuiApp != nullptr) {
    std::call_once(invalidation_connected, [] {
      QObject::connect(qGuiApp, &QGuiApplication::fontDatabaseChanged, qGuiApp, [] {
        const QMutexLocker lock(&cache_mutex);
        cache.clear();
      });
    });
  }
  const auto cache_key = requested.toCaseFolded() + (consult_name_tables ? QStringLiteral("|names") : QString());
  {
    const QMutexLocker lock(&cache_mutex);
    if (const auto it = cache.constFind(cache_key); it != cache.constEnd()) {
      return *it;
    }
  }
  std::optional<AvailableTextFamilyStyle> match;
  if (const auto installed = psd::installed_font_for_name(requested.toUtf8().toStdString());
      installed.has_value()) {
    const auto family = QString::fromStdString(installed->family).trimmed();
    auto style = QString::fromStdString(installed->style).trimmed();
    auto resolved_family = available_text_family_match(family);
    if (!resolved_family.has_value()) {
      // The reader keeps "family + face" for the faces bold + italic cannot name.
      if (const auto split = font_database_family_style_split(family); split.has_value()) {
        resolved_family = split->family;
        if (style.isEmpty()) {
          style = split->style;
        }
      }
    }
    if (!resolved_family.has_value()) {
      // The database lists the face under another language's name: Qt names fonts for the
      // user's locale, so a Chinese Windows lists DingMao.ttf only by its Chinese family while
      // the reader stores the en-us one (GitHub issue 413).
      for (const auto& name : psd::installed_font_family_names(requested.toUtf8().toStdString())) {
        if (const auto listed = available_text_family_match(QString::fromStdString(name)); listed.has_value()) {
          resolved_family = listed;
          break;
        }
      }
    }
    if (resolved_family.has_value()) {
      if (style.isEmpty()) {
        style = installed->bold ? (installed->italic ? QStringLiteral("Bold Italic") : QStringLiteral("Bold"))
                                : (installed->italic ? QStringLiteral("Italic") : QString());
      }
      QString available_style;
      for (const auto& candidate : QFontDatabase::styles(*resolved_family)) {
        if (candidate.compare(style, Qt::CaseInsensitive) == 0) {
          available_style = candidate;
          break;
        }
      }
      match = AvailableTextFamilyStyle{*resolved_family, available_style};
    }
  }
  if (!match.has_value() && consult_name_tables) {
    // The registered faces' own name tables: the PostScript name, full name or Windows (GDI)
    // family a PSD stores can name a face whose database family is something else entirely
    // (CoreText lists Bitstream's FUTURABC.TTF as "Futura" + "Bold"; the file and Photoshop
    // call it "Futura BdCn BT"). See ui/font_face_name_index.hpp.
    if (const auto indexed = font_face_for_name_table_name(requested); indexed.has_value()) {
      match = AvailableTextFamilyStyle{indexed->family, indexed->style};
    }
  }
  {
    const QMutexLocker lock(&cache_mutex);
    cache.insert(cache_key, match);
  }
  return match;
}

// The family + face a display name resolves to when it is not a family of its own. The
// database's family + face split first ("Arial Black" -> "Arial"/"Black"); a name the database
// cannot split is asked of the platform (full names, PostScript names, DirectWrite families).
// The returned style can be empty when the platform vouches for the family but the database
// lists no such face; callers then render the family's flag face. `consult_name_tables` adds
// the registered faces' own name tables as the last resort (font_face_for_name_table_name);
// the PSD reader's resolver turns it off so imported metadata keeps the same family string on
// every platform and only rendering learns the platform's name for the face.
std::optional<AvailableTextFamilyStyle> available_text_family_style_match(const QString& family,
                                                                          bool consult_name_tables) {
  const auto requested = family.trimmed();
  if (requested.isEmpty()) {
    return std::nullopt;
  }
  if (const auto split = font_database_family_style_split(requested); split.has_value()) {
    return split;
  }
  return platform_installed_family_style_match(requested, consult_name_tables);
}

// Bold/italic as the style NAME describes them, so the flags every downstream reader still uses
// keep agreeing with the face the picker selected.

// English-substring fallback for style names the font database cannot vouch for (a face carried
// over from another machine, or a family that is not installed here at all).
TextStyleFlags text_style_flags_for_name(const QString& style) {
  const auto key = style.trimmed().toCaseFolded();
  TextStyleFlags flags;
  flags.bold = key.contains(QStringLiteral("bold")) || key.contains(QStringLiteral("black")) ||
               key.contains(QStringLiteral("heavy"));
  flags.italic = key.contains(QStringLiteral("italic")) || key.contains(QStringLiteral("oblique"));
  return flags;
}

// The family whose faces the font database should be asked about. A display family can be a
// face-baked name: the PSD reader keeps "family + face" for faces the flags cannot express
// ("ITC Lubalin Graph Demi"), and older imports left names like "Bookman Old Style Italic"
// behind. The database only lists faces under the SPLIT base family; asked with the unsplit
// name it answers nothing at all, which is what emptied the style picker down to a lone
// Regular row and made Bold/Italic divert to faux.
QString text_style_query_family(const QString& family) {
  const auto resolved = canonical_text_display_family(family);
  if (available_text_family_match(resolved).has_value()) {
    return resolved;
  }
  if (const auto split = available_text_family_style_match(resolved); split.has_value()) {
    return split->family;
  }
  return resolved;
}

namespace {

// The database's weight and italic for each of `styles` of `query_family` (a resolved family,
// text_style_query_family); a face it does not list keeps an unknown weight.
std::vector<TextStyleSortFacts> text_style_sort_facts(const QString& query_family, const QStringList& styles) {
  std::vector<TextStyleSortFacts> facts;
  facts.reserve(static_cast<std::size_t>(styles.size()));
  for (const auto& style : styles) {
    TextStyleSortFacts face;
    face.style = style;
    if (!query_family.isEmpty()) {
      face.weight = QFontDatabase::weight(query_family, style);
      face.italic = QFontDatabase::italic(query_family, style);
    }
    facts.push_back(std::move(face));
  }
  return facts;
}

}  // namespace

QStringList available_text_family_styles(const QString& family) {
  // Rebuilt on every caret move via the options-bar sync, so cache per family. User font drops
  // and the registry fallback registration both fire fontDatabaseChanged, which resets it.
  static QHash<QString, QStringList> cache;
  static QMutex cache_mutex;  // PDF saves draw text on a worker thread
  static std::once_flag invalidation_connected;
  if (qGuiApp != nullptr) {
    std::call_once(invalidation_connected, [] {
      QObject::connect(qGuiApp, &QGuiApplication::fontDatabaseChanged, qGuiApp, [] {
        const QMutexLocker lock(&cache_mutex);
        cache.clear();
      });
    });
  }
  const auto resolved = canonical_text_display_family(family);
  const auto cache_key = resolved.toCaseFolded();
  const QMutexLocker lock(&cache_mutex);
  if (const auto it = cache.constFind(cache_key); it != cache.constEnd()) {
    return *it;
  }
  // A family that is not installed at all has no style list to report, and the substitute Qt
  // picks honours the plain bold/italic flags perfectly well. Offer the four standard faces so
  // the picker stays usable and Bold/Italic do NOT divert to faux -- synthesizing on top of a
  // substituted face would be a second helping of the wrong thing.
  if (!available_text_family_match(resolved).has_value() &&
      !available_text_family_style_match(resolved).has_value()) {
    const QStringList fallback{QStringLiteral("Regular"), QStringLiteral("Italic"),
                               QStringLiteral("Bold"), QStringLiteral("Bold Italic")};
    cache.insert(cache_key, fallback);
    return fallback;
  }
  const auto query_family = text_style_query_family(resolved);
  auto styles = QFontDatabase::styles(query_family);
  // Qt's Windows database fills a family's faces in lazily. Push the four flag combinations
  // through the matcher to force population, folding in the REAL faces they resolve to
  // (QRawFont reports the matched face where QFontInfo may echo the requested one back); a
  // family with no italic still answers Regular here, so the list is only completed, never
  // invented.
  for (const auto& flags : {std::pair{false, false}, std::pair{true, false}, std::pair{false, true},
                            std::pair{true, true}}) {
    QFont probe(query_family);
    probe.setBold(flags.first);
    probe.setItalic(flags.second);
    const auto raw = QRawFont::fromFont(probe);
    if (raw.familyName().compare(query_family, Qt::CaseInsensitive) != 0) {
      continue;  // substituted; it says nothing about this family
    }
    const auto style = raw.styleName().trimmed();
    if (!style.isEmpty() && !styles.contains(style, Qt::CaseInsensitive)) {
      styles.append(style);
    }
  }
  // The probes forced the family's population, so ask once more for the faces only the
  // database knows about (Light, Semibold, Black and friends are beyond what four flag
  // probes can name).
  for (const auto& style : QFontDatabase::styles(query_family)) {
    if (!styles.contains(style, Qt::CaseInsensitive)) {
      styles.append(style);
    }
  }
  const auto ordered = text_styles_in_photoshop_order(text_style_sort_facts(query_family, styles));
  cache.insert(cache_key, ordered);
  return ordered;
}

namespace {

struct TextStyleWord {
  QLatin1StringView word;
  int value;
};

// Width words of a face name (spaces, hyphens and underscores removed, case folded) and their
// QFont::Stretch percentage. Compound words come before the words they contain.
constexpr TextStyleWord kTextStyleWidthWords[] = {
    {QLatin1StringView("ultracondensed"), 50},  {QLatin1StringView("ultracompressed"), 50},
    {QLatin1StringView("ultranarrow"), 50},     {QLatin1StringView("extracondensed"), 62},
    {QLatin1StringView("extracompressed"), 62}, {QLatin1StringView("extranarrow"), 62},
    {QLatin1StringView("semicondensed"), 87},   {QLatin1StringView("semicompressed"), 87},
    {QLatin1StringView("seminarrow"), 87},      {QLatin1StringView("condensed"), 75},
    {QLatin1StringView("compressed"), 75},      {QLatin1StringView("narrow"), 75},
    {QLatin1StringView("ultraexpanded"), 200},  {QLatin1StringView("ultraextended"), 200},
    {QLatin1StringView("ultrawide"), 200},      {QLatin1StringView("extraexpanded"), 150},
    {QLatin1StringView("extraextended"), 150},  {QLatin1StringView("extrawide"), 150},
    {QLatin1StringView("semiexpanded"), 112},   {QLatin1StringView("semiextended"), 112},
    {QLatin1StringView("semiwide"), 112},       {QLatin1StringView("expanded"), 125},
    {QLatin1StringView("extended"), 125},       {QLatin1StringView("wide"), 125},
};

// Weight words and their OpenType weight, compound words first ("extralight" before "light",
// "semibold" before "bold"). A name with none of them is the regular weight.
constexpr TextStyleWord kTextStyleWeightWords[] = {
    {QLatin1StringView("extrablack"), 950}, {QLatin1StringView("ultrablack"), 950},
    {QLatin1StringView("extralight"), 200}, {QLatin1StringView("ultralight"), 200},
    {QLatin1StringView("extrabold"), 800},  {QLatin1StringView("ultrabold"), 800},
    {QLatin1StringView("semibold"), 600},   {QLatin1StringView("demibold"), 600},
    {QLatin1StringView("semilight"), 350},  {QLatin1StringView("demilight"), 350},
    {QLatin1StringView("hairline"), 100},   {QLatin1StringView("thin"), 100},
    {QLatin1StringView("light"), 300},      {QLatin1StringView("medium"), 500},
    {QLatin1StringView("bold"), 700},       {QLatin1StringView("black"), 900},
    {QLatin1StringView("heavy"), 900},      {QLatin1StringView("demi"), 600},
};

}  // namespace

// Photoshop's style list order (GitHub issue 649, from the reporter's Photoshop screenshot of
// Roboto): upright faces before italic ones, within each the normal width before the condensed
// and then the expanded widths, and within each width block the weight from Thin to Black.
// Regular has no special place: it sits at weight 400 of the upright normal block.
TextStyleOrderKey text_style_order_key(const TextStyleSortFacts& facts) {
  auto words = facts.style.toCaseFolded();
  words.remove(QLatin1Char(' '));
  words.remove(QLatin1Char('-'));
  words.remove(QLatin1Char('_'));
  TextStyleOrderKey key;
  const bool italic = facts.italic || words.contains(QLatin1StringView("italic")) ||
                      words.contains(QLatin1StringView("oblique"));
  key.italic = italic ? 1 : 0;
  int stretch = 100;
  for (const auto& width : kTextStyleWidthWords) {
    if (const auto at = words.indexOf(width.word); at >= 0) {
      stretch = width.value;
      words.remove(at, width.word.size());  // "ExtraCondensed Light" must not read as ExtraLight
      break;
    }
  }
  // Normal width first, then the condensed widths nearest normal first, then the expanded ones.
  key.width_block = stretch == 100 ? 0 : (stretch < 100 ? 100 - stretch : stretch);
  if (facts.weight > 0) {
    key.weight = facts.weight;
  } else {
    for (const auto& weight : kTextStyleWeightWords) {
      if (words.contains(weight.word)) {
        key.weight = weight.value;
        break;
      }
    }
  }
  return key;
}

// Sorts faces by text_style_order_key; equal keys fall back to the name, so the order never
// depends on the database's listing order.
QStringList text_styles_in_photoshop_order(std::vector<TextStyleSortFacts> faces) {
  std::vector<std::pair<TextStyleOrderKey, QString>> keyed;
  keyed.reserve(faces.size());
  for (auto& face : faces) {
    const auto key = text_style_order_key(face);
    keyed.emplace_back(key, std::move(face.style));
  }
  std::sort(keyed.begin(), keyed.end(), [](const auto& left, const auto& right) {
    const auto& a = left.first;
    const auto& b = right.first;
    if (a.italic != b.italic) {
      return a.italic < b.italic;
    }
    if (a.width_block != b.width_block) {
      return a.width_block < b.width_block;
    }
    if (a.weight != b.weight) {
      return a.weight < b.weight;
    }
    if (const auto folded = left.second.compare(right.second, Qt::CaseInsensitive); folded != 0) {
      return folded < 0;
    }
    return left.second < right.second;
  });
  QStringList ordered;
  ordered.reserve(static_cast<qsizetype>(keyed.size()));
  for (auto& entry : keyed) {
    ordered.append(std::move(entry.second));
  }
  return ordered;
}

// `styles` of the display family `family` in Photoshop's order, with the database's weight and
// italic for each face it lists.
QStringList order_text_family_styles(const QString& family, const QStringList& styles) {
  return text_styles_in_photoshop_order(text_style_sort_facts(text_style_query_family(family), styles));
}

// Bold/italic as the face name AND the font database describe them, unioned. The name is
// authoritative when it names an axis: the database compares declared weights against
// QFont::Bold (700), and families like Bookman Old Style declare their whole line light
// (Regular 300, Bold 600 on the Windows database), so bold() answers FALSE for their real
// Bold faces and a DB-only reading collapsed a "Bold Italic" pick to plain italic. The
// database still ADDS axes the English substring cannot read (localized face names).
TextStyleFlags text_style_flags_for_style(const QString& family, const QString& style) {
  auto flags = text_style_flags_for_name(style);
  const auto requested = style.trimmed();
  if (!requested.isEmpty() && (!flags.bold || !flags.italic)) {
    const auto query_family = text_style_query_family(family);
    for (const auto& available : QFontDatabase::styles(query_family)) {
      if (available.compare(requested, Qt::CaseInsensitive) == 0) {
        flags.bold = flags.bold || QFontDatabase::bold(query_family, available);
        flags.italic = flags.italic || QFontDatabase::italic(query_family, available);
        break;
      }
    }
  }
  return flags;
}

// Whether bold + italic can already say everything this face name says. Mirrors the PSD
// reader's face_name_is_flag_expressible list: picks from this set live in the flags with NO
// recorded style, so ordinary Bold/Italic text stays on runs v3/v4 and round-trips byte-stable.
// "Plain" and "Roman" are older fonts' names for the upright regular face.
bool text_style_is_flag_expressible(const QString& style) {
  const auto key = style.trimmed().toCaseFolded();
  for (const auto& expressible :
       {QStringLiteral("regular"), QStringLiteral("normal"), QStringLiteral("plain"),
        QStringLiteral("roman"), QStringLiteral("bold"), QStringLiteral("italic"),
        QStringLiteral("oblique"), QStringLiteral("bold italic"), QStringLiteral("italic bold"),
        QStringLiteral("bold oblique")}) {
    if (key == expressible) {
      return true;
    }
  }
  return false;
}

#ifndef Q_OS_WASM
// DirectWrite's off-Windows stand-in for resolving a PSD PostScript font name, installed
// into the PSD reader by install_font_database_psd_font_resolver. The humanized name is
// looked up in the font database as a whole family (CoreText files heavy faces under
// their own name, "Arial Black") or as a family + style split (a FreeType database files
// the same face as family "Arial" with style "Black") -- the same two shapes the
// renderer's matchers resolve. The output rules mirror the DirectWrite resolver so a
// document imported off Windows carries the same family/style/flags a Windows import
// would; nullopt hands the name to the suffix heuristic exactly as before.
std::optional<psd::ResolvedPhotoshopFont> font_database_resolved_photoshop_font(
    std::string_view font_name) {
  const auto humanized =
      QString::fromStdString(psd::humanized_postscript_font_name(font_name)).trimmed();
  if (humanized.isEmpty()) {
    return std::nullopt;
  }
  if (const auto family = available_text_family_match(humanized); family.has_value()) {
    // The whole name is an installed family. The heuristic's flags still ride along so a
    // machine WITHOUT the face reading the saved document falls back to Bold, exactly as
    // a Windows import records (family "Arial Black" + bold). Where the face exists the
    // flag is inert: Qt only synthesizes bold onto faces lighter than the request.
    const auto heuristic = psd::heuristic_resolved_photoshop_font(font_name);
    return psd::ResolvedPhotoshopFont{family->toStdString(), std::string(), heuristic.bold,
                                      heuristic.italic};
  }
  // Database names only: a face the name-table index alone can find keeps the humanized
  // name in the metadata (identical on every platform) and resolves at render time.
  const auto split = available_text_family_style_match(humanized, /*consult_name_tables*/ false);
  if (!split.has_value()) {
    return std::nullopt;
  }
  const auto name_flags = text_style_flags_for_name(split->style);
  const bool italic = name_flags.italic || QFontDatabase::italic(split->family, split->style);
  if (text_style_is_flag_expressible(split->style)) {
    // A face the flags can express is never baked into the family (the Bookman rule in
    // the DirectWrite resolver), so ordinary imports stay on runs v3/v4.
    const bool bold = name_flags.bold || QFontDatabase::bold(split->family, split->style);
    return psd::ResolvedPhotoshopFont{split->family.toStdString(), std::string(), bold, italic};
  }
  const auto weight = QFontDatabase::weight(split->family, split->style);
  const auto compound = split->family + QLatin1Char(' ') + split->style;
  if (weight >= QFont::ExtraBold) {
    // Black/Heavy keeps its full display name plus the bold flag as the
    // uninstalled-face fallback, mirroring the DirectWrite weight >= 800 branch.
    return psd::ResolvedPhotoshopFont{compound.toStdString(), split->style.toStdString(), true,
                                      italic};
  }
  if (weight >= 0 && weight != QFont::Normal && weight != QFont::Bold) {
    // Only Regular and Bold survive flattening into family + flags; every other weight
    // keeps its real face, and the bold flag stays OFF because the name already carries
    // the weight (setting both would synthesize on top of the face).
    return psd::ResolvedPhotoshopFont{compound.toStdString(), split->style.toStdString(), false,
                                      italic};
  }
  return psd::ResolvedPhotoshopFont{split->family.toStdString(), split->style.toStdString(),
                                    name_flags.bold || weight >= QFont::DemiBold, italic};
}
#endif

// The face name the bold/italic flags describe, used when a run records no explicit style.
QString text_style_name_for_flags(bool bold, bool italic) {
  if (bold && italic) {
    return QStringLiteral("Bold Italic");
  }
  if (bold) {
    return QStringLiteral("Bold");
  }
  if (italic) {
    return QStringLiteral("Italic");
  }
  return {};
}

// Whether the family really ships a bold (or italic) face at all. Asked ONE AXIS AT A TIME on
// purpose: Century Gothic has Bold and no Italic, so Ctrl+B must still take the real Bold face
// while Ctrl+I falls back to the synthetic slant -- which is also what Photoshop does with that
// pair. When the face is missing entirely the toggle has nothing to select (Qt hands back
// Regular and it looks broken), so it applies the FAUX version instead.
bool family_offers_face_axis(const QString& family, bool bold_axis) {
  for (const auto& style : available_text_family_styles(family)) {
    const auto flags = text_style_flags_for_style(family, style);
    if (bold_axis ? flags.bold : flags.italic) {
      return true;
    }
  }
  return false;
}

// The face the flags describe once the axes the family cannot supply are dropped: bold + italic
// on Century Gothic (Bold, no Italic) really IS the "Bold" face plus a synthetic slant, so the
// picker must show Bold rather than fall back to Regular hunting for a "Bold Italic" that does
// not exist.
QString real_face_style_name(const QString& family, bool bold, bool italic) {
  return text_style_name_for_flags(bold && family_offers_face_axis(family, true),
                                   italic && family_offers_face_axis(family, false));
}

// Whether `family` can draw ANY of the characters it is being asked for. A family that resolves
// in the font database but covers none of them is missing in every way the user cares about: Qt
// falls through to some other face for every glyph, so the layer silently renders in a different
// typeface. Patchy's own bundled Noto Naskh Arabic is the case that forced this -- the family
// exists (it ships in third_party/fonts), but its cmap holds no Latin letters at all (space, ! ,
// . : and the digits are the whole ASCII coverage), so a Latin type layer set in it came up
// "font available" and then rendered entirely in the Latin fallback.
//
// Deliberately "any", not "all": a face missing one exotic glyph is a normal per-glyph fallback,
// not a missing font, and crying wolf there would put a warning on half the corpus. Probed
// without the run's bold/italic because coverage differences between styles of one family are
// vanishingly rare and a false "available" is the quiet direction.
// The writing system Qt matches a character through, so the probe below asks the font database
// the same question the renderer will. Unmapped scripts fall back to Any, which is the quiet
// answer (Han deliberately: a Japanese face claims Japanese, not SimplifiedChinese, and guessing
// between them would invent missing fonts).
QFontDatabase::WritingSystem writing_system_for_character(QChar character) {
  switch (character.script()) {
    case QChar::Script_Latin:
      return QFontDatabase::Latin;
    case QChar::Script_Greek:
      return QFontDatabase::Greek;
    case QChar::Script_Cyrillic:
      return QFontDatabase::Cyrillic;
    case QChar::Script_Arabic:
      return QFontDatabase::Arabic;
    case QChar::Script_Hebrew:
      return QFontDatabase::Hebrew;
    case QChar::Script_Thai:
      return QFontDatabase::Thai;
    case QChar::Script_Devanagari:
      return QFontDatabase::Devanagari;
    case QChar::Script_Hiragana:
    case QChar::Script_Katakana:
      return QFontDatabase::Japanese;
    case QChar::Script_Hangul:
      return QFontDatabase::Korean;
    default:
      return QFontDatabase::Any;
  }
}

// Whether the font database holds at least one family that can draw `system`. A "yes" is
// cached for the process: application fonts are only ever added, never removed, so it cannot go
// stale, while a "no" is asked again in case a later registration (the registry rescue, a user
// font) filled the gap. Locked: the editable-PDF save worker draws text too.
bool writing_system_has_any_family(QFontDatabase::WritingSystem system) {
  static QSet<int> covered;
  static QMutex covered_mutex;
  const auto key = static_cast<int>(system);
  {
    const QMutexLocker lock(&covered_mutex);
    if (covered.contains(key)) {
      return true;
    }
  }
  if (QFontDatabase::families(system).isEmpty()) {
    return false;
  }
  const QMutexLocker lock(&covered_mutex);
  covered.insert(key);
  return true;
}

bool text_family_draws_any_of(const QString& family, const QString& demanded) {
  const auto requested = family.trimmed();
  if (requested.isEmpty() || demanded.isEmpty()) {
    return true;
  }
  // The face Qt would hand this family for a given writing system. Asking QRawFont WITHOUT the
  // writing system is useless here: it resolves through the default script, so a family that
  // cannot draw Latin quietly comes back as the Latin fallback and reports full coverage. The
  // family name of what comes back is the whole signal -- if Qt handed us a different family,
  // that is exactly the silent substitution the user is being warned about.
  auto expected = requested;
  if (const auto match = available_text_family_match(requested); match.has_value()) {
    expected = *match;
  } else if (const auto style_match = available_text_family_style_match(requested); style_match.has_value()) {
    expected = style_match->family;
  }
  // A listed name that stands for another face, like fontconfig's "Sans Serif" (GitHub issue
  // 442): the face it resolves to is the font asked for, not a substitute. Only for a listed name,
  // so a missing family never passes as the face Qt substitutes for it.
  if (available_text_family_match(expected).has_value()) {
    expected = installed_text_family(expected);
  }
  const auto probe_draws = [&demanded, &expected](const QFont& probe) {
    QHash<int, QRawFont> faces;
    bool tested_any = false;
    for (const auto character : demanded) {
      // Surrogates cannot be tested one half at a time, and whitespace/controls are drawn by
      // nobody -- neither proves nor disproves coverage.
      if (character.isSpace() || character.isSurrogate() || character.category() == QChar::Other_Control) {
        continue;
      }
      const auto system = writing_system_for_character(character);
      tested_any = true;
      auto found = faces.find(static_cast<int>(system));
      if (found == faces.end()) {
        found = faces.insert(static_cast<int>(system), QRawFont::fromFont(probe, system));
      }
      const auto& face = *found;
      if (!face.isValid()) {
        return true;  // nothing to interrogate; stay quiet rather than guess
      }
      // When NO registered family covers the writing system, Qt resolves the request to its
      // glyph-box engine, whose family list is empty, and QRawFont::familyName() indexes that list
      // without a check (an access violation, seen with Thai and Japanese text in --headless runs
      // and in the offscreen suite, where only the bundled and rescued faces exist). Nothing can
      // draw the character, which is exactly the fallthrough case below.
      if (!writing_system_has_any_family(system)) {
        continue;
      }
      if (face.familyName().compare(expected, Qt::CaseInsensitive) != 0) {
        continue;  // Qt already fell through to another family for this character
      }
      if (face.supportsCharacter(character)) {
        return true;
      }
    }
    return !tested_any;
  };
  QFont probe;
  probe.setFamilies(QStringList{expected});
  probe.setPixelSize(32);
  if (probe_draws(probe)) {
    return true;
  }
  // The plain probe asks for a Regular face. A family that has none (only Bold registered, a
  // display family that ships a single heavy face) can lose that request to another family that
  // does cover the script, which read as "this font cannot draw Arabic" for Noto Naskh Arabic
  // Bold registered alone. Before calling the family glyphless, ask each face it really has.
  for (const auto& style : QFontDatabase::styles(expected)) {
    auto styled = QFontDatabase::font(expected, style, 12);
    styled.setPixelSize(32);
    if (probe_draws(styled)) {
      return true;
    }
  }
  return false;
}

bool try_register_missing_system_font_family(const QString& family);

// `demanded` is the text this family actually has to draw; pass it empty to check availability
// alone. With `no_glyphs`, a family that is installed but cannot draw the text lands there
// instead of in `missing`, so a message can name the real cause.
void append_missing_text_family(QStringList& missing, const QString& family, const QString& demanded,
                                QStringList* no_glyphs) {
  const auto requested = family.trimmed();
  if (requested.isEmpty() || requested.compare(QStringLiteral("PSD Text"), Qt::CaseInsensitive) == 0) {
    return;
  }
  bool resolves = available_text_family_match(requested).has_value() ||
                  available_text_family_style_match(requested).has_value();
  if (!resolves && try_register_missing_system_font_family(requested)) {
    // A font Windows has but Qt's database skipped is not missing: the render path registers it
    // from the registry, so the warning has to ask the same question or it fires on an
    // installed font (a no-op under the offscreen platform, exactly like the render rescue).
    resolves = available_text_family_match(requested).has_value() ||
               available_text_family_style_match(requested).has_value();
  }
  if (resolves && text_family_draws_any_of(requested, demanded)) {
    return;
  }

  auto& list = resolves && no_glyphs != nullptr ? *no_glyphs : missing;
  const auto requested_key = compact_text_family_key(requested);
  const bool already_listed = std::any_of(list.begin(), list.end(), [&requested, &requested_key](const QString& item) {
    return item.compare(requested, Qt::CaseInsensitive) == 0 ||
           (!requested_key.isEmpty() && compact_text_family_key(item) == requested_key);
  });
  if (!already_listed) {
    list.push_back(requested);
  }
}

// Families the layer names that cannot draw its glyphs -- absent from the font database, or
// present with no coverage for the characters they are asked for. Each run is checked against
// its OWN slice of the text, so a run whose face genuinely covers its characters never drags a
// warning in from a sibling run.
QStringList missing_text_families_for_psd_raster_preview(const QString& primary_family, const QString& runs_text,
                                                          const QString& text, QStringList* no_glyphs) {
  QStringList missing;
  append_missing_text_family(missing, primary_family, text, no_glyphs);

  const auto lines = runs_text.split(QLatin1Char('\n'));
  for (const auto& raw_line : lines) {
    const auto line = raw_line.trimmed();
    if (line.isEmpty() || line.startsWith(QLatin1Char('v'))) {
      continue;
    }
    const auto fields = line.split(QLatin1Char('\t'));
    if (fields.size() < 7) {
      continue;
    }
    bool start_ok = false;
    bool length_ok = false;
    const auto start = std::clamp(fields[0].toInt(&start_ok), 0, static_cast<int>(text.size()));
    const auto length = std::max(0, fields[1].toInt(&length_ok));
    const auto demanded = start_ok && length_ok ? text.mid(start, length) : text;
    append_missing_text_family(missing, QString::fromUtf8(QByteArray::fromPercentEncoding(fields[6].toLatin1())),
                               demanded, no_glyphs);
  }
  return missing;
}

QString display_text_family_from_font(const QFont& font) {
  const auto families = font.families();
  if (families.size() >= 2 && text_family_uses_photoshop_latin_fallback(families.at(1))) {
    return families.at(1);
  }
  const auto family = font.family().trimmed();
  return family.isEmpty() ? default_text_family() : family;
}

// The installed table substitute a family that is not installed renders in (GitHub issue 463), or
// empty. Every text render asks, so it is cached; fontDatabaseChanged clears it. Locked: PDF saves
// draw text on a worker thread.
namespace {
QString render_substitute_for_missing_family(const QString& display_family) {
  static QHash<QString, QString> cache;
  static QMutex cache_mutex;
  static std::once_flag invalidation_connected;
  if (qGuiApp != nullptr) {
    std::call_once(invalidation_connected, [] {
      QObject::connect(qGuiApp, &QGuiApplication::fontDatabaseChanged, qGuiApp, [] {
        const QMutexLocker lock(&cache_mutex);
        cache.clear();
      });
    });
  }
  const auto key = display_family.trimmed().toCaseFolded();
  {
    const QMutexLocker lock(&cache_mutex);
    if (const auto it = cache.constFind(key); it != cache.constEnd()) {
      return *it;
    }
  }
  QString substitute;
  if (!key.isEmpty() && !available_text_family_match(display_family).has_value() &&
      !available_text_family_style_match(display_family).has_value()) {
    if (const auto substitutes = installed_text_font_substitutes(display_family); !substitutes.empty()) {
      substitute = substitutes.front().family;
    }
#ifdef Q_OS_WASM
    // The browser has no fallback of its own: without this the Chinese, Japanese and Korean
    // families that follow (below) would draw plain Latin text too.
    if (substitute.isEmpty()) {
      substitute = default_text_family();
    }
#endif
  }
  const QMutexLocker lock(&cache_mutex);
  cache.insert(key, substitute);
  return substitute;
}
}  // namespace

QStringList render_text_families_for_display_family(const QString& family) {
  const auto display_family = canonical_text_display_family(family);
  QStringList families;
  if (text_family_uses_photoshop_latin_fallback(display_family)) {
    families = QStringList{preferred_latin_text_fallback_family(), display_family};
  } else {
    families = QStringList{display_family};
  }
  // A missing family draws in the table's substitute (a metric match keeps the line breaks) while
  // the run still names the family it asked for: QFont::family() stays the first entry.
  if (const auto substitute = render_substitute_for_missing_family(display_family); !substitute.isEmpty()) {
    families.append(substitute);
  }
#ifdef Q_OS_WASM
  // Per-glyph CJK fallback: CJK text typed into any Latin-only face renders
  // through the bundled Noto Sans JP/SC/TC instead of tofu (no system fonts
  // exist for Qt's own fallback machinery in the browser). The order follows
  // the UI language, which is the best guess available for which script's
  // glyph shapes the author wants (see wasm_cjk_fallback_families).
  for (const auto& fallback :
       wasm_cjk_fallback_families(LocalizationManager::instance().current_language())) {
    if (!families.contains(fallback, Qt::CaseInsensitive)) {
      families.append(fallback);
    }
  }
#endif
  return families;
}

// The family Qt actually draws `family` with when the family itself is missing: the face already
// on the canvas and named in the options bar (Windows resolves an unknown family through its own
// substitution chain, usually to Tahoma). An edit session has to move ONTO that face, because a
// commit that stored the missing name back would re-render in the substitute and leave the layer
// still flagged as missing its font -- adding one letter to such a layer brought the layer-panel
// warning badge straight back. Returns `family` unchanged when it can draw `demanded` itself, and
// when nothing installed can (the layer honestly still has a font problem).
// The compact key the missing-font check dedupes by, so "LiberationSans" in one run and
// "Liberation Sans" in another take the same replacement.
QString text_font_replacement_key(const QString& family) {
  const auto compact = compact_text_family_key(family);
  return compact.isEmpty() ? family.trimmed().toCaseFolded() : compact;
}

// The table's installed pairs for `family` (metric, then newer release, then look-alike); see
// installed_text_font_substitutes.
static std::vector<TextFontSubstitute> table_text_font_substitutes(const QString& family, const QString& demanded) {
  std::vector<TextFontSubstitute> substitutes;
  const auto utf8 = family.trimmed().toUtf8();
  const auto lookup = find_font_substitutes(std::string_view(utf8.constData(), static_cast<std::size_t>(utf8.size())));
  if (!lookup.has_value() || lookup->entry == nullptr) {
    return substitutes;
  }
  const auto installed_family = [](std::string_view candidate) {
    return available_text_family_match(
        QString::fromUtf8(candidate.data(), static_cast<qsizetype>(candidate.size())));
  };
  // The face a face-baked request names beyond what bold + italic express ("Semibold" in "Myriad
  // Pro Semibold"). PostScript suffixes ("BoldMT") and flag faces leave it to the run's flags.
  auto face = QString::fromStdString(lookup->style).trimmed();
  for (const auto& suffix : {QStringLiteral("PSMT"), QStringLiteral("MT")}) {
    if (face.endsWith(suffix, Qt::CaseInsensitive)) {
      face.chop(suffix.size());
      break;
    }
  }
  face = face.trimmed();
  const bool face_needs_family = !face.isEmpty() && !text_style_is_flag_expressible(face) &&
                                 face.compare(QStringLiteral("It"), Qt::CaseInsensitive) != 0 &&
                                 face.compare(QStringLiteral("BoldIt"), Qt::CaseInsensitive) != 0;
  const auto ranked = rank_font_substitutes(
      *lookup->entry, [&installed_family](std::string_view candidate) { return installed_family(candidate).has_value(); });
  for (const auto& suggestion : ranked) {
    const auto installed = installed_family(suggestion.family);
    if (!installed.has_value()) {
      continue;
    }
    TextFontSubstitute substitute{*installed, *installed, suggestion.match};
    if (face_needs_family) {
      const auto with_face = *installed + QLatin1Char(' ') + face;
      if (available_text_family_match(with_face).has_value() ||
          available_text_family_style_match(with_face, false).has_value()) {
        substitute.face_family = with_face;
      } else {
        // Another face of the substitute: neither its widths nor the requested face's design.
        substitute.match = FontSubstituteMatch::lookalike;
      }
    }
    QStringList missing;
    append_missing_text_family(missing, substitute.face_family, demanded);
    if (missing.isEmpty()) {
      substitutes.push_back(substitute);
    }
  }
  // A face fallback can demote a metric match or a newer release below a pair that kept its face.
  // The enum lists the kinds best first.
  std::stable_sort(substitutes.begin(), substitutes.end(),
                   [](const TextFontSubstitute& a, const TextFontSubstitute& b) { return a.match < b.match; });
  return substitutes;
}

FontClass text_font_class(const QString& family) {
  const auto utf8 = family.trimmed().toUtf8();
  const std::string_view name(utf8.constData(), static_cast<std::size_t>(utf8.size()));
  if (name.empty()) {
    return FontClass::unknown;
  }
  if (const auto found = find_font_substitutes(name); found.has_value() && found->entry != nullptr) {
    return found->entry->font_class;
  }
  // A symbol font's name ("Wingdings 2") outranks fontconfig, which knows no symbol type and
  // could still give it a text generic.
  const auto named = classify_font_name_words(name);
  if (named == FontClass::symbol) {
    return named;
  }
#ifdef PATCHY_HAVE_FONTCONFIG_QUERY
  // fontconfig's own rules (45-latin.conf) first; its catch-all sans-serif says nothing.
  if (const auto answer = fontconfig_font_class(name); answer.has_value() && answer->definite) {
    return answer->font_class;
  }
#endif
  return named;
}

// An installed family of `family`'s font type that draws `demanded`: on Linux fontconfig's order
// for the type first, then the built-in defaults (Times New Roman, Liberation Serif, ...).
static std::optional<TextFontSubstitute> same_type_text_font_substitute(const QString& family,
                                                                        const QString& demanded) {
  const auto font_class = text_font_class(family);
  QStringList candidates;
#ifdef PATCHY_HAVE_FONTCONFIG_QUERY
  for (const auto& name : fontconfig_families_for_class(font_class)) {
    candidates.push_back(QString::fromStdString(name));
  }
#endif
  for (const auto name : same_class_default_families(font_class)) {
    candidates.push_back(QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size())));
  }
  const auto requested_key = text_font_replacement_key(family);
  for (const auto& candidate : candidates) {
    const auto installed = available_text_family_match(candidate);
    if (!installed.has_value() || text_font_replacement_key(*installed) == requested_key) {
      continue;
    }
    QStringList missing;
    append_missing_text_family(missing, *installed, demanded);
    if (missing.isEmpty()) {
      return TextFontSubstitute{*installed, *installed, FontSubstituteMatch::lookalike, font_class};
    }
  }
  return std::nullopt;
}

std::vector<TextFontSubstitute> installed_text_font_substitutes(const QString& family, const QString& demanded) {
  auto substitutes = table_text_font_substitutes(family, demanded);
  const auto listed = [&substitutes](const QString& candidate) {
    const auto key = text_font_replacement_key(candidate);
    return std::ranges::any_of(substitutes, [&key](const TextFontSubstitute& substitute) {
      return text_font_replacement_key(substitute.family) == key;
    });
  };
  // Then the open fonts measured as looking like it (docs/open-fonts.md, "Stand-ins"), when one was
  // downloaded or is installed. Never for a symbol font: its codes draw pictures.
  if (text_font_class(family) != FontClass::symbol) {
    for (const auto& stand_in : open_fonts::stand_ins(family)) {
      const auto installed = available_text_family_match(stand_in.family);
      if (!installed.has_value() || listed(*installed)) {
        continue;
      }
      QStringList missing;
      append_missing_text_family(missing, *installed, demanded);
      if (missing.isEmpty()) {
        substitutes.push_back(
            TextFontSubstitute{*installed, *installed, FontSubstituteMatch::lookalike, FontClass::unknown, true});
      }
    }
  }
  if (auto same_type = same_type_text_font_substitute(family, demanded); same_type.has_value()) {
    if (!listed(same_type->family)) {
      substitutes.push_back(*same_type);
    }
  }
  return substitutes;
}

QString substituted_text_family(const QString& family, const QString& demanded) {
  const auto cannot_draw = [&demanded](const QString& candidate) {
    QStringList missing;
    append_missing_text_family(missing, candidate, demanded);
    return !missing.isEmpty();
  };
  if (!cannot_draw(family)) {
    return family;
  }
  // The built-in substitute table first (GitHub issue 463): a metric match keeps the line breaks,
  // where Qt's own fallback (Tahoma on Windows) does not.
  if (const auto substitutes = installed_text_font_substitutes(family, demanded); !substitutes.empty()) {
    return substitutes.front().face_family;
  }
#ifdef Q_OS_WASM
  // The bundled font that has the text's script, since the browser has no fallback to ask.
  for (const auto& fallback : wasm_missing_font_fallback_families(
           demanded, LocalizationManager::instance().current_language())) {
    if (const auto bundled = available_text_family_match(fallback); bundled.has_value() && !cannot_draw(*bundled)) {
      return *bundled;
    }
  }
#endif
  QFont probe;
  probe.setFamilies(render_text_families_for_display_family(family));
  const auto resolved = QFontInfo(probe).family().trimmed();
  // macOS answers an unknown family with its hidden system face (.AppleSystemUIFont), which no
  // font list shows: a picker asked to start there lands on its first row instead.
  if (!resolved.isEmpty() && resolved.compare(family.trimmed(), Qt::CaseInsensitive) != 0 &&
      !QFontDatabase::isPrivateFamily(resolved) && !cannot_draw(resolved)) {
    return resolved;
  }
  // Qt can echo the request back instead of naming its substitute; the UI font is always real.
  const auto ui_family = default_text_family();
  return cannot_draw(ui_family) ? family : ui_family;
}

// The machine-wide key's names are relative to %WINDIR%\Fonts; the per-user key Windows fills
// when a font is installed without elevation holds absolute paths.
#ifdef Q_OS_WIN
std::vector<WindowsRegistryFont> windows_registry_fonts() {
  std::vector<WindowsRegistryFont> fonts_found;
  const QDir fonts_dir(QDir(QString::fromLocal8Bit(qgetenv("WINDIR"))).filePath(QStringLiteral("Fonts")));
  for (const auto& root : {QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE"), QStringLiteral("HKEY_CURRENT_USER\\Software")}) {
    const QSettings fonts(root + QStringLiteral("\\Microsoft\\Windows NT\\CurrentVersion\\Fonts"),
                          QSettings::NativeFormat);
    for (const auto& name : fonts.allKeys()) {
      auto file = fonts.value(name).toString();
      if (file.isEmpty()) {
        continue;
      }
      if (!QFileInfo(file).isAbsolute()) {
        file = fonts_dir.filePath(file);
      }
      fonts_found.push_back(WindowsRegistryFont{name, file});
    }
  }
  return fonts_found;
}
#endif


// The offscreen platform on Windows (a --headless run) enumerates no system fonts; macOS and
// Linux offscreen go through CoreText / fontconfig and see them. Loads the installed fonts from
// the registry once per process so the database holds their real family and style names. True
// when this call loaded something new. A no-op on other platforms and for the offscreen SUITES
// (no PATCHY_HEADLESS), which stay hermetic.
bool ensure_headless_system_fonts_loaded() {
#ifdef Q_OS_WIN
  if (QGuiApplication::platformName() != QLatin1String("offscreen") ||
      !qEnvironmentVariableIsSet("PATCHY_HEADLESS")) {
    return false;
  }
  // Once per process, from whichever thread asks first (a PDF save worker can); a concurrent
  // caller waits for the load, so it never resolves against a half-filled database.
  static std::once_flag loaded;
  bool added = false;
  std::call_once(loaded, [&added] {
    for (const auto& entry : windows_registry_fonts()) {
      if (QFileInfo::exists(entry.file) && QFontDatabase::addApplicationFont(entry.file) >= 0) {
        added = true;
      }
    }
  });
  return added;
#else
  return false;
#endif
}


// Called when a requested family resolves to nothing. Two different gaps, both filled
// by registering the installed files as application fonts (never removed afterwards:
// removeApplicationFont can crash live font users, the testing notes' standing rule):
//
// - A --headless run on Windows sees NO system fonts (ensure_headless_system_fonts_loaded
//   above): the first miss loads every installed font once, so the ordinary matching then
//   resolves a request exactly as the desktop app would (a family, "Futura XBlk BT", or family
//   plus face, "Arial Black"). Matching registry display names against the request would be
//   guesswork: the registry stores full face names, not families. main.cpp marks a headless
//   run with PATCHY_HEADLESS=1, which the offscreen suites never set (docs/testing.md).
// - On the desktop, a font registered with Windows can still be missing from Qt's
//   database (this machine's Arial Narrow: in the registry and C:\Windows\Fonts, absent
//   from both the family list and Arial's style list). There the registry display name
//   does begin with the family, so the entries starting with the request are loaded;
//   each family is attempted once per run.
bool try_register_missing_system_font_family(const QString& family) {
#ifdef Q_OS_WIN
  const bool offscreen = QGuiApplication::platformName() == QLatin1String("offscreen");
  if (offscreen && !qEnvironmentVariableIsSet("PATCHY_HEADLESS")) {
    return false;
  }
  const auto requested = family.trimmed();
  if (requested.isEmpty()) {
    return false;
  }
  if (offscreen) {
    return ensure_headless_system_fonts_loaded();
  }
  // Held through the registration so a second thread asking for the same family (the PDF save
  // worker and the GUI thread) waits for it instead of resolving before the files are added.
  static QSet<QString> attempted;
  static QMutex attempted_mutex;
  const QMutexLocker lock(&attempted_mutex);
  const auto key = requested.toLower();
  if (attempted.contains(key)) {
    return false;
  }
  attempted.insert(key);
  bool added = false;
  for (const auto& entry : windows_registry_fonts()) {
    if (!entry.display_name.startsWith(requested, Qt::CaseInsensitive)) {
      continue;
    }
    if (QFileInfo::exists(entry.file) && QFontDatabase::addApplicationFont(entry.file) >= 0) {
      added = true;
    }
  }
  return added;
#else
  (void)family;
  return false;
#endif
}

// `style_name` is the face (OpenType subfamily) the run asks for -- "Demi", "Black", "Book" --
// for the styles bold+italic cannot name. Empty falls back to the flags.
QFont render_text_font_for_display_family(const QString& family, int pixel_size, bool bold, bool italic,
                                          int anti_alias, const QString& style_name) {
  QFont font;
  font.setFamilies(render_text_families_for_display_family(family));
  font.setPixelSize(std::max(1, pixel_size));
  font.setBold(bold);
  font.setItalic(italic);
  // When the requested name is not a family of its own, resolve it as family + style (e.g.
  // "Arial Black" -> "Arial"/"Black") so the proper face renders instead of a regular-weight
  // substitute.  The style name is set last: it takes precedence over the bold flag in matching.
  if (!available_text_family_match(family).has_value()) {
    auto match = available_text_family_style_match(family);
    if (!match.has_value() && try_register_missing_system_font_family(family)) {
      // Registration may surface the face as its own family or as a style of
      // an existing one, depending on the platform database's naming.
      if (const auto direct = available_text_family_match(family); direct.has_value()) {
        font.setFamilies(QStringList{*direct});
      } else {
        match = available_text_family_style_match(family);
      }
    }
    if (match.has_value()) {
      font.setFamilies(QStringList{match->family});
      if (!match->style.isEmpty()) {
        font.setStyleName(match->style);
      }
    }
  }
  // An explicit face name wins over everything above: a family's styles are an arbitrary list
  // ("Demi", "Book", "Condensed Black") and bold+italic can only name four of them. Only applied
  // when the family really offers it, so a style carried over from another family (or from a
  // machine where the font was installed) falls back to the flags instead of rendering nothing.
  const auto requested_style = style_name.trimmed();
  if (!requested_style.isEmpty()) {
    const auto resolved_family = font.families().isEmpty() ? family : font.families().front();
    for (const auto& available : QFontDatabase::styles(resolved_family)) {
      if (available.compare(requested_style, Qt::CaseInsensitive) == 0) {
        font.setStyleName(available);
        break;
      }
    }
  }
  configure_text_font_smoothing(font, anti_alias);
  return font;
}

// The writing system a fallback face is looked up under for one character. Han is shared by
// three systems; the first one an installed face covers wins, Japanese first (the same order the
// wasm CJK fallback uses).
QFontDatabase::WritingSystem fallback_writing_system_for_character(QChar character) {
  if (character.script() == QChar::Script_Han) {
    for (const auto system : {QFontDatabase::Japanese, QFontDatabase::SimplifiedChinese,
                              QFontDatabase::TraditionalChinese}) {
      if (!QFontDatabase::families(system).isEmpty()) {
        return system;
      }
    }
    return QFontDatabase::Any;
  }
  return writing_system_for_character(character);
}

void configure_text_font_smoothing(QFont& font, int anti_alias) {
  anti_alias = std::clamp(anti_alias, 0, 16);
  if (anti_alias <= 0) {
    font.setStyleStrategy(QFont::NoAntialias);
    font.setHintingPreference(QFont::PreferFullHinting);
    return;
  }

  // Photoshop never runs TrueType hinting: every antialiased mode (Sharp,
  // Crisp, Strong, Smooth) filters unhinted outlines with ideal metrics.
  // Mapping Sharp/Crisp to Qt's full hinting regularized stems (old
  // small-print fonts like Bitstream Futura fatten visibly at text sizes) and
  // shifted advances enough to collide adjacent glyphs, so imported text
  // re-rendered bolder and tighter than Photoshop's raster of the same layer.
  font.setStyleStrategy(QFont::PreferAntialias);
  font.setHintingPreference(QFont::PreferNoHinting);
}

#ifndef Q_OS_WIN
namespace {
// Whether the face Qt picked for `family` really is that family (or that family's face, as in
// "Arial Black" = "Arial" + "Black"), not a substitute: a substitute's PostScript name would
// name a font the document never used.
bool face_names_requested_family(const QString& family, const QRawFont& raw, const OpenTypeFaceNames& names) {
  const auto wanted = compact_text_family_key(family);
  if (wanted.isEmpty()) return false;
  for (const auto& name : {names.family, names.typographic_family, names.full_name, names.postscript_name,
                           raw.familyName()}) {
    if (!name.isEmpty() && compact_text_family_key(name) == wanted) return true;
  }
  for (const auto& face_family : {names.family, names.typographic_family, raw.familyName()}) {
    for (const auto& face_style : {names.subfamily, names.typographic_subfamily, raw.styleName()}) {
      if (!face_family.isEmpty() && !face_style.isEmpty() &&
          compact_text_family_key(face_family + face_style) == wanted) {
        return true;
      }
    }
  }
  return false;
}
}  // namespace
#endif

// Public (ui/psd_font_resolver.hpp): points the PSD reader's PostScript font-name
// resolution at the font database. On Windows the hook is installed but never
// consulted (the reader keeps its pinned DirectWrite -> registry -> heuristic
// chain); on wasm nothing is installed, because available_text_family_match
// resolves common system families through the bundled alias table and a bare
// PostScript name like "Helvetica" would bake the stand-in family into imported
// metadata (aliases apply at render and edit time instead, see docs/fonts.md).
void install_font_database_psd_font_resolver() {
#ifndef Q_OS_WASM
  psd::set_photoshop_font_resolver([](std::string_view font_name) {
    return font_database_resolved_photoshop_font(font_name);
  });
#endif
#ifndef Q_OS_WIN
  // Off Windows the PSD writer names every authored run's face by the PostScript name in its
  // OpenType name table, as DirectWrite does on Windows (GitHub issue 646). Not installed on
  // Windows: photoshop_font_name_for_run's DirectWrite chain is pinned there.
  psd::set_font_face_name_resolver([](std::string_view family, std::string_view style,
                                      bool bold, bool italic) -> std::optional<std::string> {
    const auto display_family = QString::fromUtf8(family.data(), static_cast<qsizetype>(family.size()));
    const auto display_style = QString::fromUtf8(style.data(), static_cast<qsizetype>(style.size()));
    const auto font = render_text_font_for_display_family(display_family, 24, bold, italic, 3, display_style);
    const auto systems = QFontDatabase::writingSystems(font.family());
    const auto raw = QRawFont::fromFont(font, systems.isEmpty() ? QFontDatabase::Any : systems.front());
    if (!raw.isValid()) return std::nullopt;
    const auto names = parse_opentype_face_names(raw.fontTable("name"));
    if (!names || names->postscript_name.isEmpty()) return std::nullopt;
    const auto requested = QString::fromStdString(psd::family_name_for_photoshop_fallback(family));
    if (!face_names_requested_family(requested, raw, *names)) return std::nullopt;
    // A variable font's name table names only its default instance: name the run's own face
    // (its recorded style, else what its bold/italic flags ask for), else the face Qt picked.
    if (const auto fvar = raw.fontTable("fvar"); !fvar.isEmpty()) {
      const auto flags_face = text_style_name_for_flags(bold, italic);
      for (const auto& face : {display_style, flags_face.isEmpty() ? QStringLiteral("Regular") : flags_face,
                               raw.styleName()}) {
        if (const auto instance = variable_instance_postscript_name(fvar, raw.fontTable("name"), face)) {
          return instance->toStdString();
        }
      }
    }
    return names->postscript_name.toStdString();
  });
#endif
}

QStringList missing_text_families_for_layer(const Layer& layer) {
  if (!layer_is_text(layer)) {
    return {};
  }
  const auto& metadata = layer.metadata();
  const auto value = [&metadata](const char* key) {
    const auto found = metadata.find(key);
    return found == metadata.end() ? QString() : QString::fromStdString(found->second);
  };
  const auto text = value(kLayerMetadataText);
  if (text.trimmed().isEmpty()) {
    return {};
  }
  return missing_text_families_for_psd_raster_preview(value(kLayerMetadataTextFont),
                                                      value(kLayerMetadataTextRuns), text);
}

TextFontProblems text_font_problems_for_layer(const Layer& layer) {
  TextFontProblems problems;
  if (!layer_is_text(layer)) {
    return problems;
  }
  const auto& metadata = layer.metadata();
  const auto value = [&metadata](const char* key) {
    const auto found = metadata.find(key);
    return found == metadata.end() ? QString() : QString::fromStdString(found->second);
  };
  const auto text = value(kLayerMetadataText);
  if (text.trimmed().isEmpty()) {
    return problems;
  }
  problems.not_installed = missing_text_families_for_psd_raster_preview(
      value(kLayerMetadataTextFont), value(kLayerMetadataTextRuns), text, &problems.no_glyphs);
  return problems;
}


}  // namespace patchy::ui
