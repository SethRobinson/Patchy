#pragma once

// The Engine and Language pickers every text recognition dialog shares
// (docs/ocr-dialogs.md, "Dialogs"): Type > Recognize Text, the Import PDF option, Scan a Book, Preferences. One
// widget, so the engine list, the "nothing available" note and the stored picks (ocr/engine,
// ocr/language) behave the same everywhere.
//
// Binding rule (the "Text recognition" entry of docs/legal-constraints-scanning.md): the
// engine and the language are what the user picks here. Nothing fills them in from an image.

#include "ui/ocr_recognition.hpp"

#include <QString>
#include <QWidget>

#include <functional>

class QComboBox;
class QFormLayout;
class QLabel;
class QPushButton;

namespace patchy::ui {

class OcrEnginePicker final : public QWidget {
public:
  // Object names are `<prefix>EngineCombo`, `<prefix>LanguageCombo`, `<prefix>UnavailableNote`,
  // `<prefix>LanguageSettingsButton` and `<prefix>DownloadButton`. Starts on the stored picks
  // while they still exist.
  //
  // An owner with form rows of its own passes that form as `owner_form`: Engine and Language
  // then become its next two rows, so their fields start where the owner's fields start, and
  // the picker itself (the note and its buttons) is the field of the row after them, under
  // the two lists, shown only while it has something to say (GitHub issue 775). The note
  // there is as wide as the field column and wraps inside it. Such an owner never adds the
  // picker to a layout and hides it with set_rows_visible, never setVisible. Without a form
  // the picker is one widget holding its own two rows, for an owner that has no other rows
  // to line up with.
  OcrEnginePicker(const QString& object_name_prefix, QWidget* parent, QFormLayout* owner_form = nullptr);

  // True when the chosen engine can run and has the chosen language.
  [[nodiscard]] bool usable() const;
  [[nodiscard]] QString engine_id() const;
  [[nodiscard]] QString language_tag() const;
  // "Windows, English (United States)": the choice in a line, for a summary label. Empty
  // when nothing usable is chosen.
  [[nodiscard]] QString summary() const;
  // Writes the picks to ocr/engine and ocr/language (a dialog calls it when accepted).
  void store() const;
  // Called whenever usable() or the picks may have changed (a dialog enables its OK there).
  void on_changed(std::function<void()> callback);
  // Asks the engines again: languages installed while the dialog was open show up.
  void refresh();
  // For an owner that has its own download control beside the picker (Preferences' status
  // row with Download and Delete): the picker then shows no Download button of its own, its
  // note about models that are not downloaded leaves the size and the source to the owner,
  // and the engine list reads "PP-OCR" without the download size, so the size shows once, in
  // the owner's row. Off by default: a dialog has no other place to download from.
  void set_owner_offers_download(bool owner_offers);
  // Shows or hides the whole picker: its two rows, and the note and buttons when there are
  // any. The one way to hide a picker whose rows sit in the owner's form.
  void set_rows_visible(bool visible);
  // For a dialog that is only as large as its rows: when the note or a button shows or
  // hides while the dialog is open (the models arrive, another engine is picked), the
  // picker's window grows or shrinks by what its layout asks for, so no blank band is left
  // where the note was. Whatever size the user added on top stays. Off by default: a window
  // with a size of its own (Preferences, Scan a Book) keeps it.
  void set_window_follows_layout(bool follows);
  // For a picker in its owner's form: the least width the note gets, so a dialog with narrow
  // fields does not wrap it into a tall strip. The field column, and the dialog, are then at
  // least this wide while the note shows. Not for a window that cannot grow (Scan a Book).
  void set_note_minimum_width(int width);

private:
  class WindowFollower;

  void fill_engines();
  void fill_languages();
  void update_note();
  void notify();
  [[nodiscard]] QWidget* followed_window() const;

  QFormLayout* owner_form_{nullptr};
  bool rows_visible_{true};
  bool has_note_row_{false};
  bool window_follows_layout_{false};
  QComboBox* engine_{nullptr};
  QComboBox* language_{nullptr};
  QLabel* note_{nullptr};
  QPushButton* language_settings_{nullptr};
  QPushButton* download_{nullptr};
  bool owner_offers_download_{false};
  std::function<void()> changed_;
};

// The name an engine shows under: Patchy's own translated name for the ids it knows, the
// engine's name otherwise. The downloadable engine reads "PP-OCR (100 MB download)" until its
// models are there, plain "PP-OCR" with `with_download_size` off (a list beside a row that
// already says the size).
[[nodiscard]] QString ocr_engine_display_name(const ocr::Engine& engine, bool with_download_size = true);

// "Windows (built in), English (United States)" for a resolved choice (resolve_ocr_choice):
// the line a dialog shows beside an option that will use it. Empty without an engine.
[[nodiscard]] QString ocr_choice_summary(const OcrChoice& choice);

// A dialog that asks only for the engine and the language of a recognition that makes no
// layers (the PDF viewer's): `note` says what will be read, the shared picker under it,
// then `accept_text` and Cancel. Object names: `<name>Dialog`, `<name>Note`,
// `<name>OkButton`, and the picker's from `picker_prefix`. Returns the resolved choice with
// the picks stored; the engine is null when the dialog was cancelled. With no engine that
// can run it still opens and says why, and cannot be accepted.
struct OcrChoiceRequest {
  QString name;
  QString title;
  QString note;
  QString picker_prefix;
  QString accept_text;
};
[[nodiscard]] OcrChoice request_ocr_choice(QWidget* parent, const OcrChoiceRequest& request);

// Tests replace what "Open Language Settings" does (it opens a Windows Settings page).
void set_ocr_language_settings_opener_for_testing(std::function<void()> opener);

}  // namespace patchy::ui
