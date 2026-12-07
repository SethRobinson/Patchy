#include "ui/ocr_controls.hpp"

#include "ui/app_settings.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/localization.hpp"
#include "ui/ocr_model_download.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QResizeEvent>
#include <QSettings>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <utility>

namespace patchy::ui {

namespace {

std::function<void()>& language_settings_opener() {
  static std::function<void()> opener;
  return opener;
}

QString from_utf8(std::string_view text) {
  return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

std::shared_ptr<ocr::Engine> engine_with_id(const QString& id) {
  return id.isEmpty() ? nullptr : ocr::find_engine(id.toStdString());
}

// The size a window has while nobody has resized it (what QWidget::adjustSize() gives it):
// its hint, which is as tall as its layout needs at the hint's width, within its limits.
QSize unresized_window_size(QWidget& window) {
  if (auto* layout = window.layout(); layout != nullptr) {
    // A widget that showed or hid has told only its own parent's layout so far, and the
    // rest hears of it when the event loop turns. This asks every level again now, and
    // brings the window's minimum size up to date.
    layout->invalidate();
    layout->activate();
  }
  return window.sizeHint().expandedTo(window.minimumSize()).boundedTo(window.maximumSize());
}

// The note of a picker that sits in its owner's field column: never cut off. A layout gives a
// wrapped label the height its text needs at the label's width only while there is room, and
// a window's minimum counts such a label as one line, so in a window that does not follow the
// picker (Scan a Book) a long note in a narrow column showed its first two lines. This one
// makes the height its text needs at the width it has its minimum, so the rows and the window
// make room. Not in a window that follows the picker: that one is sized from the layout's own
// height for its width, and a minimum measured at the width the note had before the window
// changed would leave it too tall.
class ColumnNote final : public QLabel {
public:
  using QLabel::QLabel;

  void set_claims_height(bool claims) {
    claims_height_ = claims;
    if (claims) {
      fit_height();
    } else if (minimumHeight() != 0) {
      setMinimumHeight(0);
    }
  }

  void fit_height() {
    // Only at a width a layout gave it: a label not yet laid out is 100 px wide.
    if (!claims_height_ || !isVisible() || width() <= 0) {
      return;
    }
    const int needed = text().isEmpty() ? 0 : heightForWidth(width());
    if (needed >= 0 && minimumHeight() != needed) {
      setMinimumHeight(needed);
    }
  }

protected:
  void resizeEvent(QResizeEvent* event) override {
    QLabel::resizeEvent(event);
    fit_height();
  }
  // A label that was hidden gets its layout's width just before it shows, in a resize event
  // that still finds it hidden: this is the first moment it is visible at that width.
  void showEvent(QShowEvent* event) override {
    QLabel::showEvent(event);
    fit_height();
  }

private:
  bool claims_height_{true};
};

}  // namespace

// Lives across a change to what the picker shows. A window that follows the picker's layout
// (set_window_follows_layout) is resized by the difference the change makes to its unresized
// size, so a dialog nobody resized ends at the size it would open with, and one the user made
// larger keeps what they added.
class OcrEnginePicker::WindowFollower {
public:
  explicit WindowFollower(OcrEnginePicker& picker) : picker_(picker), window_(picker.followed_window()) {
    if (window_ != nullptr) {
      before_ = unresized_window_size(*window_);
      size_before_ = window_->size();
    }
  }
  ~WindowFollower() {
    if (window_ == nullptr) {
      return;
    }
    // The picker's own layout request has not run yet either: until it does, its rows keep
    // the widths they had and the layout that holds the picker keeps the picker's old size.
    if (auto* own = picker_.layout(); own != nullptr) {
      own->invalidate();
      own->activate();
    }
    // From the size the window had before the change, not the one it has now: when the note
    // shows, measuring already made Qt grow the window to its new minimum, and the difference
    // on top of that was counted twice.
    const QSize target = size_before_ + (unresized_window_size(*window_) - before_);
    if (target != size_before_ || window_->size() != size_before_) {
      // Never under the layout's minimum: resize() holds the window to it. Held, because this
      // often runs as the download's own window closes, when a Wayland compositor is about to
      // send the dialog the size it had (GitHub issue 775).
      resize_window_and_hold(*window_, target, size_before_);
    }
  }
  WindowFollower(const WindowFollower&) = delete;
  WindowFollower& operator=(const WindowFollower&) = delete;

private:
  OcrEnginePicker& picker_;
  QWidget* window_{nullptr};
  QSize before_;
  QSize size_before_;
};

QString ocr_engine_display_name(const ocr::Engine& engine, bool with_download_size) {
  if (engine.id() == "windows") {
    return QObject::tr("Windows (built in)");
  }
  if (engine.id() == "ppocr") {
    // Its size while it is still a download, so the row says what picking it means.
    return with_download_size && engine.unavailable() == ocr::Unavailable::NotDownloaded
               ? QObject::tr("PP-OCR (%1 MB download)").arg(ocr_model_download_megabytes())
               : QObject::tr("PP-OCR");
  }
  return QString::fromStdString(engine.display_name());
}

QString ocr_choice_summary(const OcrChoice& choice) {
  if (choice.engine == nullptr) {
    return {};
  }
  auto language = QString::fromStdString(choice.language);
  for (const auto& listed : choice.engine->languages()) {
    if (listed.tag == choice.language) {
      language = translate_data_text(listed.display_name);
      break;
    }
  }
  return QObject::tr("%1, %2").arg(ocr_engine_display_name(*choice.engine), language);
}

OcrChoice request_ocr_choice(QWidget* parent, const OcrChoiceRequest& request) {
  QDialog dialog(parent);
  dialog.setObjectName(request.name + QStringLiteral("Dialog"));
  dialog.setWindowTitle(request.title);
  auto* layout = new QVBoxLayout(&dialog);
  auto* note = new QLabel(request.note, &dialog);
  note->setObjectName(request.name + QStringLiteral("Note"));
  note->setWordWrap(true);
  layout->addWidget(note);
  auto* picker = new OcrEnginePicker(request.picker_prefix, &dialog);
  layout->addWidget(picker);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
  auto* ok = buttons->button(QDialogButtonBox::Ok);
  if (!request.accept_text.isEmpty()) {
    ok->setText(request.accept_text);
  }
  ok->setObjectName(request.name + QStringLiteral("OkButton"));
  layout->addWidget(buttons);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  ok->setEnabled(picker->usable());
  picker->on_changed([ok, picker] { ok->setEnabled(picker->usable()); });
  picker->set_window_follows_layout(true);
  dialog.setMinimumWidth(420);
  if (exec_dialog(dialog) != QDialog::Accepted || !picker->usable()) {
    return {};
  }
  picker->store();
  return resolve_ocr_choice(picker->engine_id(), picker->language_tag(), nullptr);
}

void set_ocr_language_settings_opener_for_testing(std::function<void()> opener) {
  language_settings_opener() = std::move(opener);
}

OcrEnginePicker::OcrEnginePicker(const QString& object_name_prefix, QWidget* parent, QFormLayout* owner_form)
    : QWidget(parent), owner_form_(owner_form) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  // The two rows: the owner's next rows, in its label column, or a form of the picker's own.
  auto* form = owner_form_;
  if (form == nullptr) {
    form = new QFormLayout();
    form->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(form);
  }
  QWidget* row_parent = owner_form_ != nullptr ? parent : this;
  engine_ = new QComboBox(row_parent);
  engine_->setObjectName(object_name_prefix + QStringLiteral("EngineCombo"));
  form->addRow(QObject::tr("Engine:"), engine_);
  language_ = new QComboBox(row_parent);
  language_->setObjectName(object_name_prefix + QStringLiteral("LanguageCombo"));
  form->addRow(QObject::tr("Language:"), language_);
  // Both lists change while the picker is open (an engine row loses its download size, each
  // engine has its own languages), so their widths follow what they hold now. Qt's default
  // keeps the width of what they held when first shown, and without a minimum contents
  // length it keeps the minimum width of the first entries it measured for good, which left
  // the picker as wide as "PP-OCR (100 MB download)" after the download.
  for (auto* list : {engine_, language_}) {
    list->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    list->setMinimumContentsLength(6);
  }
  if (owner_form_ != nullptr) {
    // The note and the buttons: the field of a row without a label, right under the two
    // lists, so they start where the lists start and not under the labels (GitHub issue 775).
    owner_form_->setWidget(owner_form_->rowCount(), QFormLayout::FieldRole, this);
  }

  if (owner_form_ != nullptr) {
    // In the owner's field column the note takes the column's width and wraps inside it. Its
    // own preferred width (a wrapped label asks for a long line) would widen the column and
    // the window with it; an owner with room to give says how much (set_note_minimum_width).
    note_ = new ColumnNote(this);
    note_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  } else {
    note_ = new QLabel(this);
  }
  note_->setObjectName(object_name_prefix + QStringLiteral("UnavailableNote"));
  note_->setWordWrap(true);
  layout->addWidget(note_);
  language_settings_ = new QPushButton(QObject::tr("Open Language Settings"), this);
  language_settings_->setObjectName(object_name_prefix + QStringLiteral("LanguageSettingsButton"));
  layout->addWidget(language_settings_, 0, Qt::AlignLeft);
  QObject::connect(language_settings_, &QPushButton::clicked, this, [] {
    if (language_settings_opener()) {
      language_settings_opener()();
    } else {
      QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:regionlanguage")));
    }
  });
  // The downloadable engine's models: fetched only by this button, never by picking the row.
  download_ = new QPushButton(QObject::tr("Download"), this);
  download_->setObjectName(object_name_prefix + QStringLiteral("DownloadButton"));
  layout->addWidget(download_, 0, Qt::AlignLeft);
  QObject::connect(download_, &QPushButton::clicked, this, [this] {
    if (const auto& downloader = ocr_model_downloader(); downloader && downloader(window())) {
      // The engine changed while the download ran, before refresh() could see the old
      // state: tell the dialog outright.
      fill_engines();
      notify();
    }
  });

  fill_engines();
  QObject::connect(engine_, &QComboBox::currentIndexChanged, this, [this] {
    {
      const WindowFollower follow(*this);
      fill_languages();
      update_note();
    }
    notify();
  });
  QObject::connect(language_, &QComboBox::currentIndexChanged, this, [this] { notify(); });
  // A language added in Windows Settings shows up when the user comes back.
  QObject::connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
    if (state == Qt::ApplicationActive) {
      refresh();
    }
  });
}

void OcrEnginePicker::fill_engines() {
  const WindowFollower follow(*this);
  const QSignalBlocker blocker(engine_);
  const auto previous = engine_->count() > 0 ? engine_->currentData().toString()
                                             : app_settings().value(QLatin1String(kOcrEngineSettingsKey)).toString();
  engine_->clear();
  int first_available = -1;
  for (const auto& engine : ocr::engines()) {
    // With the owner's own download row beside the picker, that row says the size.
    engine_->addItem(ocr_engine_display_name(*engine, !owner_offers_download_), from_utf8(engine->id()));
    const int row = engine_->count() - 1;
    if (engine->unavailable() == ocr::Unavailable::None) {
      first_available = first_available < 0 ? row : first_available;
    } else {
      engine_->setItemData(row, translate_data_text(engine->unavailable_reason()), Qt::ToolTipRole);
    }
  }
  // The stored engine while it is still listed and can run, else the first that can, else
  // the first listed (its note then says what is missing).
  int chosen = engine_->findData(previous);
  if (chosen >= 0) {
    const auto engine = engine_with_id(previous);
    if (engine == nullptr || engine->unavailable() != ocr::Unavailable::None) {
      chosen = first_available >= 0 ? first_available : chosen;
    }
  } else {
    chosen = first_available >= 0 ? first_available : 0;
  }
  if (engine_->count() > 0) {
    engine_->setCurrentIndex(chosen);
  }
  engine_->setEnabled(engine_->count() > 0);
  fill_languages();
  update_note();
}

void OcrEnginePicker::fill_languages() {
  const QSignalBlocker blocker(language_);
  const auto previous = language_->count() > 0
                            ? language_->currentData().toString()
                            : app_settings().value(QLatin1String(kOcrLanguageSettingsKey)).toString();
  language_->clear();
  const auto engine = engine_with_id(engine_id());
  if (engine != nullptr) {
    for (const auto& language : engine->languages()) {
      // An operating system's names arrive localized (no catalog entry, shown as they are); a
      // model engine's are English picks the catalogs translate.
      language_->addItem(translate_data_text(language.display_name), QString::fromStdString(language.tag));
    }
    int chosen = language_->findData(previous);
    if (chosen < 0) {
      chosen = language_->findData(QString::fromStdString(engine->default_language()));
    }
    if (language_->count() > 0) {
      language_->setCurrentIndex(std::max(0, chosen));
    }
  }
  language_->setEnabled(language_->count() > 0);
}

void OcrEnginePicker::update_note() {
  const auto engine = engine_with_id(engine_id());
  QString text;
  bool offer_settings = false;
  bool offer_download = false;
  // Whether the downloadable engine is in the list, to point at from the other notes.
  const bool model_engine_listed = engine_->findData(QStringLiteral("ppocr")) >= 0;
  if (engine == nullptr) {
    text = QObject::tr("This version of Patchy has no text recognition engine for this operating system. Text "
                       "recognition uses the engine built into Windows 10 and 11.");
  } else if (engine->unavailable() == ocr::Unavailable::NoLanguages) {
    text = QObject::tr("Windows has no text recognition language installed. Open Settings > Time & language > "
                       "Language & region, add a language that offers text recognition, then come back here.");
    offer_settings = engine->id() == "windows";
    if (model_engine_listed) {
      text += QLatin1Char(' ') + QObject::tr("Or pick PP-OCR above: it brings its own languages.");
    }
  } else if (engine->unavailable() == ocr::Unavailable::NotDownloaded) {
    if (owner_offers_download_) {
      // The owner's own row says how large the download is and where it comes from, and has
      // the button.
      text = QObject::tr("PP-OCR reads Japanese, Chinese, Korean, English and many other languages on any system. "
                         "It needs its models first, a one-time download. They are PaddlePaddle's PP-OCR "
                         "models, under the Apache License 2.0.");
    } else {
      text = QObject::tr("PP-OCR reads Japanese, Chinese, Korean, English and many other languages on any system. "
                         "It needs its models first, a one-time download: %1. They are PaddlePaddle's PP-OCR "
                         "models, under the Apache License 2.0.")
                 .arg(ocr_model_download_summary());
      offer_download = static_cast<bool>(ocr_model_downloader());
    }
  } else if (engine->unavailable() != ocr::Unavailable::None) {
    text = QObject::tr("Text recognition is not available: %1.").arg(translate_data_text(engine->unavailable_reason()));
  }
  note_->setText(text);
  note_->setVisible(!text.isEmpty());
  if (owner_form_ != nullptr) {
    // Another text at the same width needs another height.
    static_cast<ColumnNote*>(note_)->fit_height();
  }
  language_settings_->setVisible(offer_settings);
  download_->setVisible(offer_download);
  has_note_row_ = !text.isEmpty() || offer_settings || offer_download;
  if (owner_form_ != nullptr) {
    // A row with nothing in it would still cost the form its row spacing.
    owner_form_->setRowVisible(this, rows_visible_ && has_note_row_);
  }
}

bool OcrEnginePicker::usable() const {
  const auto engine = engine_with_id(engine_id());
  return engine != nullptr && engine->unavailable() == ocr::Unavailable::None && !language_tag().isEmpty();
}

QString OcrEnginePicker::engine_id() const {
  return engine_->currentData().toString();
}

QString OcrEnginePicker::language_tag() const {
  return language_->currentData().toString();
}

QString OcrEnginePicker::summary() const {
  return usable() ? QObject::tr("%1, %2").arg(engine_->currentText(), language_->currentText()) : QString();
}

void OcrEnginePicker::store() const {
  if (!usable()) {
    return;
  }
  auto settings = app_settings();
  settings.setValue(QLatin1String(kOcrEngineSettingsKey), engine_id());
  settings.setValue(QLatin1String(kOcrLanguageSettingsKey), language_tag());
}

void OcrEnginePicker::on_changed(std::function<void()> callback) {
  changed_ = std::move(callback);
}

void OcrEnginePicker::refresh() {
  const bool was_usable = usable();
  const auto engine = engine_id();
  const auto language = language_tag();
  fill_engines();
  if (was_usable != usable() || engine != engine_id() || language != language_tag()) {
    notify();
  }
}

void OcrEnginePicker::set_owner_offers_download(bool owner_offers) {
  if (owner_offers_download_ != owner_offers) {
    owner_offers_download_ = owner_offers;
    // Only what the rows read changes: the pick and each row's engine id stay.
    const WindowFollower follow(*this);
    for (int row = 0; row < engine_->count(); ++row) {
      if (const auto engine = engine_with_id(engine_->itemData(row).toString()); engine != nullptr) {
        engine_->setItemText(row, ocr_engine_display_name(*engine, !owner_offers_download_));
      }
    }
    update_note();
  }
}

void OcrEnginePicker::set_rows_visible(bool visible) {
  const WindowFollower follow(*this);
  rows_visible_ = visible;
  if (owner_form_ == nullptr) {
    setVisible(visible);
    return;
  }
  owner_form_->setRowVisible(engine_, visible);
  owner_form_->setRowVisible(language_, visible);
  owner_form_->setRowVisible(this, visible && has_note_row_);
}

void OcrEnginePicker::set_window_follows_layout(bool follows) {
  window_follows_layout_ = follows;
  if (owner_form_ != nullptr) {
    static_cast<ColumnNote*>(note_)->set_claims_height(!follows);
  }
}

void OcrEnginePicker::set_note_minimum_width(int width) {
  const WindowFollower follow(*this);
  note_->setMinimumWidth(width);
}

QWidget* OcrEnginePicker::followed_window() const {
  if (!window_follows_layout_) {
    return nullptr;
  }
  // Before the window shows, Qt sizes it from the layout by itself.
  auto* top = window();
  return top != this && top->isVisible() && !top->isMaximized() && !top->isFullScreen() ? top : nullptr;
}

void OcrEnginePicker::notify() {
  if (changed_) {
    changed_();
  }
}

}  // namespace patchy::ui
