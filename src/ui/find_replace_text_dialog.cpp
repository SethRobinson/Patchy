#include "ui/find_replace_text_dialog.hpp"

#include "ui/dialog_utils.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace patchy::ui {

FindReplaceTextDialog::FindReplaceTextDialog(QWidget* parent, const FindReplaceTextState& state) : QDialog(parent) {
  setObjectName(QStringLiteral("findReplaceTextDialog"));
  setWindowTitle(tr("Find and Replace Text"));

  auto* layout = new QVBoxLayout(this);
  auto* form = new QFormLayout();
  find_edit_ = new QLineEdit(state.find, this);
  find_edit_->setObjectName(QStringLiteral("findReplaceFindEdit"));
  find_edit_->setMinimumWidth(280);
  find_edit_->setClearButtonEnabled(true);
  form->addRow(tr("Find:"), find_edit_);
  replace_edit_ = new QLineEdit(state.replacement, this);
  replace_edit_->setObjectName(QStringLiteral("findReplaceReplaceEdit"));
  replace_edit_->setClearButtonEnabled(true);
  form->addRow(tr("Replace with:"), replace_edit_);

  auto* options_row = new QHBoxLayout();
  match_case_ = new QCheckBox(tr("Match case"), this);
  match_case_->setObjectName(QStringLiteral("findReplaceMatchCase"));
  match_case_->setChecked(state.options.match_case);
  whole_words_ = new QCheckBox(tr("Whole words"), this);
  whole_words_->setObjectName(QStringLiteral("findReplaceWholeWords"));
  whole_words_->setChecked(state.options.whole_words);
  whole_words_->setToolTip(tr("Skip matches that are part of a longer word"));
  options_row->addWidget(match_case_);
  options_row->addWidget(whole_words_);
  options_row->addStretch(1);
  form->addRow(QString(), options_row);

  scope_combo_ = new QComboBox(this);
  scope_combo_->setObjectName(QStringLiteral("findReplaceScopeCombo"));
  scope_combo_->addItem(tr("All text layers"), false);
  scope_combo_->addItem(tr("Selected layers"), true);
  scope_combo_->setCurrentIndex(state.selected_layers_only ? 1 : 0);
  scope_combo_->setToolTip(tr("Which text layers are searched. Locked layers are never changed."));
  fit_combo_to_entries(*scope_combo_);
  auto* scope_row = new QHBoxLayout();
  scope_row->addWidget(scope_combo_);
  scope_row->addStretch(1);
  form->addRow(tr("Search in:"), scope_row);
  layout->addLayout(form);

  status_label_ = new QLabel(this);
  status_label_->setObjectName(QStringLiteral("findReplaceStatusLabel"));
  status_label_->setWordWrap(true);
  status_label_->setMinimumHeight(status_label_->fontMetrics().lineSpacing());
  layout->addWidget(status_label_);

  auto* buttons = new QDialogButtonBox(this);
  buttons->setObjectName(QStringLiteral("findReplaceButtons"));
  find_previous_button_ = buttons->addButton(tr("Find Previous"), QDialogButtonBox::ActionRole);
  find_previous_button_->setObjectName(QStringLiteral("findReplaceFindPreviousButton"));
  find_next_button_ = buttons->addButton(tr("Find Next"), QDialogButtonBox::ActionRole);
  find_next_button_->setObjectName(QStringLiteral("findReplaceFindNextButton"));
  replace_button_ = buttons->addButton(tr("Replace"), QDialogButtonBox::ActionRole);
  replace_button_->setObjectName(QStringLiteral("findReplaceReplaceButton"));
  replace_button_->setToolTip(tr("Replace the selected match and find the next one"));
  replace_all_button_ = buttons->addButton(tr("Replace All"), QDialogButtonBox::ActionRole);
  replace_all_button_->setObjectName(QStringLiteral("findReplaceReplaceAllButton"));
  replace_all_button_->setToolTip(tr("Replace every match in one undo step"));
  auto* close_button = buttons->addButton(QDialogButtonBox::Close);
  close_button->setObjectName(QStringLiteral("findReplaceCloseButton"));
  layout->addWidget(buttons);

  // Enter in either field finds the next match; no other button takes Enter by focus alone.
  for (auto* button : {find_previous_button_, replace_button_, replace_all_button_, close_button}) {
    button->setAutoDefault(false);
  }
  find_next_button_->setAutoDefault(true);
  find_next_button_->setDefault(true);

  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(find_next_button_, &QPushButton::clicked, this, [this] { emit find_requested(true); });
  connect(find_previous_button_, &QPushButton::clicked, this, [this] { emit find_requested(false); });
  connect(replace_button_, &QPushButton::clicked, this, [this] { emit replace_requested(); });
  connect(replace_all_button_, &QPushButton::clicked, this, [this] { emit replace_all_requested(); });
  connect(find_edit_, &QLineEdit::textChanged, this, [this](const QString&) {
    set_status(QString());
    sync_buttons();
  });
  select_all_on_focus(*find_edit_);
  select_all_on_focus(*replace_edit_);
  keep_dialog_tall_enough_for_wrapped_text(*this);
  sync_buttons();
}

FindReplaceTextState FindReplaceTextDialog::state() const {
  FindReplaceTextState state;
  state.find = find_edit_->text();
  state.replacement = replace_edit_->text();
  state.options.match_case = match_case_->isChecked();
  state.options.whole_words = whole_words_->isChecked();
  state.selected_layers_only = scope_combo_->currentData().toBool();
  return state;
}

void FindReplaceTextDialog::set_status(const QString& text) {
  status_label_->setText(text);
}

QString FindReplaceTextDialog::status() const {
  return status_label_->text();
}

void FindReplaceTextDialog::focus_find_field() {
  find_edit_->setFocus(Qt::OtherFocusReason);
  find_edit_->selectAll();
}

void FindReplaceTextDialog::sync_buttons() {
  const bool has_text = !find_edit_->text().isEmpty();
  for (auto* button : {find_next_button_, find_previous_button_, replace_button_, replace_all_button_}) {
    button->setEnabled(has_text);
  }
}

}  // namespace patchy::ui
