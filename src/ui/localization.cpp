#include "ui/localization.hpp"

#include "ui/app_settings.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QTranslator>

namespace patchy::ui {

namespace {

constexpr auto kLanguageSettingsKey = "preferences/language";

QStringList translation_directories() {
  QStringList directories;
  const auto add_directory = [&directories](QString path) {
    if (path.isEmpty()) {
      return;
    }
    path = QDir::cleanPath(path);
    if (!directories.contains(path)) {
      directories.push_back(path);
    }
  };

  const auto app_dir = QCoreApplication::applicationDirPath();
  add_directory(QDir(app_dir).filePath(QStringLiteral("translations")));
  // Inside a macOS .app bundle the executable lives in Contents/MacOS; the bundled
  // translations are staged in Contents/Resources/translations.
  add_directory(QDir(app_dir).filePath(QStringLiteral("../Resources/translations")));
  // Linux installed layout (Flatpak / prefix installs): <prefix>/share/patchy.
  add_directory(QDir(app_dir).filePath(QStringLiteral("../share/patchy/translations")));
  add_directory(app_dir);
  add_directory(QDir::current().filePath(QStringLiteral("translations")));
  return directories;
}

QString find_in_directories(const QString& file_name, const QStringList& directories) {
  for (const auto& directory : directories) {
    const auto path = QDir(directory).filePath(file_name);
    if (QFileInfo::exists(path)) {
      return path;
    }
  }
  return {};
}

QString patchy_catalog_file(const QString& code) {
  return QStringLiteral("patchy_%1.qm").arg(code);
}

QString qtbase_catalog_file(const QString& code) {
  return QStringLiteral("qtbase_%1.qm").arg(code);
}

constexpr QChar kRightToLeftIsolate(0x2067);
constexpr QChar kPopDirectionalIsolate(0x2069);

bool has_rtl_letter(QStringView text) {
  for (const auto ch : text) {
    const auto direction = ch.direction();
    if (direction == QChar::DirR || direction == QChar::DirAL) {
      return true;
    }
  }
  return false;
}

// A direction mark, embedding, override or isolate (U+200E/F, U+061C, U+202A..E, U+2066..9).
bool has_direction_control(QStringView text) {
  for (const auto ch : text) {
    const auto code = ch.unicode();
    if (code == 0x200E || code == 0x200F || code == 0x061C || (code >= 0x202A && code <= 0x202E) ||
        (code >= 0x2066 && code <= 0x2069)) {
      return true;
    }
  }
  return false;
}

// "<b>", "</a>", "<br>": a tag opens with a letter, a slash or an exclamation mark.
bool has_markup(QStringView text) {
  for (qsizetype index = 0; index + 1 < text.size(); ++index) {
    if (text[index] == QLatin1Char('<')) {
      const auto next = text[index + 1];
      if (next.isLetter() || next == QLatin1Char('/') || next == QLatin1Char('!')) {
        return true;
      }
    }
  }
  return false;
}

// Where the trailing " (*.png *.jpg)" of a file-dialog filter starts, or the text's size.
// Qt and the native dialogs read that pattern and need its closing parenthesis last.
qsizetype file_pattern_start(QStringView text) {
  if (!text.endsWith(QLatin1Char(')'))) {
    return text.size();
  }
  const auto open = text.lastIndexOf(QLatin1Char('('));
  if (open < 0 || !text.mid(open).contains(QLatin1Char('*'))) {
    return text.size();
  }
  auto start = open;
  while (start > 0 && text[start - 1].isSpace()) {
    --start;
  }
  return start;
}

QString isolate_piece(QStringView piece) {
  if (!has_rtl_letter(piece)) {
    return piece.toString();
  }
  qsizetype begin = 0;
  qsizetype end = piece.size();
  while (begin < end && piece[begin].isSpace()) {
    ++begin;
  }
  while (end > begin && piece[end - 1].isSpace()) {
    --end;
  }
  const auto core = piece.mid(begin, end - begin);
  const auto name_end = file_pattern_start(core);
  const auto name = core.left(name_end);
  if (!has_rtl_letter(name) ||
      (name.startsWith(kRightToLeftIsolate) && name.endsWith(kPopDirectionalIsolate))) {
    return piece.toString();
  }
  QString result;
  result.reserve(piece.size() + 2);
  result += piece.left(begin);
  result += kRightToLeftIsolate;
  result += name;
  result += kPopDirectionalIsolate;
  result += core.mid(name_end);
  result += piece.mid(end);
  return result;
}

// One translator for Patchy's own catalog: every string it returns is isolated.
class IsolatingTranslator final : public QTranslator {
public:
  using QTranslator::QTranslator;

  [[nodiscard]] QString translate(const char* context, const char* source_text, const char* disambiguation,
                                  int n) const override {
    return isolate_rtl_text(QTranslator::translate(context, source_text, disambiguation, n));
  }
};

// Qt's own catalog (qtbase_<code>.qm), isolated the same way: its Hebrew and Arabic strings
// were written for a mirrored window and misorder in a left-to-right one like any other.
// Key names (the QShortcut context) are the exception. QKeySequence joins them into shortcut
// text ("Ctrl+Space") that is shown beside a command, compared and parsed, so they are never
// isolated; and a key name Qt's catalog wrote in Hebrew or Arabic letters, or with a
// direction mark, is dropped, so the English name shows. Qt's catalogs translate only some
// keys (Space and the arrows, not Ctrl, Shift or Enter), Patchy's own text keeps every key
// name Latin, and Qt's Hebrew "+" carries an embedding mark that breaks its own parser.
class QtCatalogTranslator final : public QTranslator {
public:
  using QTranslator::QTranslator;

  [[nodiscard]] QString translate(const char* context, const char* source_text, const char* disambiguation,
                                  int n) const override {
    auto text = QTranslator::translate(context, source_text, disambiguation, n);
    if (context != nullptr && qstrcmp(context, "QShortcut") == 0) {
      return has_rtl_letter(text) || has_direction_control(text) ? QString() : text;
    }
    return isolate_rtl_text(text);
  }
};

// Qt's standard button and edit-menu texts, extracted into Patchy's own catalog so that they
// follow the catalog's wording (a Hebrew action noun where Qt's catalog has a masculine
// imperative, Arabic without full vowel marks, "Discard" as what it does in the one prompt
// that uses it). Qt looks these up by exactly these contexts and sources, and Patchy's
// translator is asked before Qt's (load_translators), so a translation here wins and one
// left equal to Qt's changes nothing. Never reword a source: it must match Qt's own.
[[maybe_unused]] constexpr const char* kQtTextsInPatchysCatalog[] = {
    QT_TRANSLATE_NOOP("QPlatformTheme", "OK"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Save"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Save All"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Open"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "&Yes"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Yes to &All"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "&No"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "N&o to All"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Abort"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Retry"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Ignore"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Close"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Cancel"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Discard"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Help"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Apply"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Reset"),
    QT_TRANSLATE_NOOP("QPlatformTheme", "Restore Defaults"),
    QT_TRANSLATE_NOOP("QGnomeTheme", "&OK"),
    QT_TRANSLATE_NOOP("QGnomeTheme", "&Save"),
    QT_TRANSLATE_NOOP("QGnomeTheme", "&Cancel"),
    QT_TRANSLATE_NOOP("QGnomeTheme", "&Close"),
    QT_TRANSLATE_NOOP("QGnomeTheme", "Close without Saving"),
    QT_TRANSLATE_NOOP("QCocoaTheme", "Don't Save"),
    QT_TRANSLATE_NOOP("QMessageBox", "Show Details..."),
    QT_TRANSLATE_NOOP("QMessageBox", "Hide Details..."),
    QT_TRANSLATE_NOOP("QLineEdit", "&Undo"),
    QT_TRANSLATE_NOOP("QLineEdit", "&Redo"),
    QT_TRANSLATE_NOOP("QLineEdit", "Cu&t"),
    QT_TRANSLATE_NOOP("QLineEdit", "&Copy"),
    QT_TRANSLATE_NOOP("QLineEdit", "&Paste"),
    QT_TRANSLATE_NOOP("QLineEdit", "Delete"),
    QT_TRANSLATE_NOOP("QLineEdit", "Select All"),
    QT_TRANSLATE_NOOP("QWidgetTextControl", "&Undo"),
    QT_TRANSLATE_NOOP("QWidgetTextControl", "&Redo"),
    QT_TRANSLATE_NOOP("QWidgetTextControl", "Cu&t"),
    QT_TRANSLATE_NOOP("QWidgetTextControl", "&Copy"),
    QT_TRANSLATE_NOOP("QWidgetTextControl", "&Paste"),
    QT_TRANSLATE_NOOP("QWidgetTextControl", "Delete"),
    QT_TRANSLATE_NOOP("QWidgetTextControl", "Select All"),
    QT_TRANSLATE_NOOP("QWidgetTextControl", "Copy &Link Location"),
    QT_TRANSLATE_NOOP("QAbstractSpinBox", "&Select All"),
    QT_TRANSLATE_NOOP("QAbstractSpinBox", "&Step up"),
    QT_TRANSLATE_NOOP("QAbstractSpinBox", "Step &down"),
};

}  // namespace

QString isolate_rtl_text(const QString& text) {
  if (!has_rtl_letter(text) || has_markup(text)) {
    return text;
  }
  // An isolate ends at a paragraph break, so each line gets its own; so does each entry
  // of a ";;" list of file-dialog filters.
  QString result;
  result.reserve(text.size() + 8);
  qsizetype start = 0;
  const QStringView view(text);
  while (start <= view.size()) {
    auto line_end = view.indexOf(QLatin1Char('\n'), start);
    if (line_end < 0) {
      line_end = view.size();
    }
    const auto line = view.mid(start, line_end - start);
    qsizetype piece_start = 0;
    while (piece_start <= line.size()) {
      auto piece_end = line.indexOf(QLatin1String(";;"), piece_start);
      const bool more = piece_end >= 0;
      if (!more) {
        piece_end = line.size();
      }
      result += isolate_piece(line.mid(piece_start, piece_end - piece_start));
      if (!more) {
        break;
      }
      result += QLatin1String(";;");
      piece_start = piece_end + 2;
    }
    if (line_end >= view.size()) {
      break;
    }
    result += QLatin1Char('\n');
    start = line_end + 1;
  }
  return result;
}

QString without_direction_isolates(QString text) {
  text.remove(kRightToLeftIsolate);
  text.remove(kPopDirectionalIsolate);
  return text;
}

std::string plain_utf8(const QString& text) {
  return without_direction_isolates(text).toStdString();
}

QString translate_data_text(const char* english) {
  if (english == nullptr || *english == '\0') {
    return {};
  }
  return QCoreApplication::translate(kDataTranslationContext, english);
}

QString translate_data_text(const std::string& english) {
  return translate_data_text(english.c_str());
}

QString find_translation_file(const QString& file_name) {
  return find_in_directories(file_name, translation_directories());
}

LocalizationManager& LocalizationManager::instance() {
  static LocalizationManager manager;
  return manager;
}

QString LocalizationManager::source_language() {
  return QStringLiteral("en");
}

LocalizationManager::LocalizationManager()
    : languages_{{QStringLiteral("en"), QStringLiteral("English"), QStringLiteral("English")},
                 {QStringLiteral("ar"), QStringLiteral("Arabic"), QStringLiteral("العربية")},
                 {QStringLiteral("de"), QStringLiteral("German"), QStringLiteral("Deutsch")},
                 {QStringLiteral("es"), QStringLiteral("Spanish"), QStringLiteral("Español")},
                 {QStringLiteral("fr"), QStringLiteral("French"), QStringLiteral("Français")},
                 {QStringLiteral("he"), QStringLiteral("Hebrew"), QStringLiteral("עברית")},
                 {QStringLiteral("it"), QStringLiteral("Italian"), QStringLiteral("Italiano")},
                 {QStringLiteral("ja"), QStringLiteral("Japanese"), QStringLiteral("日本語")},
                 {QStringLiteral("ko"), QStringLiteral("Korean"), QStringLiteral("한국어")},
                 {QStringLiteral("pl"), QStringLiteral("Polish"), QStringLiteral("Polski")},
                 {QStringLiteral("pt_BR"), QStringLiteral("Portuguese (Brazil)"), QStringLiteral("Português (Brasil)")},
                 {QStringLiteral("ru"), QStringLiteral("Russian"), QStringLiteral("Русский")},
                 {QStringLiteral("uk"), QStringLiteral("Ukrainian"), QStringLiteral("Українська")},
                 {QStringLiteral("zh_CN"), QStringLiteral("Chinese (Simplified)"), QStringLiteral("简体中文")},
                 {QStringLiteral("zh_TW"), QStringLiteral("Chinese (Traditional)"), QStringLiteral("繁體中文")}},
      current_language_(source_language()),
      patchy_translator_(new IsolatingTranslator(qApp)),
      qtbase_translator_(new QtCatalogTranslator(qApp)) {
  keep_left_to_right_layout();
}

void LocalizationManager::keep_left_to_right_layout() {
  // Qt's Hebrew and Arabic catalogs translate QT_LAYOUT_DIRECTION to RTL, and Qt then
  // mirrors every layout. Patchy's window is not built for that (docs/localization.md,
  // "Right-to-left languages"): the text is translated, the layout stays as it is. An
  // explicit direction is one Qt leaves alone on a language change.
  QGuiApplication::setLayoutDirection(Qt::LeftToRight);
}

const std::vector<LanguageInfo>& LocalizationManager::languages() const noexcept {
  return languages_;
}

std::vector<LanguageInfo> LocalizationManager::available_languages() const {
  const auto directories = translation_directories();
  std::vector<LanguageInfo> available;
  for (const auto& language : languages_) {
    if (language.code == source_language() ||
        !find_in_directories(patchy_catalog_file(language.code), directories).isEmpty()) {
      available.push_back(language);
    }
  }
  return available;
}

const LanguageInfo* LocalizationManager::find_language(const QString& code) const noexcept {
  for (const auto& language : languages_) {
    if (language.code == code) {
      return &language;
    }
  }
  return nullptr;
}

QString LocalizationManager::current_language() const {
  return current_language_;
}

QString LocalizationManager::match_language(const QString& code) const {
  auto normalized = code.trimmed();
  normalized.replace(QLatin1Char('-'), QLatin1Char('_'));
  if (normalized.isEmpty()) {
    return {};
  }
  if (find_language(normalized) != nullptr) {
    return normalized;
  }
  // QLocale fills in the likely script and territory, so "zh" resolves to Simplified,
  // "zh_HK" to Traditional, and an unknown tag to the C locale.
  const QLocale locale(normalized);
  if (locale.language() == QLocale::C || locale.language() == QLocale::AnyLanguage) {
    return {};
  }
  if (locale.language() == QLocale::Chinese) {
    return locale.script() == QLocale::TraditionalHanScript ? QStringLiteral("zh_TW")
                                                             : QStringLiteral("zh_CN");
  }
  // Brazilian Portuguese is the shipped Portuguese variant. Match language-only
  // and other regional preferences too, just as fr_CA resolves to French.
  if (locale.language() == QLocale::Portuguese) {
    return QStringLiteral("pt_BR");
  }
  const auto language_code = QLocale::languageToCode(locale.language());
  for (const auto& language : languages_) {
    if (language.code == language_code) {
      return language.code;
    }
  }
  return {};
}

QString LocalizationManager::language_for_locale(const QLocale& locale) const {
  for (const auto& tag : locale.uiLanguages()) {
    if (const auto match = match_language(tag); !match.isEmpty()) {
      return match;
    }
  }
  if (const auto match = match_language(locale.name()); !match.isEmpty()) {
    return match;
  }
  return source_language();
}

void LocalizationManager::load_saved_language() {
  load_saved_language(QLocale::system());
}

void LocalizationManager::load_saved_language(const QLocale& system_locale) {
  auto settings = app_settings();
  const auto key = QString::fromLatin1(kLanguageSettingsKey);
  if (settings.contains(key)) {
    set_language(settings.value(key).toString(), false);
  } else {
    set_language(language_for_locale(system_locale), false);
  }
}

bool LocalizationManager::set_language(QString code, bool persist) {
  const auto matched = match_language(code);
  bool loaded = !matched.isEmpty();
  code = loaded ? matched : source_language();
  if (code == current_language_ && (code == source_language() || !patchy_translator_->isEmpty())) {
    if (persist) {
      persist_language(code);
    }
    return loaded;
  }

  remove_translators();
  if (code != source_language()) {
    loaded = load_translators(code);
    if (!loaded) {
      remove_translators();
      code = source_language();
    }
  }

  current_language_ = code;
  if (persist) {
    persist_language(code);
  }
  return loaded;
}

bool LocalizationManager::load_translators(const QString& code) {
  const auto directories = translation_directories();
  const auto patchy_path = find_in_directories(patchy_catalog_file(code), directories);
  if (patchy_path.isEmpty() || !patchy_translator_->load(patchy_path)) {
    return false;
  }

  // Qt's own dialogs and buttons. A missing qtbase catalog leaves them in English,
  // consistent with the per-string fallback everywhere else. Installed FIRST: Qt asks the
  // newest translator first, and Patchy's catalog must win for the standard texts it
  // carries itself (kQtTextsInPatchysCatalog).
  const auto qtbase_file = qtbase_catalog_file(code);
  const auto qtbase_path = find_in_directories(qtbase_file, directories);
  bool qtbase_loaded = !qtbase_path.isEmpty() && qtbase_translator_->load(qtbase_path);
  if (!qtbase_loaded) {
    qtbase_loaded = qtbase_translator_->load(qtbase_file, QLibraryInfo::path(QLibraryInfo::TranslationsPath));
  }
  if (qtbase_loaded && !qtbase_translator_->isEmpty()) {
    QCoreApplication::installTranslator(qtbase_translator_);
  }
  QCoreApplication::installTranslator(patchy_translator_);
  keep_left_to_right_layout();
  return true;
}

void LocalizationManager::remove_translators() {
  QCoreApplication::removeTranslator(qtbase_translator_);
  QCoreApplication::removeTranslator(patchy_translator_);
}

void LocalizationManager::persist_language(const QString& code) const {
  auto settings = app_settings();
  settings.setValue(QString::fromLatin1(kLanguageSettingsKey), code);
}

}  // namespace patchy::ui
