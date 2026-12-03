#include "ui/gmic_display_text.hpp"

#include "ui/localization.hpp"

#include <QCoreApplication>
#include <QPointer>
#include <QRegularExpression>
#include <QTranslator>

#include <array>

namespace patchy::ui {

namespace {

// Both mirror scripts/dev/gmic/gmic_translations.py.
constexpr const char* kSharedContext = "gmic";
constexpr const char* kFolderContext = "gmic-folder";
constexpr std::string_view kFilterContextPrefix = "gmic:";

[[nodiscard]] QString from_utf8(const std::string& text) {
  return QString::fromUtf8(text.c_str(), static_cast<qsizetype>(text.size()));
}

// The language's catalog, loaded on first use after each language change. It is not
// installed in the application: only these lookups read it.
[[nodiscard]] QTranslator* catalog() {
  static QPointer<QTranslator> translator;
  static QString loaded_language;
  static bool loaded = false;
  const QString language = LocalizationManager::instance().current_language();
  if (language == LocalizationManager::source_language()) {
    return nullptr;
  }
  if (translator.isNull()) {
    translator = new QTranslator(QCoreApplication::instance());
    loaded_language.clear();
  }
  if (loaded_language != language) {
    loaded_language = language;
    const QString path = find_translation_file(QStringLiteral("gmic_%1.qm").arg(language));
    loaded = !path.isEmpty() && translator->load(path);
  }
  return loaded ? translator.data() : nullptr;
}

// Empty when the catalog has no translation.
[[nodiscard]] QString lookup(std::string_view filter_id, const std::string& english) {
  auto* translator = catalog();
  if (translator == nullptr) {
    return {};
  }
  if (!filter_id.empty()) {
    std::string context(kFilterContextPrefix);
    context += filter_id;
    if (QString own = translator->translate(context.c_str(), english.c_str()); !own.isEmpty()) {
      return own;
    }
  }
  return translator->translate(kSharedContext, english.c_str());
}

struct CreditTemplate {
  QRegularExpression pattern;
  std::string key;
};

// "<small>Author: <i>NAME</i>.      Latest Update: <i>DATE</i>.</small>" and its two- and
// three-name forms. The run before "Latest Update" may hold no-break spaces.
[[nodiscard]] const std::array<CreditTemplate, 3>& credit_templates() {
  static const QString name = QStringLiteral("<i>([^<]*)</i>");
  static const QString update = QStringLiteral("\\.?[\\s\\x{00a0}]+Latest Update\\s?: <i>([^<]*)</i>\\.</small>$");
  static const std::array<CreditTemplate, 3> templates{{
      {QRegularExpression(QStringLiteral("^<small>Authors?: ") + name + update),
       "<small>Author: <i>%1</i>. Latest Update: <i>%2</i>.</small>"},
      {QRegularExpression(QStringLiteral("^<small>Authors?: ") + name + QStringLiteral(" and +") + name + update),
       "<small>Authors: <i>%1</i> and <i>%2</i>. Latest Update: <i>%3</i>.</small>"},
      {QRegularExpression(QStringLiteral("^<small>Authors?: ") + name + QStringLiteral(", ") + name +
                              QStringLiteral(" and +") + name + update),
       "<small>Authors: <i>%1</i>, <i>%2</i> and <i>%3</i>. Latest Update: <i>%4</i>.</small>"},
  }};
  return templates;
}

// The credit template `note` matches and its captured names and date, if any.
[[nodiscard]] const CreditTemplate* match_credit(const QString& note, QStringList& captured) {
  for (const auto& credit : credit_templates()) {
    const auto match = credit.pattern.match(note);
    if (match.hasMatch()) {
      captured = match.capturedTexts().mid(1);
      return &credit;
    }
  }
  return nullptr;
}

[[nodiscard]] QString fill(QString text, const QStringList& arguments) {
  // One pass, so a name holding "%2" is never substituted again.
  QString out;
  out.reserve(text.size());
  for (qsizetype index = 0; index < text.size(); ++index) {
    if (text[index] == QLatin1Char('%') && index + 1 < text.size() && text[index + 1].isDigit()) {
      const int argument = text[index + 1].digitValue() - 1;
      if (argument >= 0 && argument < arguments.size()) {
        out += arguments[argument];
        ++index;
        continue;
      }
    }
    out += text[index];
  }
  return out;
}

}  // namespace

bool gmic_text_needs_translation(const QString& text) {
  static const QRegularExpression tag(QStringLiteral("<[^>]*>"));
  static const QStringList units = {QStringLiteral("px"),  QStringLiteral("pt"),  QStringLiteral("dB"),
                                    QStringLiteral("Hz"),  QStringLiteral("kHz"), QStringLiteral("ms"),
                                    QStringLiteral("deg"), QStringLiteral("fps"), QStringLiteral("bpp"),
                                    QStringLiteral("dpi"), QStringLiteral("ppi"), QStringLiteral("mm"),
                                    QStringLiteral("cm"),  QStringLiteral("Mb"),  QStringLiteral("MB"),
                                    QStringLiteral("Kb"),  QStringLiteral("KB"),  QStringLiteral("kb")};
  QString plain = text;
  plain.replace(tag, QStringLiteral(" "));
  for (const auto* entity : {"&amp;", "&lt;", "&gt;", "&quot;", "&nbsp;"}) {
    plain.replace(QLatin1String(entity), QStringLiteral(" "));
  }
  QString run;
  const auto word_ends = [&] {
    const bool word = run.size() >= 2 && !units.contains(run);
    run.clear();
    return word;
  };
  for (const char32_t code_point : plain.toUcs4()) {
    if (QChar::isLetter(code_point)) {
      run += QString::fromUcs4(&code_point, 1);
    } else if (word_ends()) {
      return true;
    }
  }
  return word_ends();
}

QString gmic_display_text(std::string_view filter_id, const std::string& english) {
  const QString text = from_utf8(english);
  if (!gmic_text_needs_translation(text)) {
    return text;
  }
  const QString translated = lookup(filter_id, english);
  return translated.isEmpty() ? text : isolate_rtl_text(translated);
}

QString gmic_display_folder(const std::string& english) {
  const QString text = from_utf8(english);
  auto* translator = catalog();
  if (translator == nullptr || !gmic_text_needs_translation(text)) {
    return text;
  }
  const QString translated = translator->translate(kFolderContext, english.c_str());
  return translated.isEmpty() ? text : isolate_rtl_text(translated);
}

bool gmic_folder_is_translated(const std::string& english) {
  auto* translator = catalog();
  return translator != nullptr && !translator->translate(kFolderContext, english.c_str()).isEmpty();
}

QString gmic_display_note(std::string_view filter_id, const std::string& english) {
  const QString text = from_utf8(english);
  if (!gmic_text_needs_translation(text)) {
    return text;
  }
  QStringList captured;
  if (const auto* credit = match_credit(text, captured); credit != nullptr) {
    const QString translated = lookup(filter_id, credit->key);
    return translated.isEmpty() ? text : fill(translated, captured);
  }
  const QString translated = lookup(filter_id, english);
  return translated.isEmpty() ? text : isolate_rtl_text(translated);
}

bool gmic_display_text_is_translated(std::string_view filter_id, const std::string& english, bool note) {
  QStringList captured;
  const auto* credit = note ? match_credit(from_utf8(english), captured) : nullptr;
  return !lookup(filter_id, credit != nullptr ? credit->key : english).isEmpty();
}

}  // namespace patchy::ui
