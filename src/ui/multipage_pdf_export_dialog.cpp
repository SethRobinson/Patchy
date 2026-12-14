#include "ui/multipage_pdf_export_dialog.hpp"

#include "ui/app_settings.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/image_save_options_dialog.hpp"
#include "ui/localization.hpp"
#include "ui/text_layer_painter.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QStyle>
#include <QStyleOptionButton>
#include <QVBoxLayout>

#include <algorithm>

namespace patchy::ui {
namespace {

constexpr auto kSourceKey = "exportOptions/multiPagePdfSource";
constexpr auto kUngroupedKey = "exportOptions/multiPagePdfUngroupedLayers";
constexpr auto kHiddenGroupsKey = "exportOptions/multiPagePdfHiddenGroups";
constexpr auto kEditableKey = "exportOptions/multiPagePdfEditableLayers";
constexpr auto kMissingFontsKey = "saveOptions/pdfMissingFontsAsImages";
constexpr auto kKeepOriginalKey = "saveOptions/pdfKeepOriginalImages";
constexpr auto kSearchableTextKey = "saveOptions/pdfSearchableText";
constexpr auto kShowExportNotesKey = "saveOptions/pdfShowExportNotes";
constexpr auto kReopenLayersKey = "saveOptions/pdfKeepLayersForReopening";

// How far a check box's text sits from the box's leading edge in the dialog's style: the
// indicator and the gap after it, never a pixel count of our own (GitHub issue 830).
int checkbox_text_indent(const QCheckBox& box) {
  QStyleOptionButton option;
  option.initFrom(&box);
  // Measured left to right: the layout mirrors the indent itself.
  option.direction = Qt::LeftToRight;
  option.rect = QRect(0, 0, 400, 40);
  const auto* style = box.style();
  const int contents = style->subElementRect(QStyle::SE_CheckBoxContents, &option, &box).left();
  return contents > 0 ? contents
                      : style->pixelMetric(QStyle::PM_IndicatorWidth, &option, &box) +
                            style->pixelMetric(QStyle::PM_CheckBoxLabelSpacing, &option, &box);
}

// A wrapped note under `box`, starting where the box's text does (the layout mirrors the
// indent in a right-to-left language).
QLabel* add_check_note(QVBoxLayout& layout, const QCheckBox& box, const QString& text, const QString& object_name,
                       QWidget* parent) {
  auto* note = new QLabel(text, parent);
  note->setObjectName(object_name);
  note->setWordWrap(true);
  auto* row = new QHBoxLayout();
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(0);
  row->addSpacing(checkbox_text_indent(box));
  row->addWidget(note, 1);
  layout.addLayout(row);
  return note;
}

QString pdf_preset_label(const QString& id) {
  if (id == QStringLiteral("print")) {
    return QObject::tr("High quality print");
  }
  if (id == QStringLiteral("standard")) {
    return QObject::tr("Standard");
  }
  if (id == QStringLiteral("smallest")) {
    return QObject::tr("Smallest file size");
  }
  return QObject::tr("Custom");
}

QString pdf_preset_tooltip(const QString& id) {
  if (id == QStringLiteral("print")) {
    return QObject::tr("Every image at its full resolution, JPEG quality 90.");
  }
  if (id == QStringLiteral("standard")) {
    return QObject::tr("Images above 300 pixels per inch are reduced to 300, JPEG quality 90.");
  }
  if (id == QStringLiteral("smallest")) {
    return QObject::tr("Images above 150 pixels per inch are reduced to 150, JPEG quality 75. For email and screens.");
  }
  return QObject::tr("Choose the compression, quality and downsampling yourself.");
}

QString pdf_compression_label(const QString& id) {
  if (id == QLatin1String(kPdfCompressionZipId)) {
    return QObject::tr("Lossless (ZIP)");
  }
  if (id == QLatin1String(kPdfCompressionJpeg2000Id)) {
    return QObject::tr("JPEG 2000");
  }
  return QObject::tr("JPEG");
}

QString pdf_compression_tooltip(const QString& id) {
  if (id == QLatin1String(kPdfCompressionZipId)) {
    return QObject::tr("Every pixel is kept exactly. The largest file.");
  }
  if (id == QLatin1String(kPdfCompressionJpeg2000Id)) {
    return QObject::tr("At least as good as JPEG at the same quality and never larger, often much smaller. "
                       "Slower to save. Used for pages saved as images.");
  }
  return QObject::tr("Smaller files for photos and scans; every PDF reader opens it.");
}

QString pdf_level_label(const QString& id) {
  if (id == QLatin1String("medium")) {
    return QObject::tr("Medium");
  }
  if (id == QLatin1String("low")) {
    return QObject::tr("Low (smallest file)");
  }
  return QObject::tr("High");
}

// Whether the writer's notice is about text drawn in a substitute face (kSubstituteFontNote).
bool names_substitute_font(const std::string& notice) {
  return notice.find(kSubstituteFontNote) != std::string::npos;
}

}  // namespace

std::optional<MultiPagePdfExportChoice> run_pdf_options_dialog(QWidget* parent,
                                                              const PdfOptionsDialogContext& context) {
  auto settings = app_settings();
  const int top_level_group_count = context.top_level_group_count;
  const int hidden_group_count = context.hidden_group_count;
  const int artboard_count = context.artboard_count;
  const bool groups_available = top_level_group_count > 0;
  const bool artboards_available = artboard_count > 0;
  const bool documents_available = !context.documents.empty();
  const auto stored_source = settings.value(QLatin1String(kSourceKey), QStringLiteral("documents")).toString();

  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("multiPagePdfExportDialog"));
  dialog.setWindowTitle(context.title.isEmpty() ? QObject::tr("Export Multi-Page PDF") : context.title);
  dialog.resize(520, documents_available ? 520 : 380);
  auto* layout = new QVBoxLayout(&dialog);
  if (!context.file_name.isEmpty()) {
    auto* file_label = new QLabel(context.file_name, &dialog);
    file_label->setObjectName(QStringLiteral("multiPagePdfFileLabel"));
    file_label->setTextFormat(Qt::PlainText);
    layout->addWidget(file_label);
  }

  auto* source_group = new QGroupBox(QObject::tr("Pages"), &dialog);
  auto* source_layout = new QVBoxLayout(source_group);

  auto* canvas_radio = new QRadioButton(QObject::tr("One page of the whole canvas"), source_group);
  canvas_radio->setObjectName(QStringLiteral("multiPagePdfCanvasRadio"));
  source_layout->addWidget(canvas_radio);
  auto* artboards_radio = new QRadioButton(
      artboards_available ? QObject::tr("One page per artboard of the current document (%n artboard(s))", nullptr,
                                        artboard_count)
                          : QObject::tr("One page per artboard (the current document has none)"),
      source_group);
  artboards_radio->setObjectName(QStringLiteral("multiPagePdfArtboardsRadio"));
  artboards_radio->setEnabled(artboards_available);
  source_layout->addWidget(artboards_radio);
  auto* groups_radio = new QRadioButton(
      groups_available ? QObject::tr("One page per top-level layer group of the current document (%n group(s))",
                                     nullptr, top_level_group_count)
                       : QObject::tr("One page per top-level layer group (the current document has none)"),
      source_group);
  groups_radio->setObjectName(QStringLiteral("multiPagePdfGroupsRadio"));
  groups_radio->setEnabled(groups_available);
  source_layout->addWidget(groups_radio);
  auto* ungrouped = new QCheckBox(QObject::tr("Draw ungrouped layers on every page"), source_group);
  ungrouped->setObjectName(QStringLiteral("multiPagePdfUngroupedCheck"));
  ungrouped->setChecked(settings.value(QLatin1String(kUngroupedKey), true).toBool());
  ungrouped->setVisible(groups_available);
  source_layout->addWidget(ungrouped);
  auto* hidden_groups = new QCheckBox(QObject::tr("Include hidden groups"), source_group);
  hidden_groups->setObjectName(QStringLiteral("multiPagePdfHiddenGroupsCheck"));
  hidden_groups->setChecked(settings.value(QLatin1String(kHiddenGroupsKey), true).toBool());
  hidden_groups->setToolTip(QObject::tr("A PDF imported as page folders shows only its first page; its hidden pages "
                                        "are still pages."));
  hidden_groups->setVisible(hidden_group_count > 0);
  source_layout->addWidget(hidden_groups);

  auto* documents_radio = new QRadioButton(QObject::tr("One page per open document"), source_group);
  documents_radio->setObjectName(QStringLiteral("multiPagePdfDocumentsRadio"));
  documents_radio->setVisible(documents_available);
  source_layout->addWidget(documents_radio);
  // The shared ordered checklist: Move Up/Down, Auto Sort (numbering-aware), Reverse.
  const auto order = build_document_order_controls(source_group, QStringLiteral("multiPagePdf"), context.documents,
                                                   context.active_session_id);
  auto* list = order.list;
  order.row->setVisible(documents_available);
  source_layout->addWidget(order.row);
  layout->addWidget(source_group);

  auto* options_group = new QGroupBox(QObject::tr("PDF Options"), &dialog);
  auto* options_layout = new QVBoxLayout(options_group);
  auto* editable = new QCheckBox(QObject::tr("Keep layers as editable objects"), options_group);
  editable->setObjectName(QStringLiteral("multiPagePdfEditableCheck"));
  // On by default: a PDF is a print or handoff document, and text and shapes that stay
  // editable are worth more there than pixel-exact blends.
  editable->setChecked(context.editable_default.value_or(settings.value(QLatin1String(kEditableKey), true).toBool()));
  editable->setVisible(context.layered);
  options_layout->addWidget(editable);
  // The note belongs to the check box above it, so it starts where that box's text does
  // (the layout mirrors the indent in a right-to-left language).
  auto* editable_note = new QLabel(
      QObject::tr("Shapes and text stay editable, with their opacity, layer masks and most blend modes. "
                  "Adjustment layers, layer styles and clipping masks are saved as images, which look "
                  "the same."),
      options_group);
  editable_note->setObjectName(QStringLiteral("multiPagePdfEditableNote"));
  editable_note->setWordWrap(true);
  editable_note->setVisible(context.layered);
  auto* editable_note_row = new QHBoxLayout();
  editable_note_row->setContentsMargins(0, 0, 0, 0);
  editable_note_row->setSpacing(0);
  editable_note_row->addSpacing(checkbox_text_indent(*editable));
  editable_note_row->addWidget(editable_note, 1);
  options_layout->addLayout(editable_note_row);
  auto* missing_fonts = new QCheckBox(
      QObject::tr("When a font is missing, export that text as an image instead of substituting a font"),
      options_group);
  missing_fonts->setObjectName(QStringLiteral("multiPagePdfMissingFontsCheck"));
  missing_fonts->setToolTip(
      QObject::tr("Unchecked, text in a font that is not installed is written as editable text in a "
                  "substitute font, so it can look different from the canvas. Checked, that text is "
                  "written as an image of the layer's pixels instead."));
  missing_fonts->setChecked(settings.value(QLatin1String(kMissingFontsKey), false).toBool());
  missing_fonts->setVisible(context.layered);
  options_layout->addWidget(missing_fonts);
  // The document's missing fonts, with the way to replace them before the save (GitHub
  // issue 831): text in a replaced font is real text that looks like the canvas.
  auto* missing_fonts_row_widget = new QWidget(options_group);
  missing_fonts_row_widget->setObjectName(QStringLiteral("multiPagePdfMissingFontsRow"));
  auto* missing_fonts_row = new QHBoxLayout(missing_fonts_row_widget);
  missing_fonts_row->setContentsMargins(checkbox_text_indent(*missing_fonts), 0, 0, 0);
  auto* missing_fonts_count = new QLabel(missing_fonts_row_widget);
  missing_fonts_count->setObjectName(QStringLiteral("multiPagePdfMissingFontsCountLabel"));
  missing_fonts_count->setWordWrap(true);
  missing_fonts_row->addWidget(missing_fonts_count, 1);
  auto* resolve_fonts = new QPushButton(QObject::tr("Resolve Missing Fonts..."), missing_fonts_row_widget);
  resolve_fonts->setObjectName(QStringLiteral("multiPagePdfResolveMissingFontsButton"));
  resolve_fonts->setToolTip(QObject::tr("Opens Type > Resolve Missing Fonts, to replace each missing font with an "
                                        "installed one before the PDF is saved."));
  resolve_fonts->setAutoDefault(false);
  resolve_fonts->setVisible(static_cast<bool>(context.resolve_missing_fonts));
  missing_fonts_row->addWidget(resolve_fonts);
  options_layout->addWidget(missing_fonts_row_widget);
  int missing_font_count = context.missing_font_count;
  const auto show_missing_font_count = [&] {
    missing_fonts_count->setText(
        QObject::tr("This document uses %n missing font(s).", nullptr, missing_font_count));
    missing_fonts_row_widget->setVisible(missing_font_count > 0);
  };
  show_missing_font_count();
  // Layers for reopening: the layered document rides in the file in Photoshop's form
  // (docs/pdf-photoshop-layers.md, "Writing"). Unlike the editable objects above it changes
  // nothing other PDF programs see.
  auto* reopen = new QCheckBox(QObject::tr("Keep layers for reopening in Patchy or Photoshop"), options_group);
  reopen->setObjectName(QStringLiteral("multiPagePdfReopenLayersCheck"));
  reopen->setChecked(settings.value(QLatin1String(kReopenLayersKey), false).toBool());
  reopen->setVisible(context.layered);
  options_layout->addWidget(reopen);
  const QString reopen_text =
      QObject::tr("Saves a copy of the layered document inside the PDF, so Patchy and Photoshop open it with all "
                  "its layers. Other PDF programs show only the page, and the file is larger.");
  auto* reopen_note = add_check_note(*options_layout, *reopen, reopen_text,
                                     QStringLiteral("multiPagePdfReopenLayersNote"), options_group);
  reopen_note->setVisible(context.layered);

  auto* searchable_text = new QCheckBox(pdf_searchable_text_label(), options_group);
  searchable_text->setObjectName(QStringLiteral("multiPagePdfSearchableTextCheck"));
  searchable_text->setChecked(settings.value(QLatin1String(kSearchableTextKey), true).toBool());
  searchable_text->setToolTip(pdf_searchable_text_tooltip());
  searchable_text->setVisible(context.recognized_text_available);
  options_layout->addWidget(searchable_text);
  layout->addWidget(options_group);

  // Images (GitHub issue 832): one form, so the labels and the combos line up. A preset sets
  // the compression, quality and downsampling together; Custom opens all three.
  auto* images_group = new QGroupBox(QObject::tr("Images"), &dialog);
  images_group->setObjectName(QStringLiteral("multiPagePdfImagesGroup"));
  auto* images_layout = new QVBoxLayout(images_group);
  auto* images_form = new QFormLayout();
  images_layout->addLayout(images_form);
  auto* preset_label = new QLabel(QObject::tr("Preset:"), images_group);
  auto* preset = new QComboBox(images_group);
  preset->setObjectName(QStringLiteral("multiPagePdfPresetCombo"));
  for (const auto& entry : pdf_presets()) {
    const QString id = QLatin1String(entry.id);
    preset->addItem(pdf_preset_label(id), id);
    preset->setItemData(preset->count() - 1, pdf_preset_tooltip(id), Qt::ToolTipRole);
  }
  preset->addItem(pdf_preset_label(QLatin1String(kCustomPdfPresetId)), QLatin1String(kCustomPdfPresetId));
  preset->setItemData(preset->count() - 1, pdf_preset_tooltip(QLatin1String(kCustomPdfPresetId)), Qt::ToolTipRole);
  preset->setCurrentIndex(std::max(0, preset->findData(stored_pdf_preset_id())));
  preset_label->setBuddy(preset);
  images_form->addRow(preset_label, preset);
  // One compression preference for every PDF save; the level lives on in
  // saveOptions/pdfImageQuality (store_pdf_image_compression).
  auto* compression_label = new QLabel(QObject::tr("Compression:"), images_group);
  auto* compression = new QComboBox(images_group);
  compression->setObjectName(QStringLiteral("multiPagePdfCompressionCombo"));
  for (const char* id : pdf_image_compression_ids()) {
    const QString key = QLatin1String(id);
    compression->addItem(pdf_compression_label(key), key);
    compression->setItemData(compression->count() - 1, pdf_compression_tooltip(key), Qt::ToolTipRole);
  }
  compression->setCurrentIndex(std::max(0, compression->findData(stored_pdf_image_compression_id())));
  compression_label->setBuddy(compression);
  images_form->addRow(compression_label, compression);
  auto* quality_label = new QLabel(QObject::tr("Quality:"), images_group);
  auto* quality = new QComboBox(images_group);
  quality->setObjectName(QStringLiteral("multiPagePdfImageQualityCombo"));
  for (const char* id : pdf_image_level_ids()) {
    quality->addItem(pdf_level_label(QLatin1String(id)), QLatin1String(id));
  }
  quality->setToolTip(QObject::tr("Lower quality makes a smaller file. Pages that keep editable shapes or text use a "
                                  "fixed high JPEG quality for their images."));
  quality->setCurrentIndex(std::max(0, quality->findData(stored_pdf_image_level_id())));
  quality_label->setBuddy(quality);
  images_form->addRow(quality_label, quality);
  auto* downsample_label = new QLabel(QObject::tr("Downsampling:"), images_group);
  auto* downsample = new QComboBox(images_group);
  downsample->setObjectName(QStringLiteral("multiPagePdfDownsampleCombo"));
  downsample->setToolTip(QObject::tr("Images with more pixels per inch than this on the page are reduced to it. "
                                     "Images at or below it are never enlarged."));
  for (const int ppi : pdf_downsample_choices()) {
    downsample->addItem(ppi == 0 ? QObject::tr("Off (full resolution)") : QObject::tr("%1 pixels per inch").arg(ppi),
                        ppi);
  }
  downsample->setCurrentIndex(std::max(0, downsample->findData(stored_pdf_downsample_ppi())));
  downsample_label->setBuddy(downsample);
  images_form->addRow(downsample_label, downsample);
  // JPEG 2000 reaches only the pages Patchy writes as one image; Qt's engine, which writes
  // pages with editable objects, knows JPEG alone, so say so rather than fall back quietly.
  auto* jpeg2000_note = new QLabel(QObject::tr("Pages with editable objects store their images as JPEG. JPEG 2000 "
                                               "is used for pages saved as one image."),
                                   images_group);
  jpeg2000_note->setObjectName(QStringLiteral("multiPagePdfJpeg2000Note"));
  jpeg2000_note->setWordWrap(true);
  images_layout->addWidget(jpeg2000_note);
  auto* keep_original = new QCheckBox(pdf_keep_original_images_label(), images_group);
  keep_original->setObjectName(QStringLiteral("multiPagePdfKeepOriginalCheck"));
  keep_original->setChecked(settings.value(QLatin1String(kKeepOriginalKey), true).toBool());
  keep_original->setToolTip(pdf_keep_original_images_tooltip());
  keep_original->setVisible(context.original_image_data_available);
  images_layout->addWidget(keep_original);
  layout->addWidget(images_group);

  // An open password: the whole file is encrypted (formats/pdf_finish.hpp). It is never
  // stored, so the fields always start empty.
  auto* security_group = new QGroupBox(QObject::tr("Security"), &dialog);
  security_group->setObjectName(QStringLiteral("multiPagePdfSecurityGroup"));
  auto* security_layout = new QVBoxLayout(security_group);
  auto* password_check = new QCheckBox(QObject::tr("Require a password to open the PDF"), security_group);
  password_check->setObjectName(QStringLiteral("multiPagePdfPasswordCheck"));
  security_layout->addWidget(password_check);
  auto* password_form = new QFormLayout();
  password_form->setContentsMargins(checkbox_text_indent(*password_check), 0, 0, 0);
  auto* password = new QLineEdit(security_group);
  password->setObjectName(QStringLiteral("multiPagePdfPasswordEdit"));
  password->setEchoMode(QLineEdit::Password);
  auto* password_confirm = new QLineEdit(security_group);
  password_confirm->setObjectName(QStringLiteral("multiPagePdfPasswordConfirmEdit"));
  password_confirm->setEchoMode(QLineEdit::Password);
  password_form->addRow(QObject::tr("Password:"), password);
  password_form->addRow(QObject::tr("Confirm password:"), password_confirm);
  security_layout->addLayout(password_form);
  auto* password_note = add_check_note(
      *security_layout, *password_check,
      QObject::tr("The PDF is encrypted with AES-256. Patchy does not keep the password anywhere, and without "
                  "it nobody can open the file, so keep it somewhere safe."),
      QStringLiteral("multiPagePdfPasswordNote"), security_group);
  layout->addWidget(security_group);

  auto* summary = new QLabel(&dialog);
  summary->setObjectName(QStringLiteral("multiPagePdfSummaryLabel"));
  summary->setWordWrap(true);
  layout->addWidget(summary);
  layout->addStretch(1);

  auto* buttons = new QDialogButtonBox(&dialog);
  auto* export_button = buttons->addButton(
      context.accept_text.isEmpty() ? QObject::tr("Export") : context.accept_text, QDialogButtonBox::AcceptRole);
  export_button->setObjectName(QStringLiteral("multiPagePdfExportButton"));
  export_button->setDefault(true);
  buttons->addButton(QDialogButtonBox::Cancel);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  layout->addWidget(buttons);

  const auto sync = [&] {
    const bool by_groups = groups_radio->isChecked();
    const bool by_artboards = artboards_radio->isChecked();
    const bool by_documents = documents_radio->isChecked();
    sync_document_order_controls(order, by_documents);
    ungrouped->setEnabled(by_groups);
    hidden_groups->setEnabled(by_groups);
    editable_note->setEnabled(editable->isChecked());
    missing_fonts->setEnabled(editable->isChecked());
    // Layers for reopening need one page of the whole canvas within Photoshop's limits.
    const bool reopen_available = canvas_radio->isChecked() && context.reopen_layers_unavailable.isEmpty();
    reopen->setEnabled(reopen_available);
    reopen_note->setEnabled(reopen_available);
    reopen_note->setText(reopen_available || !context.reopen_layers_unavailable.isEmpty()
                             ? (reopen_available ? reopen_text : context.reopen_layers_unavailable)
                             : QObject::tr("Available for one page of the whole canvas."));
    // A named preset shows its values (JPEG at its level); Custom lets them change.
    const auto preset_id = preset->currentData().toString();
    const bool custom = preset_id == QLatin1String(kCustomPdfPresetId);
    if (!custom) {
      for (const auto& entry : pdf_presets()) {
        if (preset_id == QLatin1String(entry.id)) {
          compression->setCurrentIndex(std::max(0, compression->findData(QLatin1String(kPdfCompressionJpegId))));
          quality->setCurrentIndex(std::max(0, quality->findData(QLatin1String(entry.image_quality_id))));
          downsample->setCurrentIndex(std::max(0, downsample->findData(entry.downsample_ppi)));
        }
      }
    }
    const auto compression_id = compression->currentData().toString();
    // Quality is a level of the lossy codecs only.
    const bool lossy = compression_id != QLatin1String(kPdfCompressionZipId);
    compression->setEnabled(custom);
    compression_label->setEnabled(custom);
    quality->setEnabled(custom && lossy);
    quality_label->setEnabled(custom && lossy);
    downsample->setEnabled(custom);
    downsample_label->setEnabled(custom);
    compression->setToolTip(pdf_compression_tooltip(compression_id));
    jpeg2000_note->setVisible(context.layered && editable->isChecked() &&
                              compression_id == QLatin1String(kPdfCompressionJpeg2000Id));
    preset->setToolTip(pdf_preset_tooltip(preset_id));
    password->setEnabled(password_check->isChecked());
    password_confirm->setEnabled(password_check->isChecked());
    password_note->setEnabled(password_check->isChecked());
    const bool password_missing = password_check->isChecked() && password->text().isEmpty();
    const bool password_mismatch = password_check->isChecked() && password->text() != password_confirm->text();
    const int page_count = by_groups      ? top_level_group_count - (hidden_groups->isChecked() ? 0 : hidden_group_count)
                           : by_artboards ? artboard_count
                           : by_documents ? static_cast<int>(selected_session_ids(*list).size())
                                          : 1;
    export_button->setEnabled(page_count > 0 && !password_missing && !password_mismatch);
    summary->setText(page_count <= 0       ? QObject::tr("Select at least one document.")
                     : password_missing    ? QObject::tr("Enter the password to open the PDF with.")
                     : password_mismatch   ? QObject::tr("The two passwords are not the same.")
                                           : QObject::tr("%n page(s) will be written.", nullptr, page_count));
  };
  // Where to start: the caller's pick, else the remembered source when it is offered;
  // an artboard document opens on its artboards (that is what its pages are).
  auto start = context.default_source;
  if (!start.has_value()) {
    if (artboards_available && stored_source != QStringLiteral("groups") && stored_source != QStringLiteral("canvas")) {
      start = MultiPagePdfSource::Artboards;
    } else if (groups_available && stored_source == QStringLiteral("groups")) {
      start = MultiPagePdfSource::TopLevelGroups;
    } else if (documents_available && stored_source == QStringLiteral("documents")) {
      start = MultiPagePdfSource::OpenDocuments;
    } else {
      start = MultiPagePdfSource::Canvas;
    }
  }
  if ((*start == MultiPagePdfSource::Artboards && !artboards_available) ||
      (*start == MultiPagePdfSource::TopLevelGroups && !groups_available) ||
      (*start == MultiPagePdfSource::OpenDocuments && !documents_available)) {
    start = MultiPagePdfSource::Canvas;
  }
  (*start == MultiPagePdfSource::Artboards        ? artboards_radio
   : *start == MultiPagePdfSource::TopLevelGroups ? groups_radio
   : *start == MultiPagePdfSource::OpenDocuments  ? documents_radio
                                                  : canvas_radio)
      ->setChecked(true);
  sync();
  QObject::connect(canvas_radio, &QRadioButton::toggled, &dialog, sync);
  QObject::connect(documents_radio, &QRadioButton::toggled, &dialog, sync);
  QObject::connect(groups_radio, &QRadioButton::toggled, &dialog, sync);
  QObject::connect(artboards_radio, &QRadioButton::toggled, &dialog, sync);
  QObject::connect(list, &QListWidget::itemSelectionChanged, &dialog, sync);
  QObject::connect(list, &QListWidget::currentRowChanged, &dialog, sync);
  QObject::connect(order.select_all, &QPushButton::clicked, &dialog, sync);
  QObject::connect(editable, &QCheckBox::toggled, &dialog, sync);
  QObject::connect(hidden_groups, &QCheckBox::toggled, &dialog, sync);
  QObject::connect(preset, &QComboBox::currentIndexChanged, &dialog, sync);
  QObject::connect(compression, &QComboBox::currentIndexChanged, &dialog, sync);
  QObject::connect(resolve_fonts, &QPushButton::clicked, &dialog, [&] {
    missing_font_count = context.resolve_missing_fonts();
    show_missing_font_count();
  });
  QObject::connect(password_check, &QCheckBox::toggled, &dialog, sync);
  QObject::connect(password, &QLineEdit::textChanged, &dialog, sync);
  QObject::connect(password_confirm, &QLineEdit::textChanged, &dialog, sync);

  // The wrapped note needs as many lines as the dialog's width and font give it: Qt sizes
  // the window from the label's width-independent hint, and the starting size above would
  // cut the last line off in a larger font (GitHub issue 830).
  keep_dialog_tall_enough_for_wrapped_text(dialog);
  remember_dialog_position(dialog);
  if (exec_dialog(dialog) != QDialog::Accepted) {
    return std::nullopt;
  }

  MultiPagePdfExportChoice choice;
  choice.source = groups_radio->isChecked()      ? MultiPagePdfSource::TopLevelGroups
                  : artboards_radio->isChecked() ? MultiPagePdfSource::Artboards
                  : documents_radio->isChecked() ? MultiPagePdfSource::OpenDocuments
                                                 : MultiPagePdfSource::Canvas;
  choice.session_ids = selected_session_ids(*list);
  choice.include_ungrouped_layers = ungrouped->isChecked();
  choice.include_hidden_groups = hidden_groups->isChecked();
  apply_pdf_image_compression(compression->currentData().toString(), quality->currentData().toString(),
                              choice.options);
  choice.options.downsample_ppi = downsample->currentData().toInt();
  const auto chosen_preset = preset->currentData().toString();
  static_cast<void>(apply_pdf_preset(chosen_preset, choice.options));
  choice.options.photoshop_layers = context.layered && reopen->isEnabled() && reopen->isChecked();
  if (password_check->isChecked()) {
    choice.options.open_password = password->text();
  }
  choice.options.editable_layers = context.layered && editable->isChecked();
  choice.options.missing_fonts_as_images = missing_fonts->isChecked();
  choice.options.pages = choice.source == MultiPagePdfSource::TopLevelGroups ? PdfPageSource::Groups
                         : choice.source == MultiPagePdfSource::Canvas       ? PdfPageSource::Canvas
                                                                             : PdfPageSource::Artboards;
  choice.options.include_ungrouped_layers = choice.include_ungrouped_layers;
  choice.options.include_hidden_groups = choice.include_hidden_groups;
  settings.setValue(QLatin1String(kSourceKey), choice.source == MultiPagePdfSource::TopLevelGroups ? QStringLiteral("groups")
                                                : choice.source == MultiPagePdfSource::Artboards
                                                    ? QStringLiteral("artboards")
                                                : choice.source == MultiPagePdfSource::Canvas
                                                    ? QStringLiteral("canvas")
                                                    : QStringLiteral("documents"));
  settings.setValue(QLatin1String(kUngroupedKey), choice.include_ungrouped_layers);
  settings.setValue(QLatin1String(kHiddenGroupsKey), choice.include_hidden_groups);
  if (context.layered) {
    settings.setValue(QLatin1String(kEditableKey), editable->isChecked());
    settings.setValue(QLatin1String(kMissingFontsKey), choice.options.missing_fonts_as_images);
  }
  store_pdf_preset_id(chosen_preset);
  // A named preset's values are its own: the Custom choices stay for when Custom comes back.
  if (chosen_preset == QLatin1String(kCustomPdfPresetId)) {
    store_pdf_image_compression(compression->currentData().toString(), quality->currentData().toString());
    store_pdf_downsample_ppi(choice.options.downsample_ppi);
  }
  if (context.layered && reopen->isEnabled()) {
    settings.setValue(QLatin1String(kReopenLayersKey), reopen->isChecked());
  }
  choice.options.keep_original_image_data = settings.value(QLatin1String(kKeepOriginalKey), true).toBool();
  if (context.original_image_data_available) {
    choice.options.keep_original_image_data = keep_original->isChecked();
    settings.setValue(QLatin1String(kKeepOriginalKey), choice.options.keep_original_image_data);
  }
  choice.options.searchable_text = settings.value(QLatin1String(kSearchableTextKey), true).toBool();
  if (context.recognized_text_available) {
    choice.options.searchable_text = searchable_text->isChecked();
    settings.setValue(QLatin1String(kSearchableTextKey), choice.options.searchable_text);
  }
  return choice;
}

bool pdf_export_notes_shown_after_save() {
  return app_settings().value(QLatin1String(kShowExportNotesKey), true).toBool();
}

void set_pdf_export_notes_shown_after_save(bool shown) {
  app_settings().setValue(QLatin1String(kShowExportNotesKey), shown);
}

void show_pdf_export_notes(QWidget* parent, const std::vector<std::string>& notices) {
  if (!pdf_export_notes_shown_after_save()) {
    return;
  }
  // Only what can make the page look different from the canvas (GitHub issue 831): text in
  // a substitute face. A layer saved as an image looks the same; its note stays in the
  // status bar and the log.
  QStringList lines;
  for (const auto& notice : notices) {
    if (names_substitute_font(notice)) {
      lines << translate_data_text(notice);
    }
  }
  if (lines.isEmpty()) {
    return;
  }
  QDialog dialog(parent);
  dialog.setObjectName(QStringLiteral("pdfExportNotesDialog"));
  dialog.setWindowTitle(QObject::tr("PDF Export Notes"));
  auto* layout = new QVBoxLayout(&dialog);
  auto* summary = new QLabel(QObject::tr("The PDF was saved. Text in these layers uses a substitute font, so it "
                                         "can look different from the canvas:"),
                             &dialog);
  summary->setObjectName(QStringLiteral("pdfExportNotesSummary"));
  summary->setWordWrap(true);
  layout->addWidget(summary);
  auto* details = new QPlainTextEdit(lines.join(QLatin1Char('\n')), &dialog);
  details->setObjectName(QStringLiteral("pdfExportNotesText"));
  details->setReadOnly(true);
  details->setMinimumSize(520, 160);
  layout->addWidget(details, 1);
  auto* hint = new QLabel(QObject::tr("To keep that text as it looks on the canvas, replace the fonts with Type > "
                                      "Resolve Missing Fonts, or save again with \"When a font is missing, export "
                                      "that text as an image\" checked in PDF Options."),
                          &dialog);
  hint->setObjectName(QStringLiteral("pdfExportNotesHint"));
  hint->setWordWrap(true);
  layout->addWidget(hint);
  auto* dont_show = new QCheckBox(QObject::tr("Don't show this again"), &dialog);
  dont_show->setObjectName(QStringLiteral("pdfExportNotesDontShowCheck"));
  dont_show->setToolTip(QObject::tr("Export notes go to the status bar from now on. Turn this window back on in "
                                    "Preferences > Application."));
  layout->addWidget(dont_show);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  layout->addWidget(buttons);
  keep_dialog_tall_enough_for_wrapped_text(dialog);
  remember_dialog_position(dialog);
  exec_dialog(dialog);
  if (dont_show->isChecked()) {
    set_pdf_export_notes_shown_after_save(false);
  }
}

void apply_pdf_choice_to_save_options(const MultiPagePdfExportChoice& choice, ImageSaveOptions& options) {
  options.pdf_lossless = choice.options.lossless;
  options.pdf_jpeg_quality = choice.options.jpeg_quality;
  options.pdf_jpeg2000 = choice.options.jpeg2000;
  options.pdf_downsample_ppi = choice.options.downsample_ppi;
  options.pdf_photoshop_layers = choice.options.photoshop_layers;
  options.pdf_open_password = choice.options.open_password;
  options.pdf_editable_layers = choice.options.editable_layers;
  options.pdf_missing_fonts_as_images = choice.options.missing_fonts_as_images;
  options.pdf_keep_original_images = choice.options.keep_original_image_data;
  options.pdf_searchable_text = choice.options.searchable_text;
  options.pdf_pages = pdf_page_source_token(choice.options.pages);
  options.pdf_include_ungrouped_layers = choice.include_ungrouped_layers;
  options.pdf_include_hidden_groups = choice.include_hidden_groups;
  // PDF Options offers no pixel export transforms: a scale or trim remembered from another
  // format's export must not reach the page.
  options.export_scale = 1;
  options.export_trim_transparent = false;
  options.export_width = 0;
  options.export_height = 0;
  options.export_fill_transparent = false;
}

}  // namespace patchy::ui
