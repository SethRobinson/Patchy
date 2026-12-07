#include "core/font_substitutes.hpp"

#include <algorithm>
#include <iterator>

namespace patchy {
namespace {

using M = FontSubstituteMatch;

// Project pages. Only names and these links are recorded here: no font data is bundled.
constexpr std::string_view kLiberation = "https://github.com/liberationfonts/liberation-fonts";
constexpr std::string_view kArimo = "https://fonts.google.com/specimen/Arimo";
constexpr std::string_view kTinos = "https://fonts.google.com/specimen/Tinos";
constexpr std::string_view kCousine = "https://fonts.google.com/specimen/Cousine";
constexpr std::string_view kCarlito = "https://fonts.google.com/specimen/Carlito";
constexpr std::string_view kCaladea = "https://fonts.google.com/specimen/Caladea";
constexpr std::string_view kGelasio = "https://fonts.google.com/specimen/Gelasio";
constexpr std::string_view kSelawik = "https://github.com/microsoft/Selawik";
constexpr std::string_view kComicRelief = "https://github.com/loudifier/Comic-Relief";
constexpr std::string_view kComicNeue = "https://fonts.google.com/specimen/Comic+Neue";
constexpr std::string_view kUrwBase35 = "https://github.com/ArtifexSoftware/urw-base35-fonts";
constexpr std::string_view kTexGyre = "https://www.gust.org.pl/projects/e-foundry/tex-gyre";
constexpr std::string_view kSourceSans = "https://github.com/adobe-fonts/source-sans";
constexpr std::string_view kSourceSerif = "https://github.com/adobe-fonts/source-serif";
constexpr std::string_view kPtSans = "https://fonts.google.com/specimen/PT+Sans";
constexpr std::string_view kCrimsonPro = "https://fonts.google.com/specimen/Crimson+Pro";
constexpr std::string_view kEbGaramond = "https://fonts.google.com/specimen/EB+Garamond";
constexpr std::string_view kJost = "https://fonts.google.com/specimen/Jost";
constexpr std::string_view kInconsolata = "https://fonts.google.com/specimen/Inconsolata";
constexpr std::string_view kDejaVu = "https://dejavu-fonts.github.io/";
constexpr std::string_view kAnton = "https://fonts.google.com/specimen/Anton";
constexpr std::string_view kNotoSansJp = "https://fonts.google.com/noto/specimen/Noto+Sans+JP";
constexpr std::string_view kNotoSerifJp = "https://fonts.google.com/noto/specimen/Noto+Serif+JP";
constexpr std::string_view kCommercial = "";

// Sources for the metric pairs, each the substitute's own statement: the Liberation fonts README
// (metric-compatible with Arial, Times New Roman and Courier New, Liberation Sans Narrow with
// Arial Narrow); Google's Croscore descriptions (Arimo, Tinos, Cousine: metrically compatible with
// Arial, Times New Roman, Courier New); Carlito's and Caladea's descriptions (Calibri, Cambria);
// Gelasio's description (Georgia); Selawik's README (a metric-compatible fallback for Segoe UI);
// Comic Relief's README (Comic Sans MS); the URW base 35 README and TeX Gyre's documentation
// (metric clones of the 35 PostScript core fonts: Helvetica, Times, Courier, Palatino, Bookman,
// New Century Schoolbook, Avant Garde, Zapf Chancery). Arial, Times New Roman, Courier New,
// Palatino Linotype and Century Gothic were drawn to the widths of Helvetica, Times, Courier,
// Palatino and ITC Avant Garde. Every other pair is a look-alike, except the two newer releases
// (Myriad, Minion below). Written for Patchy; not taken from another program's substitution list.
//
// Symbol fonts (GitHub issue 463 follow-up): a substitute must map the same codes to the same
// pictures, so only fonts made as copies of one another are paired. Wine's own Wingdings, Webdings
// and Symbol name their family like the Windows fonts but their PostScript names WineWingdings,
// WineWebdings and WineSymbol, which is what a document saved with them names. Measured from the
// fonts' own cmap and hmtx tables (November 2026): every code Wine's Wingdings (49) and Webdings
// (7) draw is drawn by the Windows font at the same advance width, so those pairs are metric;
// Wine's Symbol has two widths of its own, a look-alike. URW's base 35 (Standard Symbols PS,
// D050000L) are metric clones of the PostScript Symbol and ITC Zapf Dingbats at the same codes
// ("Standard Symbols L" and "Dingbats" are their earlier releases); the Windows Symbol has the same
// widths at all 188 shared codes. OpenSymbol is NOT paired: it uses Unicode code points, not
// Symbol's codes.

constexpr std::string_view kArialAliases[] = {"ArialMT"};
constexpr FontSubstituteCandidate kArial[] = {
    {"Liberation Sans", M::metric, kLiberation},
    {"Arimo", M::metric, kArimo},
};
constexpr FontSubstituteCandidate kHelvetica[] = {
    {"Arial", M::metric, kCommercial},
    {"Liberation Sans", M::metric, kLiberation},
    {"Arimo", M::metric, kArimo},
    {"Nimbus Sans", M::metric, kUrwBase35},
    {"TeX Gyre Heros", M::metric, kTexGyre},
};
constexpr FontSubstituteCandidate kHelveticaNeue[] = {
    {"Arial", M::lookalike, kCommercial},
    {"Liberation Sans", M::lookalike, kLiberation},
    {"Nimbus Sans", M::lookalike, kUrwBase35},
};
constexpr FontSubstituteCandidate kArialNarrow[] = {
    {"Liberation Sans Narrow", M::metric, kLiberation},
    {"Nimbus Sans Narrow", M::metric, kUrwBase35},
};
constexpr FontSubstituteCandidate kHelveticaNarrow[] = {
    {"Arial Narrow", M::metric, kCommercial},
    {"Liberation Sans Narrow", M::metric, kLiberation},
    {"Nimbus Sans Narrow", M::metric, kUrwBase35},
};
constexpr std::string_view kTimesNewRomanAliases[] = {"TimesNewRomanPSMT", "Times New Roman PS"};
constexpr FontSubstituteCandidate kTimesNewRoman[] = {
    {"Liberation Serif", M::metric, kLiberation},
    {"Tinos", M::metric, kTinos},
    {"Nimbus Roman", M::metric, kUrwBase35},
    {"TeX Gyre Termes", M::metric, kTexGyre},
};
constexpr std::string_view kTimesAliases[] = {"Times Roman"};
constexpr FontSubstituteCandidate kTimes[] = {
    {"Times New Roman", M::metric, kCommercial},
    {"Liberation Serif", M::metric, kLiberation},
    {"Tinos", M::metric, kTinos},
    {"Nimbus Roman", M::metric, kUrwBase35},
    {"TeX Gyre Termes", M::metric, kTexGyre},
};
constexpr std::string_view kCourierNewAliases[] = {"CourierNewPSMT", "Courier New PS"};
constexpr FontSubstituteCandidate kCourierNew[] = {
    {"Liberation Mono", M::metric, kLiberation},
    {"Cousine", M::metric, kCousine},
    {"Nimbus Mono PS", M::metric, kUrwBase35},
    {"TeX Gyre Cursor", M::metric, kTexGyre},
};
constexpr FontSubstituteCandidate kCourier[] = {
    {"Courier New", M::metric, kCommercial},
    {"Liberation Mono", M::metric, kLiberation},
    {"Cousine", M::metric, kCousine},
    {"Nimbus Mono PS", M::metric, kUrwBase35},
    {"TeX Gyre Cursor", M::metric, kTexGyre},
};
constexpr FontSubstituteCandidate kCalibri[] = {{"Carlito", M::metric, kCarlito}};
constexpr FontSubstituteCandidate kCambria[] = {{"Caladea", M::metric, kCaladea}};
constexpr FontSubstituteCandidate kGeorgia[] = {{"Gelasio", M::metric, kGelasio}};
constexpr FontSubstituteCandidate kSegoeUi[] = {{"Selawik", M::metric, kSelawik}};
constexpr std::string_view kComicSansAliases[] = {"Comic Sans"};
constexpr FontSubstituteCandidate kComicSans[] = {
    {"Comic Relief", M::metric, kComicRelief},
    {"Comic Neue", M::lookalike, kComicNeue},
};
constexpr FontSubstituteCandidate kPalatino[] = {
    {"Palatino Linotype", M::metric, kCommercial},
    {"P052", M::metric, kUrwBase35},
    {"TeX Gyre Pagella", M::metric, kTexGyre},
};
constexpr FontSubstituteCandidate kPalatinoLinotype[] = {
    {"P052", M::metric, kUrwBase35},
    {"TeX Gyre Pagella", M::metric, kTexGyre},
};
constexpr FontSubstituteCandidate kBookAntiqua[] = {
    {"Palatino Linotype", M::lookalike, kCommercial},
    {"P052", M::lookalike, kUrwBase35},
    {"TeX Gyre Pagella", M::lookalike, kTexGyre},
};
constexpr std::string_view kBookmanAliases[] = {"Bookman", "ITC Bookman Std"};
constexpr FontSubstituteCandidate kBookman[] = {
    {"URW Bookman", M::metric, kUrwBase35},
    {"TeX Gyre Bonum", M::metric, kTexGyre},
    {"Bookman Old Style", M::lookalike, kCommercial},
};
constexpr FontSubstituteCandidate kBookmanOldStyle[] = {
    {"URW Bookman", M::lookalike, kUrwBase35},
    {"TeX Gyre Bonum", M::lookalike, kTexGyre},
};
constexpr std::string_view kSchoolbookAliases[] = {"Century Schoolbook"};
constexpr FontSubstituteCandidate kSchoolbook[] = {
    {"C059", M::metric, kUrwBase35},
    {"TeX Gyre Schola", M::metric, kTexGyre},
};
constexpr std::string_view kAvantGardeAliases[] = {"Avant Garde", "ITC Avant Garde Gothic Std"};
constexpr FontSubstituteCandidate kAvantGarde[] = {
    {"Century Gothic", M::metric, kCommercial},
    {"URW Gothic", M::metric, kUrwBase35},
    {"TeX Gyre Adventor", M::metric, kTexGyre},
};
constexpr FontSubstituteCandidate kCenturyGothic[] = {
    {"URW Gothic", M::lookalike, kUrwBase35},
    {"TeX Gyre Adventor", M::lookalike, kTexGyre},
};
constexpr std::string_view kZapfChanceryAliases[] = {"Zapf Chancery", "ITC Zapf Chancery Std"};
constexpr FontSubstituteCandidate kZapfChancery[] = {
    {"Z003", M::metric, kUrwBase35},
    {"TeX Gyre Chorus", M::metric, kTexGyre},
};
// Source Sans comes from Myriad's design lineage but has its own widths: a look-alike, not metric.
constexpr FontSubstituteCandidate kMyriadPro[] = {
    {"Source Sans 3", M::lookalike, kSourceSans},
    {"Source Sans Pro", M::lookalike, kSourceSans},
    {"PT Sans", M::lookalike, kPtSans},
};
constexpr FontSubstituteCandidate kMinionPro[] = {
    {"Source Serif 4", M::lookalike, kSourceSerif},
    {"Source Serif Pro", M::lookalike, kSourceSerif},
    {"Crimson Pro", M::lookalike, kCrimsonPro},
};
// The PostScript Type 1 Myriad and Minion (GitHub issue 774: files from about 2002 name
// "Myriad-Roman" and "Minion-Regular", which reach the table as "Myriad" and "Minion" once the
// face word is dropped). Myriad Pro and Minion Pro are Adobe's OpenType releases of the same
// designs: newer_release, the only two pairs of that kind (every other pair's substitute is by
// another maker, or already metric). No statement says they keep the Type 1 widths, so they are
// not metric. The ranking never offers a font for itself, so these are entries of their own, not
// aliases.
constexpr FontSubstituteCandidate kMyriad[] = {
    {"Myriad Pro", M::newer_release, kCommercial},
    {"Source Sans 3", M::lookalike, kSourceSans},
    {"Source Sans Pro", M::lookalike, kSourceSans},
    {"PT Sans", M::lookalike, kPtSans},
};
constexpr FontSubstituteCandidate kMinion[] = {
    {"Minion Pro", M::newer_release, kCommercial},
    {"Source Serif 4", M::lookalike, kSourceSerif},
    {"Source Serif Pro", M::lookalike, kSourceSerif},
    {"Crimson Pro", M::lookalike, kCrimsonPro},
};
constexpr std::string_view kGaramondAliases[] = {"Adobe Garamond", "Garamond", "Garamond Premier Pro"};
constexpr FontSubstituteCandidate kGaramond[] = {{"EB Garamond", M::lookalike, kEbGaramond}};
constexpr std::string_view kFuturaAliases[] = {"Futura PT", "Futura Std"};
constexpr FontSubstituteCandidate kFutura[] = {{"Jost", M::lookalike, kJost}};
constexpr FontSubstituteCandidate kConsolas[] = {{"Inconsolata", M::lookalike, kInconsolata}};
constexpr FontSubstituteCandidate kVerdana[] = {{"DejaVu Sans", M::lookalike, kDejaVu}};
constexpr FontSubstituteCandidate kImpact[] = {{"Anton", M::lookalike, kAnton}};
constexpr std::string_view kKozukaGothicAliases[] = {"Kozuka Gothic Pro", "KozGoPr6N", "KozGoPro"};
constexpr FontSubstituteCandidate kKozukaGothic[] = {
    {"Yu Gothic", M::lookalike, kCommercial},
    {"Noto Sans JP", M::lookalike, kNotoSansJp},
};
constexpr std::string_view kKozukaMinchoAliases[] = {"Kozuka Mincho Pro", "KozMinPr6N", "KozMinPro"};
constexpr FontSubstituteCandidate kKozukaMincho[] = {
    {"Yu Mincho", M::lookalike, kCommercial},
    {"Noto Serif JP", M::lookalike, kNotoSerifJp},
};
constexpr std::string_view kMsGothicAliases[] = {"MS PGothic", "Meiryo", "Yu Gothic"};
constexpr FontSubstituteCandidate kMsGothic[] = {{"Noto Sans JP", M::lookalike, kNotoSansJp}};
constexpr std::string_view kMsMinchoAliases[] = {"MS PMincho", "Yu Mincho"};
constexpr FontSubstituteCandidate kMsMincho[] = {{"Noto Serif JP", M::lookalike, kNotoSerifJp}};

constexpr FontSubstituteCandidate kWineWingdings[] = {{"Wingdings", M::metric, kCommercial}};
constexpr FontSubstituteCandidate kWineWebdings[] = {{"Webdings", M::metric, kCommercial}};
constexpr std::string_view kSymbolAliases[] = {"SymbolMT"};
constexpr FontSubstituteCandidate kSymbol[] = {
    {"Standard Symbols PS", M::metric, kUrwBase35},
    {"Standard Symbols L", M::metric, kUrwBase35},
};
constexpr FontSubstituteCandidate kWineSymbol[] = {
    {"Symbol", M::lookalike, kCommercial},
    {"Standard Symbols PS", M::lookalike, kUrwBase35},
    {"Standard Symbols L", M::lookalike, kUrwBase35},
};
constexpr std::string_view kZapfDingbatsAliases[] = {"Zapf Dingbats", "ZapfDingbatsITC", "ITC Zapf Dingbats Std"};
constexpr FontSubstituteCandidate kZapfDingbats[] = {
    {"D050000L", M::metric, kUrwBase35},
    {"Dingbats", M::metric, kUrwBase35},
};

constexpr std::span<const std::string_view> kNoAliases{};
constexpr std::span<const FontSubstituteCandidate> kNoCandidates{};

constexpr FontSubstituteEntry kTable[] = {
    {"Arial", kArialAliases, FontClass::sans, kArial},
    {"Helvetica", kNoAliases, FontClass::sans, kHelvetica},
    {"Helvetica Neue", kNoAliases, FontClass::sans, kHelveticaNeue},
    {"Arial Narrow", kNoAliases, FontClass::sans, kArialNarrow},
    {"Helvetica Narrow", kNoAliases, FontClass::sans, kHelveticaNarrow},
    {"Times New Roman", kTimesNewRomanAliases, FontClass::serif, kTimesNewRoman},
    {"Times", kTimesAliases, FontClass::serif, kTimes},
    {"Courier New", kCourierNewAliases, FontClass::mono, kCourierNew},
    {"Courier", kNoAliases, FontClass::mono, kCourier},
    {"Calibri", kNoAliases, FontClass::sans, kCalibri},
    {"Cambria", kNoAliases, FontClass::serif, kCambria},
    {"Georgia", kNoAliases, FontClass::serif, kGeorgia},
    {"Segoe UI", kNoAliases, FontClass::sans, kSegoeUi},
    {"Comic Sans MS", kComicSansAliases, FontClass::script, kComicSans},
    {"Palatino", kNoAliases, FontClass::serif, kPalatino},
    {"Palatino Linotype", kNoAliases, FontClass::serif, kPalatinoLinotype},
    {"Book Antiqua", kNoAliases, FontClass::serif, kBookAntiqua},
    {"ITC Bookman", kBookmanAliases, FontClass::serif, kBookman},
    {"Bookman Old Style", kNoAliases, FontClass::serif, kBookmanOldStyle},
    {"New Century Schoolbook", kSchoolbookAliases, FontClass::serif, kSchoolbook},
    {"ITC Avant Garde Gothic", kAvantGardeAliases, FontClass::sans, kAvantGarde},
    {"Century Gothic", kNoAliases, FontClass::sans, kCenturyGothic},
    {"ITC Zapf Chancery", kZapfChanceryAliases, FontClass::script, kZapfChancery},
    {"Myriad Pro", kNoAliases, FontClass::sans, kMyriadPro},
    {"Minion Pro", kNoAliases, FontClass::serif, kMinionPro},
    {"Myriad", kNoAliases, FontClass::sans, kMyriad},
    {"Minion", kNoAliases, FontClass::serif, kMinion},
    {"Adobe Garamond Pro", kGaramondAliases, FontClass::serif, kGaramond},
    {"Futura", kFuturaAliases, FontClass::sans, kFutura},
    {"Consolas", kNoAliases, FontClass::mono, kConsolas},
    {"Verdana", kNoAliases, FontClass::sans, kVerdana},
    {"Impact", kNoAliases, FontClass::display, kImpact},
    {"Kozuka Gothic Pr6N", kKozukaGothicAliases, FontClass::sans, kKozukaGothic},
    {"Kozuka Mincho Pr6N", kKozukaMinchoAliases, FontClass::serif, kKozukaMincho},
    {"MS Gothic", kMsGothicAliases, FontClass::sans, kMsGothic},
    {"MS Mincho", kMsMinchoAliases, FontClass::serif, kMsMincho},
    // Symbol fonts: their type keeps a text font from standing in when no copy is installed.
    // Wine's copies are installed under the Windows family names, so "Wingdings" needs no pair.
    {"Wine Wingdings", kNoAliases, FontClass::symbol, kWineWingdings},
    {"Wingdings", kNoAliases, FontClass::symbol, kNoCandidates},
    {"Wine Webdings", kNoAliases, FontClass::symbol, kWineWebdings},
    {"Webdings", kNoAliases, FontClass::symbol, kNoCandidates},
    {"Symbol", kSymbolAliases, FontClass::symbol, kSymbol},
    {"Wine Symbol", kNoAliases, FontClass::symbol, kWineSymbol},
    {"ITC Zapf Dingbats", kZapfDingbatsAliases, FontClass::symbol, kZapfDingbats},
    {"Marlett", kNoAliases, FontClass::symbol, kNoCandidates},
    {"MT Extra", kNoAliases, FontClass::symbol, kNoCandidates},
};

// Trailing words a face-baked family name carries ("Myriad Pro Semibold", "Arial-BoldMT"),
// compared as keys.
constexpr std::string_view kFaceWords[] = {
    "regular",  "roman",      "book",       "plain",      "normal",       "medium",   "semibold",
    "semibd",   "demibold",   "demi",       "bold",       "bd",           "extrabold", "ultrabold",
    "black",    "heavy",      "light",      "lt",         "extralight",   "ultralight", "thin",
    "italic",   "it",         "oblique",    "condensed",  "cond",         "boldit",   "bolditalic",
    "semiboldit", "semibolditalic", "lightit", "mediumit", "blackit",     "boldmt",   "italicmt",
    "bolditalicmt", "mt",     "psmt",       "boldpsmt",   "italicpsmt",   "bolditalicpsmt",
};

bool is_face_word(std::string_view word) {
  const auto key = font_substitute_key(word);
  return !key.empty() && std::ranges::find(kFaceWords, std::string_view(key)) != std::end(kFaceWords);
}

const FontSubstituteEntry* entry_for_key(std::string_view key, std::span<const FontSubstituteEntry> table) {
  if (key.empty()) {
    return nullptr;
  }
  for (const auto& entry : table) {
    if (font_substitute_key(entry.family) == key) {
      return &entry;
    }
    for (const auto alias : entry.aliases) {
      if (font_substitute_key(alias) == key) {
        return &entry;
      }
    }
  }
  return nullptr;
}

}  // namespace

std::span<const FontSubstituteEntry> builtin_font_substitutes() noexcept {
  return kTable;
}

std::string font_substitute_key(std::string_view name) {
  std::string key;
  key.reserve(name.size());
  for (const auto ch : name) {
    const auto byte = static_cast<unsigned char>(ch);
    if (byte >= 0x80U) {
      key.push_back(ch);
    } else if (byte >= 'A' && byte <= 'Z') {
      key.push_back(static_cast<char>(byte - 'A' + 'a'));
    } else if ((byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9')) {
      key.push_back(ch);
    }
  }
  return key;
}

std::optional<FontSubstituteLookup> find_font_substitutes(std::string_view family,
                                                          std::span<const FontSubstituteEntry> table) {
  if (const auto* entry = entry_for_key(font_substitute_key(family), table); entry != nullptr) {
    return FontSubstituteLookup{entry, {}};
  }
  // Split at spaces, hyphens and underscores, then drop face words from the end one at a time.
  std::vector<std::string_view> words;
  std::size_t start = 0;
  for (std::size_t i = 0; i <= family.size(); ++i) {
    if (i == family.size() || family[i] == ' ' || family[i] == '-' || family[i] == '_') {
      if (i > start) {
        words.push_back(family.substr(start, i - start));
      }
      start = i + 1;
    }
  }
  std::size_t kept = words.size();
  while (kept > 1 && is_face_word(words[kept - 1])) {
    --kept;
    std::string base;
    for (std::size_t i = 0; i < kept; ++i) {
      base += words[i];
    }
    if (const auto* entry = entry_for_key(font_substitute_key(base), table); entry != nullptr) {
      std::string style;
      for (std::size_t i = kept; i < words.size(); ++i) {
        if (!style.empty()) {
          style += ' ';
        }
        style += words[i];
      }
      return FontSubstituteLookup{entry, style};
    }
  }
  return std::nullopt;
}

namespace {

// Trailing words split_font_family_and_style moves into the style, compared as keys.
constexpr std::string_view kStyleWords[] = {
    "thin",      "hairline",  "extralight", "ultralight", "light",   "book",       "regular",
    "normal",    "plain",     "medium",     "semibold",   "demibold", "demi",      "bold",
    "extrabold", "ultrabold", "heavy",      "black",      "extrablack", "ultrablack", "italic",
    "oblique",
};
// Prefixes a humanized name splits off a weight ("Semi Bold", "Extra Light").
constexpr std::string_view kStyleWordPrefixes[] = {"semi", "demi", "extra", "ultra"};

bool is_numeric_weight_word(std::string_view word) {
  if (word.size() < 3 || word.size() > 4 ||
      !std::ranges::all_of(word, [](char ch) { return ch >= '0' && ch <= '9'; })) {
    return false;
  }
  int value = 0;
  for (const auto ch : word) {
    value = value * 10 + (ch - '0');
  }
  return value >= 100 && value <= 1000;
}

bool is_style_word(std::string_view word) {
  const auto key = font_substitute_key(word);
  return is_numeric_weight_word(word) ||
         (!key.empty() && std::ranges::find(kStyleWords, std::string_view(key)) != std::end(kStyleWords));
}

bool is_style_word_prefix(std::string_view word) {
  const auto key = font_substitute_key(word);
  return std::ranges::find(kStyleWordPrefixes, std::string_view(key)) != std::end(kStyleWordPrefixes);
}

std::string_view trimmed_ascii(std::string_view value) {
  while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
    value.remove_prefix(1);
  }
  while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) {
    value.remove_suffix(1);
  }
  return value;
}

}  // namespace

FontNameParts split_font_family_and_style(std::string_view name) {
  const auto trimmed = trimmed_ascii(name);
  if (trimmed.find(' ') == std::string_view::npos) {
    const auto hyphen = trimmed.find('-');
    if (hyphen != std::string_view::npos && hyphen > 0 && hyphen + 1 < trimmed.size()) {
      return FontNameParts{std::string(trimmed.substr(0, hyphen)), std::string(trimmed.substr(hyphen + 1))};
    }
    return FontNameParts{std::string(trimmed), {}};
  }
  std::vector<std::string_view> words;
  std::size_t start = 0;
  for (std::size_t i = 0; i <= trimmed.size(); ++i) {
    if (i == trimmed.size() || trimmed[i] == ' ') {
      if (i > start) {
        words.push_back(trimmed.substr(start, i - start));
      }
      start = i + 1;
    }
  }
  std::size_t kept = words.size();
  while (kept > 1 && is_style_word(words[kept - 1])) {
    --kept;
    if (kept > 1 && is_style_word_prefix(words[kept - 1]) && !is_numeric_weight_word(words[kept])) {
      --kept;
    }
  }
  const auto join = [&words](std::size_t from, std::size_t to) {
    std::string joined;
    for (std::size_t i = from; i < to; ++i) {
      if (!joined.empty()) {
        joined += ' ';
      }
      joined += words[i];
    }
    return joined;
  };
  return FontNameParts{join(0, kept), join(kept, words.size())};
}

namespace {

// Words of a family name: split at spaces, hyphens, underscores and lower-to-upper case changes,
// lower-cased (ASCII only; other bytes stay as they are).
std::vector<std::string> family_name_words(std::string_view family) {
  std::vector<std::string> words;
  std::string word;
  const auto flush = [&words, &word] {
    if (!word.empty()) {
      words.push_back(word);
      word.clear();
    }
  };
  for (std::size_t i = 0; i < family.size(); ++i) {
    const auto byte = static_cast<unsigned char>(family[i]);
    if (byte == ' ' || byte == '-' || byte == '_') {
      flush();
      continue;
    }
    const bool upper = byte >= 'A' && byte <= 'Z';
    if (upper && i > 0) {
      const auto previous = static_cast<unsigned char>(family[i - 1]);
      if (previous >= 'a' && previous <= 'z') {
        flush();
      }
    }
    word.push_back(upper ? static_cast<char>(byte - 'A' + 'a') : family[i]);
  }
  flush();
  return words;
}

constexpr std::string_view kSymbolWords[] = {"wingdings", "webdings", "dingbats", "marlett"};
// Whole names (lower case) of symbol fonts no word gives away: URW's base 35 symbol and dingbat
// fonts on Linux (GitHub issue 691 follow-up). Their Type 1 copies carry no OS/2 table to say so.
constexpr std::string_view kSymbolFamilyNames[] = {"standard symbols ps", "standard symbols l", "d050000l"};
constexpr std::string_view kMonoWords[] = {"mono", "monospace", "monospaced", "code", "console", "typewriter",
                                           "courier", "terminal"};
constexpr std::string_view kSansWords[] = {"sans", "gothic", "grotesk", "grotesque", "hei"};
constexpr std::string_view kSerifWords[] = {"serif", "mincho", "ming", "song", "antiqua", "slab"};

bool has_any_word(const std::vector<std::string>& words, std::span<const std::string_view> wanted) {
  return std::ranges::any_of(words, [wanted](const std::string& word) {
    return std::ranges::find(wanted, std::string_view(word)) != wanted.end();
  });
}

constexpr std::string_view kSerifDefaults[] = {"Times New Roman", "Georgia", "Cambria", "Liberation Serif",
                                               "Noto Serif", "DejaVu Serif", "Tinos", "Times"};
constexpr std::string_view kSansDefaults[] = {"Arial", "Segoe UI", "Helvetica", "Liberation Sans",
                                              "Noto Sans", "DejaVu Sans", "Arimo"};
constexpr std::string_view kMonoDefaults[] = {"Consolas", "Courier New", "Menlo", "Liberation Mono",
                                              "DejaVu Sans Mono", "Noto Sans Mono", "Cousine", "Courier"};

}  // namespace

FontClass classify_font_name_words(std::string_view family) {
  std::string lower(family);
  std::ranges::transform(lower, lower.begin(), [](char ch) {
    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
  });
  const auto words = family_name_words(family);
  if (has_any_word(words, kSymbolWords) || std::ranges::find(kSymbolFamilyNames, std::string_view(lower)) !=
                                               std::ranges::end(kSymbolFamilyNames)) {
    return FontClass::symbol;
  }
  if (has_any_word(words, kMonoWords)) {
    return FontClass::mono;
  }
  if (has_any_word(words, kSansWords)) {
    return FontClass::sans;
  }
  if (has_any_word(words, kSerifWords)) {
    return FontClass::serif;
  }
  return FontClass::unknown;
}

FontClass font_class_for_name(std::string_view family) {
  if (const auto found = find_font_substitutes(family); found.has_value() && found->entry != nullptr) {
    return found->entry->font_class;
  }
  return classify_font_name_words(family);
}

std::span<const std::string_view> same_class_default_families(FontClass font_class) noexcept {
  switch (font_class) {
    case FontClass::serif:
      return kSerifDefaults;
    case FontClass::sans:
      return kSansDefaults;
    case FontClass::mono:
      return kMonoDefaults;
    case FontClass::unknown:
    case FontClass::script:
    case FontClass::display:
    case FontClass::symbol:
      break;
  }
  return {};
}

std::vector<FontSubstituteSuggestion> rank_font_substitutes(const FontSubstituteEntry& entry,
                                                            const std::function<bool(std::string_view)>& usable) {
  std::vector<FontSubstituteSuggestion> ranked;
  std::vector<std::string> seen{font_substitute_key(entry.family)};
  for (const auto match :
       {FontSubstituteMatch::metric, FontSubstituteMatch::newer_release, FontSubstituteMatch::lookalike}) {
    for (const auto& candidate : entry.candidates) {
      if (candidate.match != match) {
        continue;
      }
      auto key = font_substitute_key(candidate.family);
      if (std::ranges::find(seen, key) != seen.end()) {
        continue;
      }
      seen.push_back(std::move(key));
      if (usable && usable(candidate.family)) {
        ranked.push_back(FontSubstituteSuggestion{std::string(candidate.family), candidate.match});
      }
    }
  }
  return ranked;
}

}  // namespace patchy
