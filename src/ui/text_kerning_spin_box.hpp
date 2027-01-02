#pragma once

#include <QSpinBox>

#include <optional>

namespace patchy::ui {

// What the Character panel's Kerning field shows (docs/text-tool-panels.md, "Kerning").
struct TextKerningReading {
  enum class Kind {
    None,     // no gap at the caret, or no text: the field is empty and off
    Metrics,  // the font's own kerning
    Optical,  // kept for the file, drawn as Metrics
    Manual,
  };
  Kind kind{Kind::None};
  // Manual: the gap, 1/1000 em. Metrics at one gap: what the font makes of it, which the field shows
  // behind the word. Metrics otherwise and Optical: where a step starts.
  int number{0};
  // `number` is one gap's own, not one of many.
  bool one_gap{false};

  friend bool operator==(const TextKerningReading&, const TextKerningReading&) = default;
};

// A number field that also says "Metrics", "Metrics (-111)" or "Optical". Only numbers are typed in
// it. A word is not a number, so the number behind "Metrics (-111)" typed in is a new setting,
// although value() stays the same: take_typed_number tells.
class TextKerningSpinBox final : public QSpinBox {
  Q_OBJECT

public:
  explicit TextKerningSpinBox(QWidget* parent = nullptr);

  // Replaces what is being typed; never emits valueChanged.
  void show_reading(const TextKerningReading& reading);
  [[nodiscard]] const TextKerningReading& reading() const noexcept { return reading_; }

  // Whether a number was typed since the last reading, step or call. An emptied field, a word put
  // back and a field only visited are not one.
  [[nodiscard]] bool take_typed_number();

  // With room for a word and the font's number.
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

protected:
  QValidator::State validate(QString& input, int& position) const override;
  int valueFromText(const QString& text) const override;
  QString textFromValue(int value) const override;
  bool eventFilter(QObject* watched, QEvent* event) override;

private:
  [[nodiscard]] static QString metrics_text(const QString& number);
  // The field's text for the reading when that is a word, else empty.
  [[nodiscard]] QString word() const;
  // The number in `text`, in which a number can be typed beside what is left of the word; nullopt when
  // there are other letters in it.
  [[nodiscard]] std::optional<QString> bare_number(const QString& text) const;
  [[nodiscard]] QSize with_room_for_words(QSize hint) const;

  TextKerningReading reading_;
  bool number_typed_{false};
};

}  // namespace patchy::ui
