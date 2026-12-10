#pragma once

// Edit > Find and Replace Text... (GitHub issue 804; docs/text-find-replace.md): the window.
// It holds the fields and reports button presses; MainWindow finds, selects and replaces.

#include "ui/text_find_replace.hpp"

#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace patchy::ui {

class FindReplaceTextDialog final : public QDialog {
  Q_OBJECT

 public:
  explicit FindReplaceTextDialog(QWidget* parent, const FindReplaceTextState& state = {});

  [[nodiscard]] FindReplaceTextState state() const;
  // The result line under the options ("Replaced 3 matches in 2 text layers.").
  void set_status(const QString& text);
  [[nodiscard]] QString status() const;
  void focus_find_field();

 signals:
  void find_requested(bool forward);
  void replace_requested();
  void replace_all_requested();

 private:
  void sync_buttons();

  QLineEdit* find_edit_{nullptr};
  QLineEdit* replace_edit_{nullptr};
  QCheckBox* match_case_{nullptr};
  QCheckBox* whole_words_{nullptr};
  QComboBox* scope_combo_{nullptr};
  QLabel* status_label_{nullptr};
  QPushButton* find_next_button_{nullptr};
  QPushButton* find_previous_button_{nullptr};
  QPushButton* replace_button_{nullptr};
  QPushButton* replace_all_button_{nullptr};
};

}  // namespace patchy::ui
