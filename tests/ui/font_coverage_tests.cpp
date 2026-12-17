// Every character a shipped catalog uses must exist in a font the web build bundles
// (docs/fonts.md, docs/localization.md).
//
// The browser exposes no system fonts, so on wasm the bundled trees under
// third_party/fonts-web and third_party/fonts (the faces every platform ships, Noto
// Naskh Arabic among them) are the whole font inventory: a character no bundled face
// covers renders as a box. Desktop builds fall back to the operating system's fonts
// and are not affected, which is why this reads the source tree rather than the
// running font database. Before September 2026 the only bundled CJK face was
// Noto Sans JP, and 279 of Simplified Chinese's 1132 characters had no glyph.
//
// A new translation that introduces an uncovered character fails here. The fix is a
// wider bundled font, not a reworded translation.

#include "test_harness.hpp"
#include "ui_test_groups.hpp"
#include "ui/localization.hpp"
#include "ui/ui_font.hpp"
#include <QProcess>
#include <QProcessEnvironment>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QRawFont>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QXmlStreamReader>
#include <algorithm>
#include <cstdio>
#include <vector>

namespace {

QStringList bundled_web_font_files() {
  QStringList files;
  for (const auto* tree : {PATCHY_SOURCE_DIR "/third_party/fonts-web", PATCHY_SOURCE_DIR "/third_party/fonts"}) {
    const QDir root(QString::fromUtf8(tree));
    for (const auto& family : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
      const QDir dir(root.filePath(family));
      for (const auto& file :
           dir.entryList({QStringLiteral("*.ttf"), QStringLiteral("*.otf")}, QDir::Files, QDir::Name)) {
        files.push_back(dir.filePath(file));
      }
    }
  }
  return files;
}

// Characters that appear in a catalog's translated text. The English sources are left
// out on purpose: the point is what a translation adds.
QList<char32_t> catalog_characters(const QString& language) {
  const auto path = QStringLiteral(PATCHY_SOURCE_DIR "/translations/patchy_%1.ts").arg(language);
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    std::fprintf(stderr, "cannot open %s\n", qPrintable(path));
    CHECK(false);
  }
  QXmlStreamReader xml(&file);
  QSet<char32_t> characters;
  bool in_translation = false;
  while (!xml.atEnd()) {
    xml.readNext();
    if (xml.isStartElement() && xml.name() == u"translation") {
      in_translation = true;
    } else if (xml.isEndElement() && xml.name() == u"translation") {
      in_translation = false;
    } else if (in_translation && xml.isCharacters()) {
      for (const auto rune : xml.text().toString().toUcs4()) {
        if (rune != U'\n' && rune != U'\r' && rune != U'\t') {
          characters.insert(rune);
        }
      }
    }
  }
  CHECK(!xml.hasError());
  auto list = characters.values();
  std::sort(list.begin(), list.end());
  return list;
}

void ui_bundled_web_fonts_cover_every_catalog_character() {
  std::vector<QRawFont> fonts;
  for (const auto& file : bundled_web_font_files()) {
    QRawFont font(file, 16.0);
    if (!font.isValid()) {
      std::fprintf(stderr, "unreadable bundled font %s\n", qPrintable(file));
      CHECK(false);
    }
    fonts.push_back(std::move(font));
  }
  CHECK(fonts.size() > 20);

  QStringList failures;
  for (const auto& language : patchy::ui::LocalizationManager::instance().languages()) {
    if (language.code == patchy::ui::LocalizationManager::source_language()) {
      continue;  // English is the source text; the Latin faces cover it
    }
    QStringList missing;
    const auto characters = catalog_characters(language.code);
    CHECK(!characters.isEmpty());
    for (const auto rune : characters) {
      const bool covered = std::any_of(fonts.begin(), fonts.end(), [rune](const QRawFont& font) {
        return font.supportsCharacter(static_cast<uint>(rune));
      });
      if (!covered) {
        missing.push_back(QStringLiteral("U+%1 %2")
                              .arg(static_cast<uint>(rune), 4, 16, QLatin1Char('0'))
                              .arg(QString::fromUcs4(&rune, 1)));
      }
    }
    if (!missing.isEmpty()) {
      failures.push_back(QStringLiteral("%1: %2 of %3 characters have no glyph in any bundled web font: %4")
                             .arg(language.code)
                             .arg(missing.size())
                             .arg(characters.size())
                             .arg(missing.mid(0, 40).join(QStringLiteral(", "))));
    }
  }
  for (const auto& failure : failures) {
    std::fprintf(stderr, "%s\n", qPrintable(failure));
  }
  CHECK(failures.isEmpty());
}

void ui_wasm_cjk_fallback_order_follows_the_language() {
  using patchy::ui::wasm_cjk_fallback_families;
  const auto jp = QStringLiteral("Noto Sans JP");
  const auto sc = QStringLiteral("Noto Sans SC");
  const auto tc = QStringLiteral("Noto Sans TC");
  const auto ko = QStringLiteral("NanumGothic");
  // The three families share most Han codepoints and Qt takes the first that has the
  // glyph, so the language decides whose shapes win.
  CHECK(wasm_cjk_fallback_families(QStringLiteral("zh_CN")) == QStringList({sc, tc, jp, ko}));
  CHECK(wasm_cjk_fallback_families(QStringLiteral("zh_TW")) == QStringList({tc, sc, jp, ko}));
  CHECK(wasm_cjk_fallback_families(QStringLiteral("ja")) == QStringList({jp, sc, tc, ko}));
  CHECK(wasm_cjk_fallback_families(QStringLiteral("en")) == QStringList({jp, sc, tc, ko}));
  CHECK(wasm_cjk_fallback_families(QString()) == QStringList({jp, sc, tc, ko}));
  CHECK(wasm_cjk_fallback_families(QStringLiteral("ko")) == QStringList({ko, jp, sc, tc}));
  CHECK(wasm_cjk_fallback_families(QStringLiteral("ko-KR")) == QStringList({ko, jp, sc, tc}));
  // Every shipped language resolves to a list naming each bundled CJK family once.
  for (const auto& language : patchy::ui::LocalizationManager::instance().languages()) {
    const auto families = wasm_cjk_fallback_families(language.code);
    CHECK(families.size() == 4);
    CHECK(families.contains(jp) && families.contains(sc) && families.contains(tc) && families.contains(ko));
  }
}

// What the web build offers for a missing font: Noto Sans unless the text needs another script.
void ui_wasm_missing_font_fallback_follows_the_text() {
  using patchy::ui::wasm_missing_font_fallback_families;
  const auto first = [](const QString& text, const char* language) {
    return wasm_missing_font_fallback_families(text, QString::fromLatin1(language)).value(0);
  };
  for (const auto* language : {"en", "ja", "ko", "zh_CN", "he", ""}) {
    CHECK(first(QStringLiteral("Grand Opening 2026"), language) == QStringLiteral("Noto Sans"));
    CHECK(first(QString(), language) == QStringLiteral("Noto Sans"));
  }
  CHECK(first(QStringLiteral("2026\u5E74 Sale"), "en") == QStringLiteral("Noto Sans JP"));
  CHECK(first(QStringLiteral("\u4EF7\u683C"), "zh_CN") == QStringLiteral("Noto Sans SC"));
  CHECK(first(QStringLiteral("\uD55C\uAE00"), "en") == QStringLiteral("NanumGothic"));
  CHECK(first(QStringLiteral("\u05E9\u05DC\u05D5\u05DD"), "en") == QStringLiteral("Liberation Sans"));
  CHECK(first(QStringLiteral("\u0645\u0631\u062D\u0628\u0627"), "en") == QStringLiteral("Noto Naskh Arabic"));
  for (const auto& text : {QString(), QStringLiteral("abc"), QStringLiteral("\u5E74\u05E9\u0645\uD55C")}) {
    auto families = wasm_missing_font_fallback_families(text, QStringLiteral("en"));
    CHECK(families.size() == 7);
    CHECK(families.removeDuplicates() == 0);
  }
}

// Noto Sans has no Hebrew and no Arabic: the web interface names the bundled family that
// does, ahead of the CJK fallbacks, and the named family really covers the catalog.
void ui_wasm_script_fallback_covers_hebrew_and_arabic() {
  using patchy::ui::wasm_script_fallback_families;
  CHECK(wasm_script_fallback_families(QStringLiteral("he")) == QStringList({QStringLiteral("Liberation Sans")}));
  CHECK(wasm_script_fallback_families(QStringLiteral("ar")) == QStringList({QStringLiteral("Noto Naskh Arabic")}));
  for (const auto* code : {"en", "de", "ja", "zh_TW", "ru", ""}) {
    CHECK(wasm_script_fallback_families(QString::fromLatin1(code)).isEmpty());
  }
  const auto covered_by = [](const QString& language, const QString& file, const QString& family) {
    QRawFont font(file, 16.0);
    CHECK(font.isValid());
    CHECK(font.familyName() == family);
    int script_letters = 0;
    for (const auto rune : catalog_characters(language)) {
      const auto direction = QChar::direction(rune);
      if (direction != QChar::DirR && direction != QChar::DirAL) {
        continue;
      }
      ++script_letters;
      if (!font.supportsCharacter(static_cast<uint>(rune))) {
        std::fprintf(stderr, "%s: U+%04X has no glyph in %s\n", qPrintable(language), static_cast<uint>(rune),
                     qPrintable(family));
        CHECK(false);
      }
    }
    CHECK(script_letters >= 22);
  };
  covered_by(QStringLiteral("he"), QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/liberation/LiberationSans-Regular.ttf"),
             QStringLiteral("Liberation Sans"));
  covered_by(QStringLiteral("ar"),
             QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts/noto_naskh_arabic/NotoNaskhArabic-Regular.ttf"),
             QStringLiteral("Noto Naskh Arabic"));
}

void ui_windows_ui_font_adds_the_languages_cjk_family() {
  using patchy::ui::windows_ui_font_families;
  const auto arial = QStringLiteral("Arial");
  const QStringList installed = {QStringLiteral("Arial"),         QStringLiteral("Microsoft JhengHei UI"),
                                 QStringLiteral("Microsoft JhengHei"), QStringLiteral("microsoft yahei ui"),
                                 QStringLiteral("Yu Gothic UI"),  QStringLiteral("Meiryo UI"),
                                 QStringLiteral("Malgun Gothic"), QStringLiteral("MingLiU")};
  CHECK(windows_ui_font_families(arial, QStringLiteral("zh_TW"), installed) ==
        QStringList({arial, QStringLiteral("Microsoft JhengHei UI")}));
  // The name as written in the candidate list, matched case-insensitively.
  CHECK(windows_ui_font_families(arial, QStringLiteral("zh_CN"), installed) ==
        QStringList({arial, QStringLiteral("Microsoft YaHei UI")}));
  CHECK(windows_ui_font_families(arial, QStringLiteral("ja"), installed) ==
        QStringList({arial, QStringLiteral("Yu Gothic UI")}));
  CHECK(windows_ui_font_families(arial, QStringLiteral("ko"), installed) ==
        QStringList({arial, QStringLiteral("Malgun Gothic")}));
  // An older system without the UI variant takes the older family.
  CHECK(windows_ui_font_families(arial, QStringLiteral("zh_TW"), {arial, QStringLiteral("Microsoft JhengHei")}) ==
        QStringList({arial, QStringLiteral("Microsoft JhengHei")}));
  CHECK(windows_ui_font_families(arial, QStringLiteral("ja"), {arial, QStringLiteral("Meiryo UI")}) ==
        QStringList({arial, QStringLiteral("Meiryo UI")}));
  // None installed, or a language without CJK text: the Latin family alone, Qt's fallback as before.
  CHECK(windows_ui_font_families(arial, QStringLiteral("zh_TW"), {arial, QStringLiteral("MingLiU")}) ==
        QStringList({arial}));
  for (const auto& language : patchy::ui::LocalizationManager::instance().languages()) {
    const auto families = windows_ui_font_families(arial, language.code, installed);
    const bool cjk = language.code.startsWith(QStringLiteral("zh")) || language.code.startsWith(QStringLiteral("ja")) ||
                     language.code.startsWith(QStringLiteral("ko"));
    CHECK(families.size() == (cjk ? 2 : 1));
    CHECK(families.front() == arial);  // `installed` has no Arabic family, so Arabic is the Latin one too
  }
}

// Arial draws Arabic much smaller than its Latin, and a family listed after it is never asked
// for a script Arial has. So an Arabic interface leads with the family Windows uses for its
// own Arabic interface, and the Latin family is found again on the next language switch.
void ui_windows_ui_font_leads_with_an_arabic_family() {
  using patchy::ui::windows_latin_ui_family;
  using patchy::ui::windows_ui_font_families;
  const auto arial = QStringLiteral("Arial");
  const auto segoe = QStringLiteral("Segoe UI");
  const auto tahoma = QStringLiteral("Tahoma");
  const QStringList installed = {arial, QStringLiteral("segoe ui"), tahoma, QStringLiteral("Malgun Gothic")};
  CHECK(windows_ui_font_families(arial, QStringLiteral("ar"), installed) == QStringList({segoe, arial}));
  CHECK(windows_ui_font_families(arial, QStringLiteral("ar"), {arial, tahoma}) == QStringList({tahoma, arial}));
  // The Latin family is already the Arabic one: listed once.
  CHECK(windows_ui_font_families(segoe, QStringLiteral("ar"), installed) == QStringList({segoe}));
  // Neither installed: the Latin family alone, as before.
  CHECK(windows_ui_font_families(arial, QStringLiteral("ar"), {arial}) == QStringList({arial}));
  // Hebrew stays on the Latin family, whose Hebrew matches its Latin.
  CHECK(windows_ui_font_families(arial, QStringLiteral("he"), installed) == QStringList({arial}));

  // Leaving Arabic: the Latin family comes from the installed candidates, not from the head
  // of the Arabic list, so English does not stay in Segoe UI.
  const auto arabic_list = windows_ui_font_families(arial, QStringLiteral("ar"), installed);
  const auto latin = windows_latin_ui_family(arabic_list, installed);
  CHECK(latin == arial);
  CHECK(windows_ui_font_families(latin, QStringLiteral("en"), installed) == QStringList({arial}));
  CHECK(windows_ui_font_families(latin, QStringLiteral("ko"), installed) ==
        QStringList({arial, QStringLiteral("Malgun Gothic")}));
  // A database with none of the candidates keeps whatever leads the current list.
  CHECK(windows_latin_ui_family({QStringLiteral("Verdana")}, {QStringLiteral("Verdana")}) == QStringLiteral("Verdana"));
  CHECK(windows_latin_ui_family({}, {}).isEmpty());
}

// "These languages always show something": on a system with no Hebrew and no Arabic font, the
// fonts Patchy registers draw both. A child process holds a font database with only a Latin
// interface font, the fonts every platform registers (Noto Naskh Arabic) and the Hebrew
// fallback Linux adds; Qt's own fallback must then reach them from the Latin font, regular and
// bold. The offscreen platform lists no system fonts on Windows; on Linux the child gets a
// fontconfig file that names no font folder. macOS always has system fonts for both scripts
// (the fallback registers nothing there), so only "no missing glyph" is asserted.
void ui_script_fallback_fonts_draw_hebrew_and_arabic() {
  QProcess probe;
  probe.setProgram(QCoreApplication::applicationFilePath());
  probe.setArguments({QStringLiteral("--script-fallback-fonts-probe")});
  auto environment = QProcessEnvironment::systemEnvironment();
#if defined(Q_OS_LINUX)
  const QDir config_dir(QDir::current().absoluteFilePath(QStringLiteral("test-artifacts/no-system-fonts")));
  CHECK(QDir().mkpath(config_dir.absolutePath()));
  QFile config(config_dir.filePath(QStringLiteral("fonts.conf")));
  CHECK(config.open(QIODevice::WriteOnly | QIODevice::Truncate));
  config.write("<?xml version=\"1.0\"?>\n<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">\n<fontconfig>\n  <cachedir>");
  config.write(config_dir.filePath(QStringLiteral("cache")).toUtf8());
  config.write("</cachedir>\n</fontconfig>\n");
  config.close();
  environment.insert(QStringLiteral("FONTCONFIG_FILE"), config.fileName());
#endif
  probe.setProcessEnvironment(environment);
  probe.start();
  CHECK(probe.waitForStarted(30000));
  CHECK(probe.waitForFinished(120000));
  auto output = QString::fromUtf8(probe.readAllStandardOutput());
  output.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  if (probe.exitStatus() != QProcess::NormalExit || probe.exitCode() != 0) {
    std::printf("  script-fallback-fonts probe output:\n%s\n%s\n", output.toUtf8().constData(),
                probe.readAllStandardError().constData());
  }
  CHECK(probe.exitStatus() == QProcess::NormalExit);
  CHECK(probe.exitCode() == 0);
  const auto lines = output.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  const auto line_starting = [&](const QString& prefix) {
    for (const auto& line : lines) {
      if (line.startsWith(prefix)) {
        return line;
      }
    }
    return QString();
  };
  for (const auto* key : {"he: ", "he-bold: ", "ar: ", "ar-bold: "}) {
    const auto line = line_starting(QString::fromLatin1(key));
    CHECK(!line.isEmpty());
    CHECK(line.endsWith(QStringLiteral(" missing=0")));
    CHECK(!line.contains(QStringLiteral("glyphs=0 ")));
  }
#if !defined(Q_OS_MACOS)
  // No system font in the child: the registered faces are the ones that drew the text.
  CHECK(line_starting(QStringLiteral("hebrew-families-before: ")) == QStringLiteral("hebrew-families-before: 0"));
  CHECK(line_starting(QStringLiteral("hebrew-fallback-registered: ")) ==
        QStringLiteral("hebrew-fallback-registered: Liberation Sans"));
  CHECK(line_starting(QStringLiteral("hebrew-fallback-registered-again: ")) ==
        QStringLiteral("hebrew-fallback-registered-again: 0"));
  CHECK(line_starting(QStringLiteral("he: ")).startsWith(QStringLiteral("he: Liberation Sans glyphs=")));
  CHECK(line_starting(QStringLiteral("he-bold: ")).startsWith(QStringLiteral("he-bold: Liberation Sans glyphs=")));
  CHECK(line_starting(QStringLiteral("ar: ")).startsWith(QStringLiteral("ar: Noto Naskh Arabic glyphs=")));
  CHECK(line_starting(QStringLiteral("ar-bold: ")).startsWith(QStringLiteral("ar-bold: Noto Naskh Arabic glyphs=")));
#endif
}

void ui_bundled_web_fonts_cover_modern_korean_in_both_weights() {
  for (const auto* weight : {"Regular", "Bold"}) {
    const auto path = QStringLiteral(PATCHY_SOURCE_DIR "/third_party/fonts-web/nanum_gothic/NanumGothic-%1.ttf")
                          .arg(QString::fromLatin1(weight));
    const QRawFont font(path, 16.0);
    CHECK(font.isValid());
    CHECK(font.familyName() == QStringLiteral("NanumGothic"));
    CHECK(font.weight() == (QString::fromLatin1(weight) == QStringLiteral("Bold") ? QFont::Bold : QFont::Normal));
    for (uint codepoint = 0xAC00; codepoint <= 0xD7A3; ++codepoint) {
      CHECK(font.supportsCharacter(codepoint));
    }
    const auto glyphs = font.glyphIndexesForString(QStringLiteral("한국어 파일 편집 레이어 저장"));
    CHECK(!glyphs.isEmpty());
    CHECK(std::all_of(glyphs.cbegin(), glyphs.cend(), [](quint32 glyph) { return glyph != 0; }));
  }
}

}  // namespace

std::vector<patchy::test::TestCase> font_coverage_tests() {
  return {
      {"ui_bundled_web_fonts_cover_every_catalog_character", ui_bundled_web_fonts_cover_every_catalog_character},
      {"ui_bundled_web_fonts_cover_modern_korean_in_both_weights", ui_bundled_web_fonts_cover_modern_korean_in_both_weights},
      {"ui_wasm_cjk_fallback_order_follows_the_language", ui_wasm_cjk_fallback_order_follows_the_language},
      {"ui_wasm_missing_font_fallback_follows_the_text", ui_wasm_missing_font_fallback_follows_the_text},
      {"ui_wasm_script_fallback_covers_hebrew_and_arabic", ui_wasm_script_fallback_covers_hebrew_and_arabic},
      {"ui_windows_ui_font_adds_the_languages_cjk_family", ui_windows_ui_font_adds_the_languages_cjk_family},
      {"ui_windows_ui_font_leads_with_an_arabic_family", ui_windows_ui_font_leads_with_an_arabic_family},
      {"ui_script_fallback_fonts_draw_hebrew_and_arabic", ui_script_fallback_fonts_draw_hebrew_and_arabic},
  };
}
