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
#include <QPushButton>
#include <QSettings>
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

}  // namespace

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

OcrEnginePicker::OcrEnginePicker(const QString& object_name_prefix, QWidget* parent) : QWidget(parent) {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  auto* form = new QFormLayout();
  form->setContentsMargins(0, 0, 0, 0);
  engine_ = new QComboBox(this);
  engine_->setObjectName(object_name_prefix + QStringLiteral("EngineCombo"));
  form->addRow(QObject::tr("Engine:"), engine_);
  language_ = new QComboBox(this);
  language_->setObjectName(object_name_prefix + QStringLiteral("LanguageCombo"));
  form->addRow(QObject::tr("Language:"), language_);
  layout->addLayout(form);

  note_ = new QLabel(this);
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
    fill_languages();
    update_note();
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
  language_settings_->setVisible(offer_settings);
  download_->setVisible(offer_download);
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
    for (int row = 0; row < engine_->count(); ++row) {
      if (const auto engine = engine_with_id(engine_->itemData(row).toString()); engine != nullptr) {
        engine_->setItemText(row, ocr_engine_display_name(*engine, !owner_offers_download_));
      }
    }
    update_note();
  }
}

void OcrEnginePicker::notify() {
  if (changed_) {
    changed_();
  }
}

}  // namespace patchy::ui
