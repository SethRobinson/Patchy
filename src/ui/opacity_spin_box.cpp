#include "ui/opacity_spin_box.hpp"

#include "ui/localization.hpp"
#include "ui/measurement_units.hpp"

#include <QLineEdit>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QStringView>

#include <algorithm>
#include <utility>

namespace patchy::ui {

namespace {

constexpr QLatin1Char kHexMark('#');

bool is_hex_digit(QChar character) {
  const auto code = character.unicode();
  return (code >= u'0' && code <= u'9') || (code >= u'a' && code <= u'f') || (code >= u'A' && code <= u'F');
}

QString alpha_hex(int alpha) {
  return kHexMark + QStringLiteral("%1").arg(alpha, 2, 16, QLatin1Char('0')).toUpper();
}

}  // namespace

QString opacity_text(OpacityValue value) {
  return value.is_exact() ? alpha_hex(value.alpha()) : QString::number(value.percent()) + percent_suffix();
}

QString alpha_readout_text(int alpha) {
  return OpacitySpinBox::tr("Alpha: %1 (%2)").arg(alpha).arg(alpha_hex(alpha));
}

OpacitySpinBox::OpacitySpinBox(QWidget* parent) : QSpinBox(parent) {
  setRange(0, 100);
  setValue(current_.percent());
  setSuffix(percent_suffix());
  connect(this, &QSpinBox::valueChanged, this, [this](int percent) {
    if (!applying_) {
      take_percent(percent);
    }
  });
  // Runs after the spin box's own handler, which connected first: what is left is a change
  // between two values with one percentage (100% and #FE), which valueChanged does not report.
  connect(lineEdit(), &QLineEdit::textChanged, this, [this](const QString& text) { take_typed_text(text); });
  connect(this, &QAbstractSpinBox::editingFinished, this, [this] { show_current_text(); });
}

OpacityValue OpacitySpinBox::opacity() const noexcept {
  // A setValue() with the signals blocked goes past current_.
  return current_.percent() == value() ? current_ : OpacityValue::from_percent(value());
}

void OpacitySpinBox::set_opacity(OpacityValue value) {
  if (value == opacity()) {
    return;
  }
  current_ = value;
  read_.reset();
  {
    const QScopedValueRollback applying(applying_, true);
    setValue(value.percent());
  }
  show_current_text();
  emit opacity_changed(value);
}

void OpacitySpinBox::restore_opacity(OpacityValue value) {
  set_opacity(value);
  show_current_text();
}

void OpacitySpinBox::stepBy(int steps) {
  if (const auto shown = opacity(); shown.is_exact()) {
    set_opacity(shown.stepped(steps));
    selectAll();
    return;
  }
  QSpinBox::stepBy(steps);
  read_.reset();
  show_current_text();
}

QAbstractSpinBox::StepEnabled OpacitySpinBox::stepEnabled() const {
  // #FE rounds to the maximum and #01 to the minimum, but both have a percentage either side.
  return opacity().is_exact() && !isReadOnly() ? StepUpEnabled | StepDownEnabled : QSpinBox::stepEnabled();
}

// `text` without the field's label, the percent sign (typed, or left over from the percentage
// the hex replaced) and the invisible marks a right-to-left label carries.
QString OpacitySpinBox::bare_text(QString text) const {
  text = without_direction_isolates(std::move(text));
  if (const auto label = without_direction_isolates(prefix()); !label.isEmpty() && text.startsWith(label)) {
    text.remove(0, label.size());
  }
  if (const auto sign = percent_suffix(); text.endsWith(sign)) {
    text.chop(sign.size());
  }
  return text.trimmed();
}

OpacitySpinBox::Entry OpacitySpinBox::read_entry(const QString& text) const {
  auto bare = bare_text(text);
  if (bare.startsWith(kHexMark)) {
    const auto digits = QStringView(bare).mid(1);
    if (digits.isEmpty()) {
      return {QValidator::Intermediate, std::nullopt};
    }
    if (digits.size() > 2 || !std::all_of(digits.begin(), digits.end(), is_hex_digit)) {
      return {QValidator::Invalid, std::nullopt};
    }
    return {QValidator::Acceptable, OpacityValue::from_alpha(digits.toInt(nullptr, 16))};
  }
  int position = 0;
  const auto state = QSpinBox::validate(bare, position);
  if (state != QValidator::Acceptable) {
    return {state, std::nullopt};
  }
  return {state, OpacityValue::from_percent(QSpinBox::valueFromText(bare))};
}

QValidator::State OpacitySpinBox::validate(QString& input, int& pos) const {
  const auto state = read_entry(input).state;
  // The percent sign goes as soon as the "#" is typed. The spin box's validator adds the suffix
  // before each call, so a percentage typed instead has it again.
  if (const auto sign = percent_suffix();
      state != QValidator::Invalid && input.endsWith(sign) && bare_text(input).startsWith(kHexMark)) {
    input.chop(sign.size());
    pos = std::min(pos, static_cast<int>(input.size()));
  }
  return state;
}

int OpacitySpinBox::valueFromText(const QString& text) const {
  read_ = read_entry(text).value;
  return read_.has_value() ? read_->percent() : QSpinBox::valueFromText(text);
}

QString OpacitySpinBox::textFromValue(int value) const {
  return current_.is_exact() && current_.percent() == value ? opacity_text(current_) : QSpinBox::textFromValue(value);
}

// valueChanged: typed text, a plain setValue(), or Enter, which reports the value again.
void OpacitySpinBox::take_percent(int percent) {
  const bool typed = read_.has_value() && read_->percent() == percent;
  if (typed) {
    current_ = *read_;
  } else if (percent != current_.percent()) {
    current_ = OpacityValue::from_percent(percent);
  }
  read_.reset();
  if (!typed) {
    show_current_text();
  }
  emit opacity_changed(current_);
}

void OpacitySpinBox::take_typed_text(const QString& text) {
  const auto typed = read_entry(text).value;
  read_.reset();
  if (!typed.has_value() || *typed == opacity()) {
    return;
  }
  current_ = *typed;
  emit opacity_changed(current_);
}

// The sign belongs to a percentage only. Never called while text is being typed.
void OpacitySpinBox::show_current_text() {
  const auto shown = opacity();
  if (const auto sign = shown.is_exact() ? QString() : percent_suffix(); suffix() != sign) {
    setSuffix(sign);
  }
  if (lineEdit()->text() != prefix() + textFromValue(value()) + suffix()) {
    const QSignalBlocker blocker(this);
    setValue(value());  // writes the text again
  }
}

}  // namespace patchy::ui
