#include "ui/text_kerning_spin_box.hpp"

#include <QEvent>
#include <QLineEdit>
#include <QSignalBlocker>

#include <algorithm>
#include <utility>

namespace patchy::ui {

TextKerningSpinBox::TextKerningSpinBox(QWidget* parent) : QSpinBox(parent) {
  setRange(-1000, 10000);  // as Alt+Left and Alt+Right
  lineEdit()->installEventFilter(this);
  connect(lineEdit(), &QLineEdit::textEdited, this, [this](const QString& text) {
    // Letters taken off the word leave its number as it was.
    const auto number = bare_number(text).value_or(QString());
    auto input = number;
    int position = 0;
    number_typed_ = QSpinBox::validate(input, position) == QValidator::Acceptable &&
                    (number == text || number != QSpinBox::textFromValue(reading_.number));
  });
  connect(this, &QSpinBox::valueChanged, this, [this] { number_typed_ = false; });  // reported
  show_reading({});
}

void TextKerningSpinBox::show_reading(const TextKerningReading& reading) {
  reading_ = reading;
  reading_.number = std::clamp(reading.number, minimum(), maximum());
  number_typed_ = false;
  const QSignalBlocker blocker(this);
  setValue(reading_.number);  // writes the text again also for the value it has
}

bool TextKerningSpinBox::take_typed_number() { return std::exchange(number_typed_, false); }

QSize TextKerningSpinBox::sizeHint() const { return with_room_for_words(QSpinBox::sizeHint()); }

QSize TextKerningSpinBox::minimumSizeHint() const { return with_room_for_words(QSpinBox::minimumSizeHint()); }

QSize TextKerningSpinBox::with_room_for_words(QSize hint) const {
  const auto width = [this](const QString& text) { return fontMetrics().horizontalAdvance(text); };
  const auto words = std::max(width(metrics_text(QSpinBox::textFromValue(-888))), width(tr("Optical")));
  const auto numbers = std::max(width(QSpinBox::textFromValue(minimum())), width(QSpinBox::textFromValue(maximum())));
  return hint + QSize(std::max(0, words - numbers), 0);
}

QString TextKerningSpinBox::metrics_text(const QString& number) {
  //: Character panel, Kerning field: the kerning built into the font. %1 is its number for the two
  //: letters at the caret, as in "Metrics (-111)".
  const auto text = tr("Metrics (%1)");
  // In right-to-left text a minus sign would stand behind its number.
  return text.startsWith(QChar(0x2067)) ? text.arg(QChar(0x2066) + number + QChar(0x2069)) : text.arg(number);
}

QString TextKerningSpinBox::word() const {
  switch (reading_.kind) {
    case TextKerningReading::Kind::Metrics:
      if (reading_.one_gap) {
        return metrics_text(QSpinBox::textFromValue(reading_.number));
      }
      //: Character panel, Kerning field and its button: the kerning built into the font.
      return tr("Metrics");
    case TextKerningReading::Kind::Optical:
      //: Character panel, Kerning field: kerning by the letters' shapes.
      return tr("Optical");
    case TextKerningReading::Kind::None:
    case TextKerningReading::Kind::Manual:
      break;
  }
  return {};
}

std::optional<QString> TextKerningSpinBox::bare_number(const QString& text) const {
  auto letters = word();
  letters.remove(QSpinBox::textFromValue(reading_.number));
  QString number;
  qsizetype next = 0;  // the first letter of the word that may still follow
  for (const auto character : text) {
    if (!letters.contains(character)) {
      number += character;
    } else if (const auto found = letters.indexOf(character, next); found >= 0) {
      next = found + 1;
    } else {
      return std::nullopt;
    }
  }
  return number;
}

QValidator::State TextKerningSpinBox::validate(QString& input, int& position) const {
  if (word().isEmpty()) {
    return QSpinBox::validate(input, position);
  }
  if (input == word()) {
    return QValidator::Acceptable;
  }
  auto number = bare_number(input);
  auto end = number.has_value() ? static_cast<int>(number->size()) : 0;
  return number.has_value() ? QSpinBox::validate(*number, end) : QValidator::Invalid;
}

int TextKerningSpinBox::valueFromText(const QString& text) const {
  const auto number = bare_number(text);
  return !number.has_value() || text == word() ? reading_.number : QSpinBox::valueFromText(*number);
}

QString TextKerningSpinBox::textFromValue(int value) const {
  if (value != reading_.number || reading_.kind == TextKerningReading::Kind::Manual) {
    return QSpinBox::textFromValue(value);
  }
  return word();
}

bool TextKerningSpinBox::eventFilter(QObject* watched, QEvent* event) {
  // A click into a word takes all of it, so the number typed next replaces it.
  if (watched == lineEdit() && event->type() == QEvent::MouseButtonRelease && !number_typed_ &&
      !lineEdit()->hasSelectedText() && !word().isEmpty() && lineEdit()->text() == word()) {
    lineEdit()->selectAll();
  }
  return QSpinBox::eventFilter(watched, event);
}

}  // namespace patchy::ui
