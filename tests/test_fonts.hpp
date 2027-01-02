#pragma once

// Cross-platform test font registration (see docs/platform.md and docs/testing.md).
//
// The offscreen platform does not enumerate installed system fonts on any OS, so tests
// register the font FILES they need with QFontDatabase::addApplicationFont. All such
// registration goes through this header: the Windows candidate lists are the exact
// historical ones (so Windows pixel baselines never move), macOS/Linux list the closest
// stock system equivalents, and a role with no usable candidate on the current machine
// registers nothing -- tests must keep degrading gracefully (skip with a reason, or take
// their substitution path) exactly as they already do when a font file is absent.
//
// Never call QFontDatabase::removeApplicationFont to clean up: invalidating an in-use
// font cache can hard-crash the suite (see docs/testing.md).

#include "local_psd_fixtures.hpp"
#include "ui/qt_paths.hpp"

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QString>
#include <QStringList>

namespace patchy::test {

enum class TestFontRole {
  UiDefault,       // Arial/Segoe/Calibri-class family used as the suite-wide widget font
  CenturyGothic,   // GOTHIC.TTF on Windows (Century Gothic; PSD fixture text face)
  Verdana,
  ArialBlack,
  Candara,         // restaurant-menu fixture description face (Candara-BoldItalic)
  Georgia,         // Dungeon Scroll fixture heading face (Georgia-Italic + faux bold)
  BookmanOldStyle, // Dungeon Scroll fixture button face (BookmanOldStyle-Italic)
  JapaneseGothic,  // a Japanese-writing-system family (font picker preview tests)
  ChineseUi,       // Simplified and Traditional Chinese UI families (Preferences captures)
  Wingdings,       // a symbol-writing-system family (font picker preview tests)
  TimesNewRoman,   // .af mixed-run text fixture face
  TimesNewRomanFaces,  // Times New Roman with all four faces, where the machine has it (issue 851)
  CourierNew,      // .af mixed-run text fixture face
  FranklinGothicMedium,  // a GDI family DirectWrite files as "Franklin Gothic" + face "Medium"
  BalmoralLet,     // the issue 16/20 reporter's script face, from the gitignored local fixtures only
  ColorEmoji,      // the system's emoji, pictures in their own colours (issue 896)
  ScriptFeatures,  // faces whose swash and contextual alternates change glyphs (Comic Sans, Segoe Script)
};

inline QStringList test_font_candidates(TestFontRole role) {
  switch (role) {
    case TestFontRole::ColorEmoji:
#if defined(Q_OS_WIN)
      return {QStringLiteral("C:/Windows/Fonts/seguiemj.ttf")};
#elif defined(Q_OS_MACOS)
      return {QStringLiteral("/System/Library/Fonts/Apple Color Emoji.ttc")};
#else
      return {QStringLiteral("/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf"),
              QStringLiteral("/usr/share/fonts/noto-emoji/NotoColorEmoji.ttf")};
#endif
    case TestFontRole::ScriptFeatures:
#if defined(Q_OS_WIN)
      return {QStringLiteral("C:/Windows/Fonts/comic.ttf"), QStringLiteral("C:/Windows/Fonts/segoesc.ttf")};
#else
      return {};
#endif
    case TestFontRole::UiDefault:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/arial.ttf"),
          QStringLiteral("C:/Windows/Fonts/arialbd.ttf"),
          QStringLiteral("C:/Windows/Fonts/ariali.ttf"),
          QStringLiteral("C:/Windows/Fonts/arialbi.ttf"),
          QStringLiteral("C:/Windows/Fonts/segoeui.ttf"),
          QStringLiteral("C:/Windows/Fonts/segoeuib.ttf"),
          QStringLiteral("C:/Windows/Fonts/segoeuii.ttf"),
          QStringLiteral("C:/Windows/Fonts/segoeuiz.ttf"),
          QStringLiteral("C:/Windows/Fonts/calibri.ttf"),
          QStringLiteral("C:/Windows/Fonts/calibrib.ttf"),
          QStringLiteral("C:/Windows/Fonts/calibrii.ttf"),
          QStringLiteral("C:/Windows/Fonts/calibriz.ttf"),
      };
#elif defined(Q_OS_MACOS)
      return {
          QStringLiteral("/System/Library/Fonts/Supplemental/Arial.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Arial Bold.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Arial Italic.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Arial Bold Italic.ttf"),
      };
#else
      // Two layouts, never both on one machine: Debian/Ubuntu's, and the Flatpak
      // runtime's (org.kde.Platform), which the Linux suite runs in (docs/linux-testing.md).
      return {
          QStringLiteral("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"),
          QStringLiteral("/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"),
          QStringLiteral("/usr/share/fonts/truetype/liberation/LiberationSans-Italic.ttf"),
          QStringLiteral("/usr/share/fonts/truetype/liberation/LiberationSans-BoldItalic.ttf"),
          QStringLiteral("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"),
          QStringLiteral("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"),
          QStringLiteral("/usr/share/fonts/liberation-fonts/LiberationSans-Regular.ttf"),
          QStringLiteral("/usr/share/fonts/liberation-fonts/LiberationSans-Bold.ttf"),
          QStringLiteral("/usr/share/fonts/liberation-fonts/LiberationSans-Italic.ttf"),
          QStringLiteral("/usr/share/fonts/liberation-fonts/LiberationSans-BoldItalic.ttf"),
          QStringLiteral("/usr/share/fonts/dejavu/DejaVuSans.ttf"),
          QStringLiteral("/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf"),
      };
#endif
    case TestFontRole::CenturyGothic:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/GOTHIC.TTF"),
          QStringLiteral("C:/Windows/Fonts/GOTHICB.TTF"),
      };
#else
      return {};  // no stock equivalent; tests take their substitution path
#endif
    case TestFontRole::Verdana:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/verdana.ttf"),
          QStringLiteral("C:/Windows/Fonts/verdanab.ttf"),
          QStringLiteral("C:/Windows/Fonts/verdanai.ttf"),
          QStringLiteral("C:/Windows/Fonts/verdanaz.ttf"),
      };
#elif defined(Q_OS_MACOS)
      return {
          QStringLiteral("/System/Library/Fonts/Supplemental/Verdana.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Verdana Bold.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Verdana Italic.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Verdana Bold Italic.ttf"),
      };
#else
      return {};  // DejaVu is metric-compatible but registers under its own family name
#endif
    case TestFontRole::ArialBlack:
#if defined(Q_OS_WIN)
      return {QStringLiteral("C:/Windows/Fonts/ariblk.ttf")};
#elif defined(Q_OS_MACOS)
      return {QStringLiteral("/System/Library/Fonts/Supplemental/Arial Black.ttf")};
#else
      return {};
#endif
    case TestFontRole::Candara:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/Candara.ttf"),
          QStringLiteral("C:/Windows/Fonts/Candarab.ttf"),
          QStringLiteral("C:/Windows/Fonts/Candarai.ttf"),
          QStringLiteral("C:/Windows/Fonts/Candaraz.ttf"),
      };
#else
      return {};  // no stock equivalent; tests take their substitution path
#endif
    case TestFontRole::Georgia:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/georgia.ttf"),
          QStringLiteral("C:/Windows/Fonts/georgiab.ttf"),
          QStringLiteral("C:/Windows/Fonts/georgiai.ttf"),
          QStringLiteral("C:/Windows/Fonts/georgiaz.ttf"),
      };
#elif defined(Q_OS_MACOS)
      return {
          QStringLiteral("/System/Library/Fonts/Supplemental/Georgia.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Georgia Bold.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Georgia Italic.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Georgia Bold Italic.ttf"),
      };
#else
      return {};  // no stock equivalent; tests take their substitution path
#endif
    case TestFontRole::BookmanOldStyle:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/BOOKOS.TTF"),
          QStringLiteral("C:/Windows/Fonts/BOOKOSB.TTF"),
          QStringLiteral("C:/Windows/Fonts/BOOKOSI.TTF"),
          QStringLiteral("C:/Windows/Fonts/BOOKOSBI.TTF"),
      };
#else
      return {};  // no stock equivalent; tests take their substitution path
#endif
    case TestFontRole::JapaneseGothic:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/msgothic.ttc"),
          QStringLiteral("C:/Windows/Fonts/YuGothM.ttc"),
      };
#elif defined(Q_OS_LINUX)
      // The Flatpak runtime ships no CJK face; inside it the host's fonts are under /run/host.
      return {QStringLiteral("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"),
              QStringLiteral("/run/host/fonts/opentype/noto/NotoSansCJK-Regular.ttc")};
#else
      return {};  // macOS ships Hiragino under non-ASCII paths; tests skip with a reason
#endif
    case TestFontRole::ChineseUi:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/msyh.ttc"),
          QStringLiteral("C:/Windows/Fonts/msjh.ttc"),
      };
#elif defined(Q_OS_LINUX)
      return {QStringLiteral("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"),
              QStringLiteral("/run/host/fonts/opentype/noto/NotoSansCJK-Regular.ttc")};
#else
      return {};
#endif
    case TestFontRole::Wingdings:
#if defined(Q_OS_WIN)
      return {QStringLiteral("C:/Windows/Fonts/wingding.ttf")};
#elif defined(Q_OS_MACOS)
      return {QStringLiteral("/System/Library/Fonts/Supplemental/Wingdings.ttf")};
#else
      return {};
#endif
    case TestFontRole::TimesNewRoman:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/times.ttf"),
          QStringLiteral("C:/Windows/Fonts/timesbd.ttf"),
      };
#elif defined(Q_OS_MACOS)
      return {QStringLiteral("/System/Library/Fonts/Supplemental/Times New Roman.ttf")};
#else
      return {};  // Liberation Serif registers under its own family name
#endif
    case TestFontRole::TimesNewRomanFaces: {
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/times.ttf"),
          QStringLiteral("C:/Windows/Fonts/timesbd.ttf"),
          QStringLiteral("C:/Windows/Fonts/timesi.ttf"),
          QStringLiteral("C:/Windows/Fonts/timesbi.ttf"),
      };
#elif defined(Q_OS_MACOS)
      return {
          QStringLiteral("/System/Library/Fonts/Supplemental/Times New Roman.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Times New Roman Bold.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Times New Roman Italic.ttf"),
          QStringLiteral("/System/Library/Fonts/Supplemental/Times New Roman Bold Italic.ttf"),
      };
#else
      // ttf-mscorefonts-installer's files, seen from the host or from the Flatpak, and the
      // same names in the user's own font folder.
      QStringList candidates;
      for (const auto& folder : {QStringLiteral("/usr/share/fonts/truetype/msttcorefonts"),
                                 QStringLiteral("/run/host/fonts/truetype/msttcorefonts"),
                                 QStringLiteral("/run/host/user-fonts"),
                                 QDir::homePath() + QStringLiteral("/.local/share/fonts")}) {
        for (const auto& face : {QStringLiteral("Times_New_Roman.ttf"), QStringLiteral("Times_New_Roman_Bold.ttf"),
                                 QStringLiteral("Times_New_Roman_Italic.ttf"),
                                 QStringLiteral("Times_New_Roman_Bold_Italic.ttf")}) {
          candidates.push_back(folder + QLatin1Char('/') + face);
        }
      }
      return candidates;
#endif
    }
    case TestFontRole::CourierNew:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/cour.ttf"),
          QStringLiteral("C:/Windows/Fonts/courbd.ttf"),
      };
#elif defined(Q_OS_MACOS)
      return {QStringLiteral("/System/Library/Fonts/Supplemental/Courier New.ttf")};
#else
      return {};  // Liberation Mono registers under its own family name
#endif
    case TestFontRole::FranklinGothicMedium:
#if defined(Q_OS_WIN)
      return {
          QStringLiteral("C:/Windows/Fonts/framd.ttf"),
          QStringLiteral("C:/Windows/Fonts/framdit.ttf"),
      };
#else
      return {};  // the Windows-only GDI/DirectWrite naming split has no equivalent elsewhere
#endif
    case TestFontRole::BalmoralLet:
      // A commercial face the reporter supplied with "La methode.psd" (issues 16 and 20). It
      // lives only in the gitignored local-test-fixtures tree and is never committed; tests that
      // need it skip when the file is absent.
#ifdef PATCHY_SOURCE_DIR
      return {patchy::ui::to_qstring(local_fixtures_root() / "fonts" / "Balmoral LET Plain.ttf")};
#else
      return {};
#endif
  }
  return {};
}

// Registers every candidate file that exists for the role. Callers keep their own
// semantic availability checks (family present, style present) and skip paths.
inline void register_test_fonts(TestFontRole role) {
  for (const auto& path : test_font_candidates(role)) {
    if (QFileInfo::exists(path)) {
      (void)QFontDatabase::addApplicationFont(path);
    }
  }
}

// The suite-wide widget font: an Arial-class family at a fixed point size so text
// metrics stay deterministic within a platform. Mirrors the app's font bootstrap but
// forces the size on every platform (tests want stable layout, not native sizing).
inline QFont visual_test_font(int point_size = 9) {
#if defined(Q_OS_LINUX)
  const QStringList preferred_families = {QStringLiteral("Liberation Sans"), QStringLiteral("DejaVu Sans")};
#else
  const QStringList preferred_families = {QStringLiteral("Arial")};
#endif
  QString preferred_family;
  QString first_family;
  for (const auto& path : test_font_candidates(TestFontRole::UiDefault)) {
    if (!QFileInfo::exists(path)) {
      continue;
    }
    const auto font_id = QFontDatabase::addApplicationFont(path);
    const auto families = QFontDatabase::applicationFontFamilies(font_id);
    if (first_family.isEmpty() && !families.isEmpty()) {
      first_family = families.front();
    }
    for (const auto& wanted : preferred_families) {
      if (families.contains(wanted) && (preferred_family.isEmpty() || wanted == preferred_families.front())) {
        preferred_family = wanted;
        break;
      }
    }
  }
  if (preferred_family.isEmpty()) {
    preferred_family = first_family;
  }
  if (!preferred_family.isEmpty()) {
    QFont font(preferred_family);
    font.setPointSize(point_size);
    return font;
  }

  auto font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
  font.setPointSize(point_size);
  return font;
}

}  // namespace patchy::test
