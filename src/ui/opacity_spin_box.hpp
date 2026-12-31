#pragma once

#include "ui/opacity_value.hpp"

#include <QSpinBox>
#include <QString>

#include <optional>

namespace patchy::ui {

// "#FE" for an exact alpha, "50%" for a percentage: what an Opacity field shows.
[[nodiscard]] QString opacity_text(OpacityValue value);
// "Alpha: 254 (#FE)", what the Info panel and a pick's status message say of a pixel. The hex is
// what the Opacity fields take.
[[nodiscard]] QString alpha_readout_text(int alpha);

// The Opacity fields of the painting tools, the shape tools' Pixels mode and the Layers panel
// (GitHub issue 891). A percentage field, 0 to 100, that also takes an exact alpha in hex: "#"
// and one or two hex digits. An alpha a whole percentage gives shows as that percentage; any
// other stays hex, without the percent sign.
//
// value() is the percentage, rounded for an exact alpha: read opacity(), set with set_opacity()
// and listen to opacity_changed. A plain setValue() still works for a percentage, except that
// the one an exact alpha rounds to (100 while the field holds #FE) changes nothing, because
// QSpinBox reports no change; the shared field code (popup slider, scrubbing, Esc) therefore
// goes through this class.
class OpacitySpinBox : public QSpinBox {
  Q_OBJECT

public:
  explicit OpacitySpinBox(QWidget* parent = nullptr);

  [[nodiscard]] OpacityValue opacity() const noexcept;
  // The value the field already holds changes nothing, so text being typed stays as it is.
  void set_opacity(OpacityValue value);
  // set_opacity that also replaces unfinished text ("#"), for Esc.
  void restore_opacity(OpacityValue value);

  void stepBy(int steps) override;

signals:
  // After every change, and on Enter (as valueChanged): once, with the final value.
  void opacity_changed(patchy::ui::OpacityValue value);

protected:
  QValidator::State validate(QString& input, int& pos) const override;
  int valueFromText(const QString& text) const override;
  QString textFromValue(int value) const override;
  StepEnabled stepEnabled() const override;

private:
  struct Entry {
    QValidator::State state{QValidator::Invalid};
    std::optional<OpacityValue> value;
  };
  [[nodiscard]] QString bare_text(QString text) const;
  [[nodiscard]] Entry read_entry(const QString& text) const;
  void take_percent(int percent);
  void take_typed_text(const QString& text);
  void show_current_text();

  OpacityValue current_;
  // What valueFromText last read, for the valueChanged that follows it (QSpinBox passes on
  // only the percentage).
  mutable std::optional<OpacityValue> read_;
  bool applying_{false};
};

}  // namespace patchy::ui
