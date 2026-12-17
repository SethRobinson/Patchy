#include "ui/ui_font.hpp"

#include <QChar>
#include <QFileInfo>
#include <QFontDatabase>

namespace patchy::ui {

std::vector<UiFontCandidate> windows_ui_font_candidates() {
  return {
      {QStringLiteral("Arial"),
       {QStringLiteral("C:/Windows/Fonts/arial.ttf"), QStringLiteral("C:/Windows/Fonts/arialbd.ttf"),
        QStringLiteral("C:/Windows/Fonts/ariali.ttf"), QStringLiteral("C:/Windows/Fonts/arialbi.ttf")}},
      {QStringLiteral("Segoe UI"),
       {QStringLiteral("C:/Windows/Fonts/segoeui.ttf"), QStringLiteral("C:/Windows/Fonts/segoeuib.ttf"),
        QStringLiteral("C:/Windows/Fonts/segoeuii.ttf"), QStringLiteral("C:/Windows/Fonts/segoeuiz.ttf")}},
      {QStringLiteral("Calibri"),
       {QStringLiteral("C:/Windows/Fonts/calibri.ttf"), QStringLiteral("C:/Windows/Fonts/calibrib.ttf"),
        QStringLiteral("C:/Windows/Fonts/calibrii.ttf"), QStringLiteral("C:/Windows/Fonts/calibriz.ttf")}},
  };
}

QString installed_ui_font_family(const QStringList& installed_families) {
  for (const auto& candidate : windows_ui_font_candidates()) {
    if (installed_families.contains(candidate.family, Qt::CaseInsensitive)) {
      return candidate.family;
    }
  }
  return {};
}

QStringList windows_ui_font_families(const QString& latin_family, const QString& language_code,
                                     const QStringList& installed_families) {
  QStringList candidates;
  if (language_code.startsWith(QStringLiteral("zh_TW")) || language_code.startsWith(QStringLiteral("zh_Hant"))) {
    candidates = {QStringLiteral("Microsoft JhengHei UI"), QStringLiteral("Microsoft JhengHei")};
  } else if (language_code.startsWith(QStringLiteral("zh"))) {
    candidates = {QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Microsoft YaHei")};
  } else if (language_code.startsWith(QStringLiteral("ja"))) {
    candidates = {QStringLiteral("Yu Gothic UI"), QStringLiteral("Meiryo UI")};
  } else if (language_code.startsWith(QStringLiteral("ko"))) {
    candidates = {QStringLiteral("Malgun Gothic")};
  }
  if (language_code.startsWith(QStringLiteral("ar"))) {
    // Arabic leads the list: the Latin family has Arabic glyphs of its own, so a family
    // behind it would never be asked.
    for (const auto& arabic : {QStringLiteral("Segoe UI"), QStringLiteral("Tahoma")}) {
      if (installed_families.contains(arabic, Qt::CaseInsensitive)) {
        QStringList families{arabic};
        if (latin_family.compare(arabic, Qt::CaseInsensitive) != 0) {
          families.push_back(latin_family);
        }
        return families;
      }
    }
    return {latin_family};
  }
  QStringList families{latin_family};
  for (const auto& candidate : candidates) {
    if (installed_families.contains(candidate, Qt::CaseInsensitive)) {
      families.push_back(candidate);
      break;
    }
  }
  return families;
}

QString windows_latin_ui_family(const QStringList& current_families, const QStringList& installed_families) {
  if (auto installed = installed_ui_font_family(installed_families); !installed.isEmpty()) {
    return installed;
  }
  return current_families.isEmpty() ? QString() : current_families.front();
}

QStringList wasm_cjk_fallback_families(const QString& language_code) {
  static const QString jp = QStringLiteral("Noto Sans JP");
  static const QString sc = QStringLiteral("Noto Sans SC");
  static const QString tc = QStringLiteral("Noto Sans TC");
  static const QString ko = QStringLiteral("NanumGothic");
  if (language_code.startsWith(QStringLiteral("ko"))) {
    return {ko, jp, sc, tc};
  }
  if (language_code.startsWith(QStringLiteral("zh_TW")) || language_code.startsWith(QStringLiteral("zh_Hant"))) {
    return {tc, sc, jp, ko};
  }
  if (language_code.startsWith(QStringLiteral("zh"))) {
    return {sc, tc, jp, ko};
  }
  // Japanese and all other languages: Japanese shapes first, then the Chinese
  // families, then Korean, so pasted or imported text resolves instead of tofu.
  return {jp, sc, tc, ko};
}

QStringList wasm_script_fallback_families(const QString& language_code) {
  if (language_code.startsWith(QStringLiteral("he"))) {
    return {QStringLiteral("Liberation Sans")};
  }
  if (language_code.startsWith(QStringLiteral("ar"))) {
    return {QStringLiteral("Noto Naskh Arabic")};
  }
  return {};
}

QStringList wasm_missing_font_fallback_families(const QString& text, const QString& language_code) {
  bool cjk = false;
  bool hangul = false;
  bool hebrew = false;
  bool arabic = false;
  for (const auto code : text.toUcs4()) {
    switch (QChar::script(code)) {
      case QChar::Script_Han:
      case QChar::Script_Hiragana:
      case QChar::Script_Katakana:
      case QChar::Script_Bopomofo:
        cjk = true;
        break;
      case QChar::Script_Hangul:
        hangul = true;
        break;
      case QChar::Script_Hebrew:
        hebrew = true;
        break;
      case QChar::Script_Arabic:
        arabic = true;
        break;
      default:
        break;
    }
  }
  QStringList families;
  const auto add = [&families](const QStringList& more) {
    for (const auto& family : more) {
      if (!families.contains(family)) {
        families.push_back(family);
      }
    }
  };
  if (cjk) {
    add(wasm_cjk_fallback_families(language_code));
  } else if (hangul) {
    add(wasm_cjk_fallback_families(QStringLiteral("ko")));
  }
  const auto hebrew_families = wasm_script_fallback_families(QStringLiteral("he"));
  const auto arabic_families = wasm_script_fallback_families(QStringLiteral("ar"));
  if (hebrew) {
    add(hebrew_families);
  }
  if (arabic) {
    add(arabic_families);
  }
  add({QStringLiteral("Noto Sans")});
  add(hebrew_families);
  add(arabic_families);
  add(wasm_cjk_fallback_families(language_code));
  return families;
}

QStringList register_hebrew_fallback_fonts_if_needed(const QStringList& font_files) {
  if (!QFontDatabase::families(QFontDatabase::Hebrew).isEmpty()) {
    return {};
  }
  QStringList families;
  for (const auto& file : font_files) {
    if (!QFileInfo::exists(file)) {
      continue;
    }
    const auto font_id = QFontDatabase::addApplicationFont(file);
    for (const auto& family : QFontDatabase::applicationFontFamilies(font_id)) {
      if (!families.contains(family)) {
        families.push_back(family);
      }
    }
  }
  return families;
}

QStringList ui_font_files_to_register(const QStringList& installed_families) {
  if (!installed_ui_font_family(installed_families).isEmpty()) {
    return {};  // the family is installed: registering its file would break PDF embedding
  }
  return windows_ui_font_candidates().front().files;
}

}  // namespace patchy::ui
